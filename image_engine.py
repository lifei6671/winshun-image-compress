"""Local image encoders. Originals are never modified."""
from dataclasses import dataclass, field
from io import BytesIO
from pathlib import Path
import os
import sys
import threading

ROOT = Path(__file__).resolve().parent
sys.path.insert(0, str(ROOT / "vendor"))

from PIL import Image, AvifImagePlugin, UnidentifiedImageError
from pillow_heif import register_heif_opener

register_heif_opener(decode_threads=2, preferred_encoder={"HEIF": "x265"})
AvifImagePlugin.DEFAULT_MAX_THREADS = 2
EXTENSIONS = ("png", "jpg", "jpeg", "jfif", "webp", "avif", "heic", "heif", "bmp", "tif", "tiff", "gif", "ico")
FORMATS = {"png": "PNG", "jpg": "JPEG", "webp": "WEBP", "avif": "AVIF", "heic": "HEIF", "heif": "HEIF", "tiff": "TIFF", "gif": "GIF", "bmp": "BMP", "ico": "ICO"}
SUFFIXES = {"PNG": ".png", "JPEG": ".jpg", "WEBP": ".webp", "AVIF": ".avif", "HEIF": ".heic", "TIFF": ".tiff", "GIF": ".gif", "BMP": ".bmp", "ICO": ".ico"}


from image_inputs import sensitive_source, heic_conversion_issue
from image_heif import inspect_heif, heif_source_issue
from image_strategy import Search, policy
from image_codecs import capabilities

CODECS = capabilities()
from image_safety import (ImageError, Cancelled, read_input, validate_frames,
                          precision_supported, check_cancel)


@dataclass(frozen=True)
class Options:
    mode: str = "smart"
    output_format: str = "auto"
    quality: int = 80
    output_dir: str = ""

    def validate(self):
        if self.mode not in ("smart", "high", "extreme", "lossy", "lossless"):
            raise ImageError("不支持此压缩模式")
        if self.output_format != "auto" and self.output_format not in FORMATS:
            raise ImageError("不支持该输出格式")
        if not 1 <= self.quality <= 95:
            raise ImageError("质量应为 1 至 95")


@dataclass
class Result:
    source: str
    output: str
    before: int
    after: int
    note: str

    metrics: dict = field(default_factory=dict)

    @property
    def saved(self):
        return self.before - self.after


def size_text(size):
    for unit in ("B", "KB", "MB", "GB"):
        if size < 1024 or unit == "GB":
            return f"{size:.1f} {unit}" if unit != "B" else f"{size} B"
        size /= 1024


def parse_paths(text):
    """Explorer's Copy as path produces one quoted path per line."""
    import re
    text = str(text).strip()
    quoted = re.findall(r'"([^"\r\n]+)"', text)
    if quoted and not re.sub(r'"[^"\r\n]+"', "", text).strip():
        return quoted
    return [line.strip().strip('"') for line in text.splitlines() if line.strip()]


def collect_files(paths, cancel=None):
    result, seen = [], set()
    for value in paths:
        if cancel and cancel.is_set():
            raise Cancelled()
        path = Path(os.path.expandvars(str(value))).expanduser()
        if not path.exists():
            raise ImageError(f"文件不存在：{path}")
        candidates = sorted(path.iterdir()) if path.is_dir() else [path]
        for candidate in candidates:
            if candidate.is_file() and candidate.suffix.lower().lstrip(".") in EXTENSIONS:
                key = os.path.normcase(str(candidate.resolve()))
                if key not in seen:
                    seen.add(key)
                    result.append(candidate)
            elif not path.is_dir():
                raise ImageError(f"不支持该文件类型：{candidate.name}")
    if not result:
        raise ImageError("没有找到支持的图片；文件夹仅读取当前层")
    return result


def _target_format(source_format, options):
    if options.output_format != "auto":
        return FORMATS[options.output_format]
    return source_format


def compress(source, options, cancel, emit, deadline):
    """Worker-only. A checkpoint is published only after the input or candidate is verified."""
    raw = read_input(source)
    try:
        with Image.open(BytesIO(raw)) as image:
            validate_frames(image, raw, cancel)
            fmt = image.format
            if fmt == "MPO":
                if options.output_format not in ("auto","jpg"):
                    raise ImageError("多图 JPEG 含有附加图像，只能保留原格式")
                metrics = {"attempts":0, "encode_s":0., "quality_s":0., "score":None}
                note = "保留多图 JPEG 及其全部附加图像"
                emit(raw, {"before":len(raw), "after":len(raw), "note":note,
                           "same":True, "suffix":".jpg", "metrics":metrics})
                return note, metrics
            if fmt not in SUFFIXES:
                raise ImageError("不支持实际文件格式：" + str(fmt))
            target = _target_format(fmt, options)
            same = target == fmt
            if not same and (getattr(image, "n_frames", 1) > 1 or (fmt == "ICO" and image.ico.nb_items > 1)):
                raise ImageError("动画、多页或多尺寸图片仅支持原格式")
            suffix = SUFFIXES[target]
            if target == "HEIF":
                if same and options.output_format == "auto" and source.suffix.lower() in (".heic", ".heif"):
                    suffix = source.suffix
                elif options.output_format == "heif":
                    suffix = ".heif"
            def checkpoint(data, note, metrics):
                emit(data, {"before":len(raw), "after":len(data), "note":note,
                     "same":same, "suffix":suffix, "metrics":metrics})
            facts = inspect_heif(raw) if fmt == "HEIF" else None
            search = Search(image, target, raw, options, cancel, checkpoint, deadline, facts)
            if facts is not None:
                issue = heif_source_issue(image, facts)
                if not issue and not same and facts.depth != 8:
                    issue = "目标格式无法验证原图的高位深通道"
                if issue:
                    if not same:
                        raise ImageError("无法安全转换 HEIC：" + issue)
                    return "保留 HEIC 原始容器：" + issue, search.metrics
                if same and options.mode == "lossless":
                    return "严格无损，保留 HEIC 原始码流及容器", search.metrics
            checked_avif = fmt == "AVIF" and target == "HEIF"
            if target == "HEIF" and not same:
                if issue := heic_conversion_issue(image, raw):
                    raise ImageError("无法安全转换到 HEIC：" + issue)
            if target == "HEIF" and not search.tools.get("heic"):
                if same:
                    return "保留原始内容：本机缺少 x265 编码器", search.metrics
                raise ImageError("HEIC 输出需要随包的 x265 编码器")
            strict = options.mode == "lossless"
            native_heif = same and fmt == "HEIF"
            precise = checked_avif or precision_supported(image, raw)
            sensitive = not (native_heif or checked_avif) and sensitive_source(image, raw, search.chunks)
            complex_input = getattr(image, "n_frames", 1) > 1 or fmt == "ICO" and same
            if strict or complex_input or target not in ("PNG", "JPEG", "WEBP", "AVIF", "HEIF"):
                if strict and not same:
                    if target == "JPEG":
                        raise ImageError("JPG 不能从其他格式严格无损转换")
                    if not precise:
                        raise ImageError("当前解码器无法验证源图位深，不能严格无损转换")
                    if target == "HEIF" and (sensitive or image.mode not in ("RGB", "RGBA", "L", "LA", "P")):
                        raise ImageError("此源图的位深或色彩信息无法严格无损转换到 HEIC")
                if precise and (not sensitive or image.mode in ("I;16", "I;16L", "I;16B")):
                    search.try_lossless()
            elif sensitive or not precise and fmt != "AVIF" and not native_heif:
                if not same:
                    raise ImageError("当前解码器无法可靠评估此图片的位深或 HDR 显示效果")
            elif (not same and search.chunks.keys() & {b"bKGD", b"sBIT", b"hIST"}
                  and not image.info.get("icc_profile")):
                raise ImageError("目标格式无法验证源图的显示元数据")
            else:
                try:
                    search.run()
                except (ImageError, OSError, ValueError) as exc:
                    if not same:
                        raise
                    search.failures.append(str(exc))
            if search.best is None:
                reason = next(iter(search.failures), "像素、位深或显示元数据无法验证")
                raise ImageError("无法按所选格式完成转换：" + reason)
            if search.best is raw and search.failures:
                search.note = "保留原始内容：" + search.failures[-1][:160]
            return search.note, search.metrics
    except (UnidentifiedImageError, Image.DecompressionBombError, EOFError, SyntaxError) as exc:
        raise ImageError(f"无法读取图片：{source.name}（损坏或超过安全预算）") from exc


def process_file(source, options, cancel=None):
    from image_tasks import run_job
    options.validate()
    cancel = cancel or threading.Event()
    check_cancel(cancel)
    return run_job(Path(source), options, cancel, policy(options).seconds)
