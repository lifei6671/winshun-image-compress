"""Local native/Python comparison; development tool, never part of the runtime.

Example (use a fresh output directory):
  python -B tools/benchmark-native.py --native build/native/stage/WinShunImageCompress.exe \
    --python-plugin C:/temporary/python-2.1.2 --output C:/temporary/native-benchmark

Private inputs and their outputs stay local. Do not publish the output directory
when --private or --heic is used. No network requests are made by this tool.
An archived baseline can be restored outside the worktree with:
  git archive archive/python-2.1.2 --output=C:/temporary/python-2.1.2.zip
Extract that archive outside the worktree and restore its pinned vendor wheels
from the old installed plugin or requirements-win-x64.lock before passing it as
--python-plugin. Git does not track vendor/. An intact old installed plugin is
also accepted. The current worktree is never checked out or modified.
"""

import argparse
import hashlib
import importlib.util
import json
import math
import os
from pathlib import Path
import platform
import statistics
import subprocess
import sys
import time

ROOT = Path(__file__).resolve().parents[1]
MODES = ("smart", "high", "extreme", "lossless", "lossy", "jpeg")
PUBLIC = (
    ("public-iphone5s", "Cheonmasan_Station_20131130_111426.jpg",
     "a424dfc8c3b0debc4ecbd114addda93bceb90a8ae7c39df0dd31a19148341ead"),
    ("public-iphone13-mpo", "Apple_IPhone_2024.jpg",
     "a8a4058ca272dc40e802b8d5e102c643f0aa0cbb941db0ebdb0cbddca30bcafa"),
)
OLD_WORKER = r'''
import dataclasses,json,sys,time
from pathlib import Path
sys.path.insert(0,sys.argv[1])
import image_engine as engine
source,destination,mode=sys.argv[2:5]
options=engine.Options("lossy" if mode=="jpeg" else mode,"jpg" if mode=="jpeg" else "auto",90 if mode=="jpeg" else 80,destination)
started=time.perf_counter()
try:
    result=engine.process_file(Path(source),options)
    value=dataclasses.asdict(result)
    value["python_api_s"]=time.perf_counter()-started
    print(json.dumps(value,ensure_ascii=True))
except Exception as exc:
    print(json.dumps({"error":str(exc)},ensure_ascii=True));sys.exit(1)
'''


def sha(path):
    digest = hashlib.sha256()
    with Path(path).open("rb") as file:
        for block in iter(lambda: file.read(1024 * 1024), b""):
            digest.update(block)
    return digest.hexdigest()


def imaging(old=None):
    # The development interpreter may use the already installed, pinned wheels.
    for base in (old, ROOT):
        if base and (base / "vendor/PIL").is_dir():
            sys.path.insert(0, str(base / "vendor"))
            break
    from PIL import Image, ImageChops, ImageDraw, ImageFont
    try:
        from pillow_heif import register_heif_opener
        register_heif_opener(decode_threads=2)
    except ImportError:
        pass
    return Image, ImageChops, ImageDraw, ImageFont


def inspect(path, Image):
    with Image.open(path) as image:
        orientation = image.getexif().get(274, 1)
        displayed = image.size[::-1] if orientation in (5, 6, 7, 8) else image.size
        return {"format": canonical(image.format), "width": image.width,
                "height": image.height, "frames": getattr(image, "n_frames", 1),
                "display_width": displayed[0], "display_height": displayed[1],
                "orientation": orientation, "mode": image.mode, "bytes": Path(path).stat().st_size}


def canonical(name):
    value = (name or "").lower()
    return {"jpeg": "jpg", "mpo": "jpg", "heif": "heic", "tif": "tiff"}.get(value, value)


def fixtures(directory, Image, ImageDraw, ImageFont):
    directory.mkdir()
    result = []

    def save(image, name, category, **kwargs):
        path = directory / name
        image.save(path, **kwargs)
        result.append({"id": path.stem, "path": path, "category": category,
                       "private": False, "source": "original deterministic generated fixture"})

    width, height = 1280, 800
    gradient = Image.new("RGB", (width, height))
    gradient.putdata([(x * 255 // (width - 1), y * 255 // (height - 1),
                       (x + y) * 255 // (width + height - 2))
                      for y in range(height) for x in range(width)])
    save(gradient, "gradient.png", "gradient")
    save(gradient, "gradient-jpeg.jpg", "already-compressed-gradient", quality=95, subsampling=0)
    icon = Image.new("RGBA", (512, 512), (0, 0, 0, 0))
    draw = ImageDraw.Draw(icon)
    draw.rounded_rectangle((48, 64, 464, 448), 52, fill=(33, 131, 88, 235),
                           outline=(61, 214, 140, 255), width=12)
    draw.ellipse((312, 110, 384, 182), fill=(255, 214, 50, 240))
    draw.polygon(((86, 378), (218, 208), (300, 310), (362, 250), (434, 378)),
                 fill=(255, 255, 255, 225))
    save(icon, "transparent-icon.png", "transparent-icon")
    font_path = Path(os.environ.get("WINDIR", "C:/Windows")) / "Fonts/msyh.ttc"
    font = ImageFont.truetype(str(font_path), 19) if font_path.exists() else ImageFont.load_default(size=19)
    screenshot = Image.new("RGB", (1440, 1000), "#191919")
    draw = ImageDraw.Draw(screenshot)
    draw.rectangle((0, 0, 1439, 55), fill="#222222")
    draw.text((24, 15), "Image Compressor   Settings   Queue", font=font, fill="#eeeeee")
    draw.rectangle((0, 56, 235, 999), fill="#202020")
    for i, word in enumerate(("Images", "Compression", "Output", "History")):
        draw.text((24, 96 + i * 52), word, font=font, fill="#b4b4b4")
    lines = ["def compress_image(source, options):", "    # preserve the original file",
             "    image = decode(source)", "    for quality in (80, 87, 95):",
             "        candidate = encode(image, quality=quality)",
             "        if validate(image, candidate):", "            return publish(candidate)",
             "    return retain_original(source)"]
    for i in range(25):
        draw.text((270, 92 + i * 31), f"{i+1:02d}  " + lines[i % len(lines)],
                  font=font, fill=("#eeeeee", "#3dd68c", "#f76b15")[i % 3])
    save(screenshot, "code-screenshot.png", "software-code-screenshot")
    qr_note = "qrcode unavailable; QR fixture omitted"
    if importlib.util.find_spec("qrcode"):
        import qrcode
        qr = qrcode.QRCode(version=3, error_correction=qrcode.constants.ERROR_CORRECT_M,
                           box_size=12, border=4)
        qr.add_data("https://example.com/local-image-compression?fixture=20261209")
        qr.make(fit=True)
        save(qr.make_image().convert("RGB"), "qr.png", "qr")
        qr_note = "qrcode fixture included"
    return result, {"font": font_path.name if font_path.exists() else "Pillow default",
                    "font_sha256": sha(font_path) if font_path.exists() else None, "qr": qr_note}


def percentile(values, fraction):
    if not values:
        return None
    values = sorted(values)
    at = (len(values) - 1) * fraction
    lo, hi = math.floor(at), math.ceil(at)
    return values[lo] + (values[hi] - values[lo]) * (at - lo)


def redact(text, source):
    text = str(text)
    for value in (str(source), str(source).replace("\\", "/"), source.name):
        text = text.replace(value, "<private-input>")
    return text


def measure(sample, method, mode, repeat, args, image_tools):
    Image, ImageChops, _, _ = image_tools
    source = sample["path"]
    destination = args.output / "outputs" / method / sample["id"] / mode / str(repeat)
    destination.mkdir(parents=True)
    if method == "native":
        command = [str(args.native), "--process", str(source), "--mode", mode,
                   "--output-dir", str(destination)]
    else:
        command = [sys.executable, "-B", "-X", "utf8", "-c", OLD_WORKER,
                   str(args.python_plugin), str(source), str(destination), mode]
    row = {"input_id": sample["id"], "private": sample["private"], "method": method,
           "mode": mode, "repeat": repeat, "input": sample["info"], "success": False}
    if method == "native":
        row["native_app_sha256"] = args.native_app_sha256
    else:
        row["python_engine_sha256"] = args.python_engine_sha256
    started = time.perf_counter()
    try:
        completed = subprocess.run(command, capture_output=True, timeout=args.timeout,
                                   env=dict(os.environ, PYTHONDONTWRITEBYTECODE="1"))
        row["wall_s"] = time.perf_counter() - started
        lines = completed.stdout.decode("utf-8", "replace").strip().splitlines()
        result = json.loads(lines[-1]) if lines else {}
        if completed.returncode or result.get("error"):
            raise RuntimeError(result.get("error") or completed.stderr.decode("utf-8", "replace")[-1000:]
                               or f"exit {completed.returncode}")
        output = Path(result["output"]).resolve()
        if not output.is_relative_to(destination.resolve()):
            raise RuntimeError("encoder output escaped this run's destination")
        if sample["private"]:
            # Avoid disclosing the original basename through the artifact index.
            anonymous = destination / ("private-result" + output.suffix.lower())
            output.rename(anonymous)
            output = anonymous
        row["output"] = inspect(output, Image)
        row["output_file"] = str(output.relative_to(args.output))
        row["sha256"] = sha(output)
        row["retained_original_bytes"] = row["sha256"] == sample["sha256"]
        row["same_format"] = row["output"]["format"] == sample["info"]["format"]
        row["same_dimensions"] = all(row["output"][field] == sample["info"][field]
                                      for field in ("display_width", "display_height", "frames"))
        row["expected_format"] = "jpg" if mode == "jpeg" else sample["info"]["format"]
        row["expected_output"] = row["same_dimensions"] and row["output"]["format"] == row["expected_format"]
        row["note"] = result.get("note", "")
        row["metrics"] = result.get("metrics", {})
        row["python_api_s"] = result.get("python_api_s")
        row["pixels_equal"] = None
        # This is decoded code-value equality, not a color-managed quality score.
        if row["same_dimensions"] and sample["info"]["frames"] == 1:
            from PIL import ImageOps
            with Image.open(source) as left, Image.open(output) as right:
                a = ImageOps.exif_transpose(left).convert("RGBA")
                b = ImageOps.exif_transpose(right).convert("RGBA")
                row["pixels_equal"] = not any(high for low, high in ImageChops.difference(a, b).getextrema())
        row["input_unchanged"] = sha(source) == sample["sha256"]
        if not row["input_unchanged"]:
            raise RuntimeError("encoder changed the source file")
        row["success"] = True
    except Exception as error:
        row.setdefault("wall_s", time.perf_counter() - started)
        row["error"] = str(error)
    if sample["private"]:
        for key in ("note", "error"):
            if key in row:
                row[key] = redact(row[key], source)
    return row


def summarize(rows):
    result = []
    for method, mode in sorted({(r["method"], r["mode"]) for r in rows}):
        group = [r for r in rows if r["method"] == method and r["mode"] == mode]
        okay = [r for r in group if r["success"]]
        valid = [r for r in okay if r["expected_output"]]
        times = [r["wall_s"] for r in okay]
        result.append({"method": method, "mode": mode, "runs": len(group), "success": len(okay),
                       "failures": len(group) - len(okay), "format_or_dimension_mismatch": len(okay) - len(valid),
                       "retained_original_runs": sum(r["retained_original_bytes"] for r in okay),
                       "wall_p50_s": statistics.median(times) if times else None,
                       "wall_p95_s": percentile(times, .95),
                       "comparable_input_bytes": sum(r["input"]["bytes"] for r in valid),
                       "comparable_output_bytes": sum(r["output"]["bytes"] for r in valid)})
    return result


def report(args, samples, rows, environment):
    manifest = [{key: value for key, value in s.items() if key != "path"} for s in samples]
    aggregates = summarize(rows)
    comparison = []
    if args.python_plugin:
        by_key = {(r["input_id"], r["method"], r["mode"], r["repeat"]): r for r in rows}
        for row in rows:
            if row["method"] != "native" or not row["success"]:
                continue
            old = by_key.get((row["input_id"], "python", row["mode"], row["repeat"]))
            if not old or not old["success"]:
                continue
            comparable = row["expected_output"] and old["expected_output"] and row["output"]["format"] == old["output"]["format"]
            comparison.append({"input_id": row["input_id"], "mode": row["mode"], "repeat": row["repeat"],
                               "same_format_dimensions_mode": comparable,
                               "native_bytes": row["output"]["bytes"], "python_bytes": old["output"]["bytes"],
                               "both_exact_decoded_pixels": comparable and row["pixels_equal"] is True and old["pixels_equal"] is True,
                               "native_retained": row["retained_original_bytes"], "python_retained": old["retained_original_bytes"]})
    value = {"schema": 1, "environment": environment, "inputs": manifest,
             "summary": aggregates, "paired": comparison, "runs": rows}
    (args.output / "results.json").write_text(json.dumps(value, ensure_ascii=False, indent=2), encoding="utf-8")
    lines = ["# C++ 与 Python 本地基准", "", "计时是独立 CLI 的端到端耗时，包含进程启动，不含本工具事后解码；P50/P95 仅统计成功调用。",
             "格式或尺寸不匹配另计。相同模式和格式不代表相同画质；metrics 是各版本自己的门槛，不能把评分当保真百分比。",
             "pixels_equal 仅比较单帧解码 RGBA 码值，不能代替 ICC/方向/多页显示语义验证。",
             "私有输入未复制到 samples；其编码产物仍属私有图片，请勿发布整个输出目录。", "",
             "| 实现 | 模式 | 成功/总数 | 格式尺寸不匹配 | 原字节保留 | P50 秒 | P95 秒 |", "|---|---|---:|---:|---:|---:|---:|"]
    for item in aggregates:
        p50 = "—" if item["wall_p50_s"] is None else f'{item["wall_p50_s"]:.3f}'
        p95 = "—" if item["wall_p95_s"] is None else f'{item["wall_p95_s"]:.3f}'
        lines.append(f'| {item["method"]} | {item["mode"]} | {item["success"]}/{item["runs"]} | {item["format_or_dimension_mismatch"]} | {item["retained_original_runs"]} | {p50} | {p95} |')
    exact = [r for r in comparison if r["both_exact_decoded_pixels"]]
    lines += ["", f"严格相同解码码值且同格式/尺寸/模式的配对：{len(exact)} 次；旧版总字节 {sum(r['python_bytes'] for r in exact):,}，原生版 {sum(r['native_bytes'] for r in exact):,}。重复运行单独计次。",
              "", "逐图大小、尺寸、失败、编码说明、原字节回退、参数及工具哈希见 [results.json](results.json)。"]
    (args.output / "README.md").write_text("\n".join(lines) + "\n", encoding="utf-8")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--native", required=True, type=Path)
    parser.add_argument("--python-plugin", type=Path)
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--private", type=Path)
    parser.add_argument("--heic", type=Path)
    parser.add_argument("--public-cache", type=Path,
                        default=Path(os.environ.get("WINSHUN_BENCH_CACHE", Path.home()/".codex/tmp/winshun-smart-benchmark-cache")))
    parser.add_argument("--modes", nargs="+", choices=MODES, default=["smart", "lossless", "jpeg"])
    parser.add_argument("--inputs", nargs="+", help="Run only the listed input IDs (see an existing results.json)")
    parser.add_argument("--repeats", type=int, default=3)
    parser.add_argument("--timeout", type=float, default=90)
    args = parser.parse_args()
    if not 1 <= args.repeats <= 20 or not 1 <= args.timeout <= 600:
        parser.error("repeats must be 1..20; timeout must be 1..600 seconds")
    for name in ("native", "private", "heic"):
        path = getattr(args, name)
        if path:
            path = path.resolve(strict=True)
            if not path.is_file():
                parser.error(f"--{name} must be a file")
            setattr(args, name, path)
    if args.python_plugin:
        args.python_plugin = args.python_plugin.resolve(strict=True)
        if not (args.python_plugin / "image_engine.py").is_file():
            parser.error("--python-plugin must contain the restored image_engine.py")
    args.output = args.output.resolve()
    if args.output.exists() and any(args.output.iterdir()):
        parser.error("--output must be a fresh or empty directory; existing results are never overwritten")
    args.output.mkdir(parents=True, exist_ok=True)
    image_tools = imaging(args.python_plugin)
    Image, _, ImageDraw, ImageFont = image_tools
    samples, fixture_info = fixtures(args.output / "samples", Image, ImageDraw, ImageFont)
    for identifier, filename, expected in PUBLIC:
        source = args.public_cache / "originals" / filename
        if source.is_file():
            if sha(source) != expected:
                raise ValueError(f"public sample hash mismatch: {filename}")
            samples.append({"id": identifier, "path": source.resolve(), "private": False,
                            "category": "phone", "source": "https://commons.wikimedia.org/wiki/File:" + filename,
                            "license": "CC0-1.0"})
    for name, identifier in (("private", "private-png"), ("heic", "private-heic")):
        if getattr(args, name):
            samples.append({"id": identifier, "path": getattr(args, name), "private": True,
                            "category": "locally-authorized", "source": "private, local use only"})
    if args.inputs:
        unknown = set(args.inputs) - {s["id"] for s in samples}
        if unknown:
            parser.error("unavailable input IDs: " + ", ".join(sorted(unknown)))
        samples = [sample for sample in samples if sample["id"] in args.inputs]
    for sample in samples:
        sample["sha256"] = sha(sample["path"])
        sample["info"] = inspect(sample["path"], Image)
    environment = {"python": platform.python_version(), "platform": platform.platform(),
                   "pillow": Image.__version__, "script_sha256": sha(Path(__file__)),
                   "native_sha256": sha(args.native), "fixtures": fixture_info,
                   "repeats": args.repeats, "modes": args.modes, "selected_inputs": args.inputs,
                   "measurement": "CLI wall seconds including startup; post-run inspection excluded",
                   "python_baseline_source_sha256": sha(args.python_plugin/"image_engine.py") if args.python_plugin else None}
    if args.python_plugin:
        manifest = args.python_plugin / "plugin.json"
        environment["python_baseline_version"] = json.loads(manifest.read_text(encoding="utf-8")).get("version") if manifest.exists() else None
        environment["python_baseline_modules"] = {p.name: sha(p) for p in sorted(args.python_plugin.glob("image_*.py"))}
    dll = args.native.with_name("ImageCompressApp.dll")
    environment["native_app_sha256"] = sha(dll) if dll.exists() else None
    args.native_app_sha256 = environment["native_app_sha256"]
    args.python_engine_sha256 = environment["python_baseline_source_sha256"]
    rows = []
    for sample in samples:
        for mode in args.modes:
            for repeat in range(args.repeats):
                for method in (["python", "native"] if args.python_plugin else ["native"]):
                    row = measure(sample, method, mode, repeat, args, image_tools)
                    rows.append(row)
                    print(f'{method} {sample["id"]} {mode} #{repeat}: {"ok" if row["success"] else "failed"} {row["wall_s"]:.3f}s', flush=True)
                    # Preserve usable partial results if a later invocation is interrupted.
                    report(args, samples, rows, environment)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
