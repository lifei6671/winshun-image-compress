"""Local image encoders. Originals are never modified."""
from dataclasses import dataclass
from io import BytesIO
from pathlib import Path
import os
import subprocess
import sys
import tempfile
import threading

ROOT = Path(__file__).resolve().parent
sys.path.insert(0, str(ROOT / "vendor"))

from PIL import Image, ImageOps, UnidentifiedImageError
import imagequant
from pillow_heif import register_heif_opener

register_heif_opener()
EXTENSIONS = ("png", "jpg", "jpeg", "jfif", "webp", "avif", "heic", "heif", "bmp", "tif", "tiff", "gif", "ico")
FORMATS = {"png": "PNG", "jpg": "JPEG", "webp": "WEBP", "avif": "AVIF", "tiff": "TIFF", "gif": "GIF", "bmp": "BMP", "ico": "ICO"}
SUFFIXES = {"PNG": ".png", "JPEG": ".jpg", "WEBP": ".webp", "AVIF": ".avif", "TIFF": ".tiff", "GIF": ".gif", "BMP": ".bmp", "ICO": ".ico"}


class ImageError(ValueError):
    pass


class Cancelled(Exception):
    pass


@dataclass(frozen=True)
class Options:
    mode: str = "lossy"
    output_format: str = "auto"
    quality: int = 80
    output_dir: str = ""

    def validate(self):
        if self.mode not in ("lossy", "lossless"):
            raise ImageError("请选择无损或有损压缩")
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
    if source_format in ("JPEG", "PNG", "WEBP", "GIF", "TIFF"):
        return source_format
    if source_format in ("AVIF", "HEIF") and options.mode == "lossy":
        return "AVIF"
    return "PNG"


def _frame_precision_supported(image, raw):
    if image.format == "AVIF":
        # Pillow's AVIF decoder only exposes 8-bit pixels, without source bit depth.
        return False
    if image.format == "PNG" and raw[24] == 16 and raw[25] in (2, 4, 6):
        return False
    if image.format == "TIFF":
        bits = image.tag_v2.get(258, (8,))
        if isinstance(bits, int):
            bits = (bits,)
        if max(bits) > 8 and image.mode in ("RGB", "RGBA", "L", "LA"):
            return False
    return True


def _precision_supported(image, raw):
    try:
        for index in range(getattr(image, "n_frames", 1)):
            image.seek(index)
            if not _frame_precision_supported(image, raw):
                return False
        return True
    finally:
        image.seek(0)


def _pixels_equal(first, second):
    if first.size != second.size:
        return False
    # Do not downsample high-bit-depth / floating-point / CMYK pixels for comparison.
    if first.mode in ("I", "I;16", "I;16L", "I;16B", "F", "CMYK"):
        return first.mode == second.mode and first.tobytes() == second.tobytes()
    return first.convert("RGBA").tobytes() == second.convert("RGBA").tobytes()


def _verify_lossless(original, encoded):
    with Image.open(BytesIO(encoded)) as check:
        count = getattr(original, "n_frames", 1)
        if getattr(check, "n_frames", 1) != count:
            return False
        if count > 1 and original.info.get("loop") != check.info.get("loop"):
            return False
        for index in range(count):
            original.seek(index)
            check.seek(index)
            if not _pixels_equal(original, check):
                return False
            if count > 1 and original.info.get("duration", 0) != check.info.get("duration", 0):
                return False
        original.seek(0)
        return True


def _jpeg_lossless(raw, cancel):
    binary = ROOT / "bin" / "jpegtran.exe"
    if not binary.is_file():
        raise ImageError("JPEG 无损引擎缺失，请恢复 bin/jpegtran.exe")
    try:
        process = subprocess.Popen(
            [str(binary), "-copy", "all", "-optimize", "-progressive"],
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
            creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0),
        )
        try:
            try:
                out, err = process.communicate(raw, timeout=0.1)
            except subprocess.TimeoutExpired:
                for _ in range(600):
                    if cancel.is_set():
                        raise Cancelled()
                    try:
                        out, err = process.communicate(timeout=0.1)
                        break
                    except subprocess.TimeoutExpired:
                        continue
                else:
                    raise ImageError("JPEG 无损处理超时")
            if process.returncode:
                raise ImageError("JPEG 无损处理失败：" + err.decode("utf-8", "replace").strip())
            return out
        finally:
            if process.poll() is None:
                process.kill()
                process.communicate()
    except OSError as exc:
        raise ImageError(f"无法启动 JPEG 无损引擎：{exc}") from exc


def _metadata(image):
    return {key: image.info[key] for key in ("icc_profile", "exif", "xmp", "dpi") if image.info.get(key)}


def _encode(image, target, options, cancel, raw):
    lossless = options.mode == "lossless"
    count = getattr(image, "n_frames", 1)
    if target == "JPEG" and lossless:
        if image.format != "JPEG":
            raise ImageError("JPG 不支持从其他格式无损编码，请选择 PNG、WebP 或 TIFF")
        return _jpeg_lossless(raw, cancel), "JPEG 系数无损优化"
    if lossless and target in ("AVIF", "ICO"):
        raise ImageError("此输出格式不提供严格无损编码，请选择 PNG、WebP 或 TIFF")
    if not lossless and target in ("TIFF", "BMP", "GIF", "ICO"):
        raise ImageError("此输出格式仅提供无损模式；有损压缩请选择 PNG、JPG、WebP 或 AVIF")
    if count > 1:
        # Preserve all frames/pages, never silently flatten an animation/document.
        if target != image.format or not lossless or target not in ("GIF", "WEBP", "PNG", "TIFF"):
            raise ImageError("动画或多页图片仅支持保留格式的无损优化")
        frames, durations = [], []
        for index in range(count):
            if cancel.is_set():
                raise Cancelled()
            image.seek(index)
            frames.append(image.copy())
            durations.append(image.info.get("duration", 0))
        image.seek(0)
        kwargs = _metadata(image)
        kwargs.update(save_all=True, append_images=frames[1:])
        if target in ("GIF", "WEBP", "PNG"):
            kwargs["duration"] = durations
            if "loop" in image.info:
                kwargs["loop"] = image.info["loop"]
        if target == "WEBP":
            kwargs.update(lossless=True, exact=True, quality=100, method=6)
        elif target == "PNG":
            kwargs["optimize"] = True
        elif target == "GIF":
            kwargs["optimize"] = True
            kwargs["disposal"] = 2
        else:
            kwargs["compression"] = "tiff_adobe_deflate"
        stream = BytesIO()
        frames[0].save(stream, target, **kwargs)
        return stream.getvalue(), "全部帧无损优化"
    if lossless and (image.info.get("bit_depth", 8) > 8 and image.format in ("HEIF", "AVIF")):
        raise ImageError("高位深 HEIC/AVIF 暂不提供严格无损转换")
    work = image.copy() if lossless else ImageOps.exif_transpose(image)
    kwargs = _metadata(work)
    note = "无损优化" if lossless else f"有损压缩，质量 {options.quality}"
    if target == "PNG":
        if not lossless:
            rgba = work.convert("RGBA")
            pixels, palette = imagequant.quantize_raw_rgba_bytes(rgba.tobytes(), *rgba.size,
                dithering_level=1.0, max_colors=256, min_quality=0, max_quality=options.quality)
            work = Image.frombytes("P", rgba.size, pixels)
            work.putpalette(palette, rawmode="RGBA")
            note = "调色板量化，有损压缩"
        kwargs["optimize"] = True
    elif target == "WEBP":
        work = work.convert("RGBA") if "A" in work.getbands() or "transparency" in work.info else work.convert("RGB")
        kwargs.update(lossless=lossless, exact=lossless, quality=100 if lossless else options.quality, method=6)
    elif target in ("JPEG", "AVIF"):
        if target == "JPEG" and ("A" in work.getbands() or "transparency" in work.info):
            rgba = work.convert("RGBA")
            background = Image.new("RGB", work.size, "white")
            background.paste(rgba, mask=rgba.getchannel("A"))
            work = background
            note += "，透明区域填充白色"
        elif target == "JPEG":
            work = work.convert("RGB")
        kwargs["quality"] = options.quality
        if target == "JPEG":
            kwargs.update(subsampling=0, optimize=True, progressive=True)
        else:
            kwargs["speed"] = 6
    elif target == "TIFF":
        kwargs["compression"] = "tiff_adobe_deflate"
    elif target == "GIF":
        kwargs["optimize"] = True
    elif target == "ICO":
        kwargs["sizes"] = [work.size]
        if max(work.size) > 256:
            raise ImageError("ICO 最大尺寸为 256 × 256，请选择 PNG 保存完整尺寸")
    stream = BytesIO()
    work.save(stream, target, **kwargs)
    return stream.getvalue(), note


def process_file(source, options, cancel=None):
    options.validate()
    cancel = cancel or threading.Event()
    if cancel.is_set():
        raise Cancelled()
    source = Path(source)
    raw = source.read_bytes()
    try:
        with Image.open(BytesIO(raw)) as image:
            source_format = image.format
            target = _target_format(source_format, options)
            if options.mode == "lossless" and not _precision_supported(image, raw):
                if target != source_format:
                    raise ImageError("当前解码器不能确认源图位深，无法提供严格无损转换；请选择有损模式")
                encoded, note = raw, "保留原始位深，未重新编码"
            else:
                encoded, note = _encode(image, target, options, cancel, raw)
            if cancel.is_set():
                raise Cancelled()
            if options.mode == "lossless" and not _verify_lossless(image, encoded):
                if target == source_format:
                    encoded, note = raw, "未获得可验证的无损优化，保留原始内容"
                else:
                    raise ImageError("该转换会改变像素或帧信息，已阻止无损输出")
    except (UnidentifiedImageError, Image.DecompressionBombError) as exc:
        raise ImageError(f"无法读取图片：{source.name}（文件损坏或图片过大）") from exc
    if target == source_format and len(encoded) >= len(raw):
        encoded = raw
        note = "已是较小体积，保留原始内容"
    destination = Path(options.output_dir).expanduser() if options.output_dir else source.parent
    destination.mkdir(parents=True, exist_ok=True)
    # Windows rename refuses existing destinations and publishes a complete file atomically.
    stem = source.stem + ("-compressed" if target == source_format else "-converted")
    suffix = SUFFIXES[target]
    temporary = None
    output = None
    try:
        with tempfile.NamedTemporaryFile(prefix=".image-compress-", suffix=".tmp", dir=destination, delete=False) as stream:
            temporary = Path(stream.name)
            stream.write(encoded)
        if cancel.is_set():
            raise Cancelled()
        for number in range(10000):
            candidate = destination / (stem + (f"-{number}" if number else "") + suffix)
            try:
                os.rename(temporary, candidate)
                output = candidate
                break
            except FileExistsError:
                continue
        else:
            raise ImageError("输出文件重名过多，请更换输出目录")
    finally:
        if temporary is not None:
            temporary.unlink(missing_ok=True)
    return Result(str(source), str(output), len(raw), len(encoded), note)
