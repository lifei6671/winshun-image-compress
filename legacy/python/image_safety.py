"""Input limits, pixel/display checks and exclusive publication."""
from io import BytesIO
import os

from PIL import Image, ImageChops

MAX_INPUT = 128 * 1024**2
MAX_PIXELS = 36_000_000
MAX_FRAME_PIXELS = 64_000_000
MAX_FRAMES = 512


from image_output import ImageError, Cancelled, check_cancel, publish


def read_input(path):
    with path.open("rb") as stream:
        if os.fstat(stream.fileno()).st_size > MAX_INPUT:
            raise ImageError("源文件超过 128 MiB")
        raw = stream.read(MAX_INPUT + 1)
    if len(raw) > MAX_INPUT:
        raise ImageError("源文件超过 128 MiB")
    return raw


def available_memory():
    if os.name == "nt":
        import ctypes
        class MemoryStatus(ctypes.Structure):
            _fields_ = [("length", ctypes.c_uint32), ("load", ctypes.c_uint32),
                        ("total", ctypes.c_uint64), ("available", ctypes.c_uint64),
                        ("other", ctypes.c_uint64 * 5)]
        status = MemoryStatus()
        status.length = ctypes.sizeof(status)
        if ctypes.windll.kernel32.GlobalMemoryStatusEx(ctypes.byref(status)):
            return status.available
    elif "SC_AVPHYS_PAGES" in os.sysconf_names:
        return os.sysconf("SC_AVPHYS_PAGES") * os.sysconf("SC_PAGE_SIZE")
    return 1024**3


def validate_frames(image, raw, cancel):
    if image.format == "PNG":
        with Image.open(BytesIO(raw)) as probe:
            probe.verify()
    count = getattr(image, "n_frames", 1)
    if count > MAX_FRAMES:
        raise ImageError("帧数超过安全处理预算")
    total = 0
    memory = min(1536 * 1024**2, available_memory() // 2)
    for index in range(count):
        check_cancel(cancel)
        image.seek(index)
        pixels = image.width * image.height
        total += pixels
        if pixels > MAX_PIXELS or total > MAX_FRAME_PIXELS or 32 * pixels + 3 * len(raw) > memory:
            raise ImageError("图片超过尺寸或可用内存预算")
        image.load()
    image.seek(0)
    if image.format == "ICO":
        if image.ico.nb_items > MAX_FRAMES:
            raise ImageError("图标包含过多图层")
        for i in range(image.ico.nb_items):
            image.ico.frame(i).load()


def precision_supported(image, raw):
    try:
        for index in range(getattr(image, "n_frames", 1)):
            image.seek(index)
            if image.format == "AVIF":
                return False
            if image.format == "PNG" and raw[24] == 16 and raw[25] in (2, 4, 6):
                return False
            if image.format == "HEIF" and image.info.get("bit_depth", 8) > 8:
                return False
            if image.format == "TIFF":
                bits = image.tag_v2.get(258, (8,))
                if max((bits,) if isinstance(bits, int) else bits) > 8 and image.mode not in ("I;16", "I;16L", "I;16B", "I", "F"):
                    return False
        return True
    finally:
        image.seek(0)


def pixels_equal(first, second):
    if first.size != second.size:
        return False
    numeric = {"I", "I;16", "I;16L", "I;16B", "F", "CMYK"}
    if first.mode in numeric or second.mode in numeric:
        return first.mode == second.mode and first.tobytes() == second.tobytes()
    left = first if first.mode == "RGBA" else first.convert("RGBA")
    right = second if second.mode == "RGBA" else second.convert("RGBA")
    return ImageChops.difference(left, right).getbbox(alpha_only=False) is None


def display_info(image):
    info = image.info
    return (info.get("icc_profile"), image.getexif().get(274, 1), info.get("gamma"),
            info.get("chromaticity"), info.get("srgb"), info.get("default_image", False))


def verify_lossless(original, encoded, original_raw=None):
    from image_inputs import png_chunks, aspect, physical_dpi, carries_srgb_nclx, srgb_profile
    if original_raw is not None and original.format == "PNG":
        protected = png_chunks(original_raw)
        if encoded.startswith(b"\x89PNG"):
            if protected != png_chunks(encoded):
                return False
        elif protected.keys() - {b"pHYs"}:
            return False
    try:
        with Image.open(BytesIO(encoded)) as check:
            if original.format == check.format == "JPEG":
                if (original.quantization != check.quantization or original.layer != check.layer or
                    any(original.info.get(k) != check.info.get(k) for k in
                        ("exif", "xmp", "icc_profile", "jfif_unit", "jfif_density", "adobe_transform"))):
                    return False
            count = getattr(original, "n_frames", 1)
            if getattr(check, "n_frames", 1) != count or (count > 1 and original.info.get("loop") != check.info.get("loop")):
                return False
            for index in range(count):
                original.seek(index)
                check.seek(index)
                original.load()
                check.load()
                if original.format == check.format == "TIFF":
                    tags = (258, 262, 277, 338, 339)
                    if any(original.tag_v2.get(key) != check.tag_v2.get(key) for key in tags):
                        return False
                dpi = physical_dpi(original)
                if dpi:
                    other = physical_dpi(check)
                    if not other or any(abs(x-y) > .51 for x,y in zip(dpi,other)):
                        return False
                if abs(aspect(original) - aspect(check)) > .001 * aspect(original):
                    return False
                expected = display_info(original)
                if check.format != "HEIF" and carries_srgb_nclx(original):
                    expected = (srgb_profile(), *expected[1:])
                if expected != display_info(check) or not pixels_equal(original, check):
                    return False
                if count > 1 and original.info.get("duration", 0) != check.info.get("duration", 0):
                    return False
                if index == 0 and count > 1 and original.format == "GIF" and "loop" in original.info:
                    # At a loop boundary the previous cycle's canvas may remain.
                    # Only optimize loops whose first frame repaints the entire canvas.
                    for frame in (original, check):
                        if (getattr(frame,"dispose_extent",None) != (0,0,*frame.size) or
                                frame.convert("RGBA").getchannel("A").getextrema()[0] != 255):
                            return False
            return True
    finally:
        original.seek(0)
