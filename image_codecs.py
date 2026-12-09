"""Local codec adapters. Every candidate starts from the same source pixels."""
from io import BytesIO
from pathlib import Path
import os
import subprocess
import time

from PIL import Image
import imagequant

from image_inputs import png_options
from image_safety import ImageError, check_cancel

ROOT = Path(__file__).resolve().parent
PROGRAMS = {
    "ssimulacra2": ROOT / "bin/ssimulacra2/ssimulacra2.exe",
    "oxipng": ROOT / "bin/oxipng/oxipng.exe",
    "mozjpeg": ROOT / "bin/mozjpeg/cjpeg.exe",
    "gifsicle": ROOT / "bin/gifsicle/gifsicle.exe",
    "jpegtran": ROOT / "bin/jpegtran.exe",
}


def capabilities():
    from pillow_heif import libheif_info
    result = {key: path.is_file() and os.name == "nt" for key, path in PROGRAMS.items()}
    result["heic"] = "x265" in libheif_info()["encoders"]
    return result


def run_tool(name, args, data, cancel, deadline):
    check_cancel(cancel)
    if time.monotonic() >= deadline:
        raise TimeoutError("已到编码时间预算")
    with subprocess.Popen([str(PROGRAMS[name]), *args], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                          stderr=subprocess.PIPE, creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0)) as proc:
        try:
            pending = data
            while True:
                check_cancel(cancel)
                remaining = deadline - time.monotonic()
                if remaining <= 0:
                    raise TimeoutError("编码器超时：" + name)
                try:
                    out, err = proc.communicate(pending, timeout=min(0.15, remaining))
                    break
                except subprocess.TimeoutExpired:
                    pending = None
            if proc.returncode or not out:
                raise ImageError(name + "：" + err.decode("utf-8", "replace")[:300])
            return out
        finally:
            if proc.poll() is None:
                proc.kill()
                proc.communicate()


def save(work, fmt, **options):
    with BytesIO() as stream:
        work.save(stream, fmt, **options)
        return stream.getvalue()


def optimize_png(raw, pixels, cancel, deadline, strict=False):
    level = "1" if pixels > 1_000_000 else "2"
    args = ["-q", "-o", level, "--threads", "2", "--stdout"]
    if strict:
        args += ["--nx"]
    return run_tool("oxipng", [*args, "-"], raw, cancel, deadline)


def quantize_png(work, rgba_bytes, colors, dither, floor, quality, data, chunks):
    indices, palette = imagequant.quantize_raw_rgba_bytes(rgba_bytes, *work.size,
        max_colors=colors, min_quality=floor, max_quality=quality, dithering_level=dither)
    indexed = Image.frombytes("P", work.size, indices)
    indexed.putpalette(palette, rawmode="RGBA")
    # The wrapper pads its palette to 256 entries. Writing only occupied entries
    # allows 1/2/4-bit output and avoids a 768-byte PLTE for tiny icons.
    used = indexed.getextrema()[1] + 1
    indexed.putpalette(palette[:used*4], rawmode="RGBA")
    return save(indexed, "PNG", compress_level=6, **png_options(data, chunks))


def webp(work, quality, method, lossless, data, alpha_quality=100):
    return save(work, "WEBP", quality=quality, method=method, lossless=lossless,
                exact=True, alpha_quality=alpha_quality, **data)


def avif(work, quality, sampling, speed, data):
    return save(work, "AVIF", quality=quality, subsampling=sampling, speed=speed,
                max_threads=2, alpha_premultiplied=False, **data)


def heic(work, quality, chroma, preset, threads, data):
    # A single still frame needs no frame parallelism. Limit x265's own WPP pool.
    params = {"preset": preset, "x265:frame-threads": "1",
              "x265:pools": "none" if threads == 1 else str(threads)}
    return save(work, "HEIF", quality=quality, tile_size=0, chroma=chroma,
                enc_params=params, **data)


def jpeg(work, quality, sampling, data, use_moz, cancel, deadline, progressive=True):
    if not use_moz:
        return save(work, "JPEG", quality=quality, subsampling=sampling, optimize=progressive,
                    progressive=progressive, **data)
    # Let Pillow serialize EXIF/ICC/XMP and JFIF DPI once on a one-pixel header.
    # Transfer only APPn markers, keeping MozJPEG's own scan and quantization tables.
    prefix = b""
    if data:
        header = save(Image.new("RGB", (1, 1)), "JPEG", **data)
        pos = 2
        while 0xe0 <= header[pos+1] <= 0xef:
            end = pos + 2 + int.from_bytes(header[pos+2:pos+4], "big")
            prefix += header[pos:end]
            pos = end
    samples = ("1x1,1x1,1x1", "2x1,1x1,1x1", "2x2,1x1,1x1")[sampling]
    encoded = run_tool("mozjpeg", ["-quality", str(quality), "-sample", samples, "-progressive"],
                       save(work, "PPM"), cancel, deadline)
    if prefix:
        start = 2
        if encoded[2:4] == b"\xff\xe0":
            start = 4 + int.from_bytes(encoded[4:6], "big")
        encoded = encoded[:2] + prefix + encoded[start:]
    return encoded


def lossless(image, target, raw, data, chunks, tools, cancel, deadline, strict=True):
    same = image.format == target
    count = getattr(image, "n_frames", 1)
    if count > 1 and not same:
        raise ImageError("动画或多页图片仅支持原格式")
    if target == "HEIF" and not same:
        # HEVC lossless alone still rounds during RGB -> YCbCr. Identity matrix
        # plus 4:4:4 can retain all RGB samples; the caller verifies each file.
        exact_data = dict(data, matrix_coefficients=0, color_primaries=1,
                          transfer_characteristics=13, full_range_flag=1)
        return heic(image, -1, 444, "veryfast", 1, exact_data), "HEIC 逐像素验证"
    if target == "JPEG":
        if not same:
            raise ImageError("JPG 不能从其他格式严格无损转换")
        if tools["jpegtran"]:
            return run_tool("jpegtran", ["-copy", "all", "-optimize", "-progressive"], raw, cancel, deadline), "JPEG 系数无损优化"
    elif target == "PNG":
        if same and tools["oxipng"]:
            return optimize_png(raw, image.width * image.height, cancel, deadline, strict=strict), "Oxipng 无损优化"
        if count == 1:
            return save(image, target, optimize=True, **png_options(data, chunks)), "PNG 无损优化"
    elif target == "GIF" and same and tools["gifsicle"]:
        return run_tool("gifsicle", ["-O2", "--careful", "-"], raw, cancel, deadline), "GIF 帧无损优化"
    elif target == "WEBP" and count == 1:
        return webp(image, 80, 4, True, data), "WebP 无损优化"
    elif target == "TIFF" and count == 1 and not same:
        return save(image, target, compression="tiff_adobe_deflate", **data), "TIFF 无损编码"
    elif target == "TIFF" and same:
        # save_all streams the source IFDs. Only rewrite baseline raster pages;
        # tagged/unsupported pages require preservation of the complete file.
        simple = {256, 257, 258, 259, 262, 273, 277, 278, 279, 284, 338}
        try:
            for i in range(count):
                check_cancel(cancel)
                image.seek(i)
                if not set(image.tag_v2).issubset(simple):
                    return raw, "保留 TIFF 页及元数据"
        finally:
            image.seek(0)
        return save(image,target,save_all=count>1,compression="tiff_adobe_deflate"), "TIFF 逐页无损优化"
    elif target in ("BMP", "GIF") and count == 1 and not same:
        return save(image, target), "无损转换"
    if same:
        return raw, "保留原始内容及图层"
    raise ImageError("该输出格式不能验证严格无损转换")
