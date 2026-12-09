"""Decode and prepare images with explicit display semantics."""
from functools import lru_cache
from io import BytesIO
import struct

from PIL import Image, ImageCms, ImageOps, PngImagePlugin

from image_safety import ImageError

PNG_DISPLAY = {b"gAMA", b"cHRM", b"sRGB", b"cICP", b"mDCV", b"cLLI", b"sBIT", b"bKGD", b"pHYs", b"hIST"}
HDR_CHUNKS = {b"cICP", b"mDCV", b"cLLI"}


def png_chunks(raw):
    chunks = {}
    at = 8
    while at + 12 <= len(raw):
        length, name = struct.unpack_from(">I4s", raw, at)
        if name in PNG_DISPLAY:
            chunks[name] = raw[at+8:at+8+length]
        at += 12 + length
    return chunks


def avif_sdr(raw):
    """Read item property boxes before trusting an 8-bit Pillow surface."""
    props = []
    declared_color = False
    def visit(start, end, level):
        if level > 4:
            return False
        while start < end:
            if end - start < 8:
                return False
            size, kind = struct.unpack_from(">I4s", raw, start)
            offset = start + 8
            if size == 1:
                if end - offset < 8:
                    return False
                size = struct.unpack_from(">Q", raw, offset)[0]
                offset += 8
            stop = start + size if size else end
            if stop < offset or stop > end:
                return False
            if kind in (b"meta", b"iprp", b"ipco"):
                if not visit(offset + (4 if kind == b"meta" else 0), stop, level+1):
                    return False
            elif kind == b"iinf":
                # Gain-map items (including the derived tone-mapped image) are not
                # represented by Pillow's 8-bit surface.
                if b"tmap" in raw[offset:stop] or b"hdrgainmap" in raw[offset:stop]:
                    return False
            elif kind in (b"pixi", b"av1C", b"colr", b"mdcv", b"clli", b"auxC", b"pasp", b"clap"):
                props.append((kind, raw[offset:min(stop, offset+128)]))
            start = stop
        return True
    if not visit(0, len(raw), 0):
        return False
    depths = []
    for kind, value in props:
        if kind == b"pixi":
            if len(value) < 6 or value[4] == 0 or len(value) != 5 + value[4]:
                return False
            depths.extend(value[5:])
        elif kind == b"av1C":
            if len(value) < 3 or value[2] & 0x60:
                return False
        elif kind == b"colr" and value.startswith(b"nclx"):
            declared_color = True
            if len(value) < 11:
                return False
            primaries, transfer = struct.unpack_from(">HH", value, 4)
            if primaries != 1 or transfer != 13:
                return False
        elif kind == b"colr" and value[:4] in (b"rICC", b"prof"):
            declared_color = True
        elif kind == b"pasp":
            if len(value) != 8 or value[:4] != value[4:]:
                return False
        elif kind in (b"clap", b"mdcv", b"clli") or (kind == b"auxC" and b"alpha" not in value):
            return False
    return bool(depths) and declared_color and all(bits == 8 for bits in depths)


def sensitive_source(image, raw, chunks):
    if image.mode in ("I", "I;16", "I;16B", "I;16L", "F") or chunks.keys() & HDR_CHUNKS:
        return True
    if image.format == "PNG":
        return raw[24] > 8
    if image.format == "AVIF":
        return not avif_sdr(raw)
    if image.format == "HEIF":
        profile = image.info.get("nclx_profile") or {}
        unsupported_color = (profile and (profile.get("color_primaries") != 1 or
                             profile.get("transfer_characteristics") != 13))
        extra_layers = any(image.info.get(k) for k in ("aux", "depth_images", "content_light_level",
                           "mastering_display_colour_volume", "mastering_display_color_volume"))
        return (image.info.get("bit_depth", 8) > 8 or extra_layers or aspect(image) != 1 or
                profile.get("transfer_characteristics") in (16, 18) or
                (unsupported_color and not image.info.get("icc_profile")))
    if image.format == "JPEG":
        return bool(image.info.get("mp") or image.info.get("hdrgm") or
                    any(b"hdrgm:" in item[1] or b"hdr-gain-map" in item[1] for item in image.applist))
    return False


HEIC_TIFF_TEXT = (270, 271, 272, 305, 306, 315, 33432)
TIFF_RASTER_TAGS = {254, 256, 257, 258, 259, 262, 266, 273, 274, 277, 278,
                    279, 282, 283, 284, 296, 317, 320, 322, 323, 324, 325, 338,
                    339, 700, 34675}


def heic_conversion_issue(image, raw):
    """Reject layers or display signals the 8-bit HEIC conversion cannot carry."""
    from image_heif import avif_to_heic_issue, icc_sdr_issue
    if image.format == "AVIF":
        return avif_to_heic_issue(raw, image)
    if image.format == "PNG" and png_chunks(raw).keys() & {b"bKGD", b"sBIT", b"hIST"}:
        return "HEIC 无法等价保存 PNG 的背景、有效位深或调色板统计"
    if image.format == "TIFF" and set(image.tag_v2) - TIFF_RASTER_TAGS - set(HEIC_TIFF_TEXT):
        return "TIFF 含有无法等价映射到 HEIC 的附加标签"
    icc = image.info.get("icc_profile")
    if icc and (issue := icc_sdr_issue(icc)):
        return issue
    xmp = metadata(image).get("xmp", b"")
    if isinstance(xmp, str):
        xmp = xmp.encode("utf-8")
    if any(tag in xmp.lower() for tag in (b"hdrgm:", b"hdr-gain-map", b"hdrgainmap", b"gainmap:")):
        return "源图带有 HDR 增益图元数据"
    return ""


def metadata(image):
    data = {key: image.info[key] for key in ("icc_profile", "exif", "xmp", "dpi") if image.info.get(key)}
    if image.format == "TIFF" and image.getexif().get(274, 1) != 1 and "exif" not in data:
        exif = Image.Exif()
        exif[274] = image.getexif()[274]
        data["exif"] = exif.tobytes()
    if not data.get("xmp") and image.info.get("XML:com.adobe.xmp"):
        xmp = image.info["XML:com.adobe.xmp"]
        data["xmp"] = xmp.encode("utf-8") if isinstance(xmp, str) else xmp
    return data


def physical_dpi(image):
    if image.info.get("dpi"):
        return tuple(float(v) for v in image.info["dpi"])
    exif = image.getexif()
    if exif.get(282) and exif.get(283) and exif.get(296, 2) in (2, 3):
        scale = 2.54 if exif.get(296, 2) == 3 else 1
        return tuple(float(exif[tag]) * scale for tag in (282,283))
    return None


def heic_metadata(image, data, transpose=False):
    """libheif carries physical resolution through EXIF, not the Pillow dpi option."""
    from fractions import Fraction
    if image.format == "TIFF":
        labels = {tag:image.tag_v2[tag] for tag in HEIC_TIFF_TEXT if tag in image.tag_v2}
        if labels:
            original = Image.Exif()
            if data.get("exif"):
                original.load(data["exif"])
            original.update(labels)
            data = dict(data, exif=original.tobytes())
        if 700 in image.tag_v2:
            data = dict(data, xmp=bytes(image.tag_v2[700]))
    dpi = physical_dpi(image)
    if not dpi:
        return data
    if transpose and image.getexif().get(274) in (5, 6, 7, 8):
        dpi = dpi[::-1]
    exif = Image.Exif()
    if data.get("exif"):
        exif.load(data["exif"])
    unit = exif.get(296, 2)
    scale = 2.54 if unit == 3 else 1.
    if unit in (2, 3) and all(abs(float(exif.get(tag,0))*scale - val) <= .01
                               for tag,val in zip((282,283),dpi)):
        return data
    if not all(0 < val < 2**31 for val in dpi):
        raise ImageError("不能在 HEIC 中表示源图的物理分辨率")
    exif[282], exif[283] = (Fraction(val).limit_denominator(10000) for val in dpi)
    exif[296] = 2
    return dict(data, exif=exif.tobytes())


def aspect(image):
    if image.info.get("pixel_aspect_ratio"):
        x, y = image.info["pixel_aspect_ratio"]
    elif image.info.get("dpi"):
        x, y = image.info["dpi"]
    elif image.info.get("aspect"):
        x, y = image.info["aspect"]
    elif image.info.get("jfif_density"):
        x, y = image.info["jfif_density"]
    else:
        return 1.
    if not x or not y:
        return 1.
    return float(x) / float(y)


def standard_primaries(image):
    white_rgb = (.3127, .3290, .6400, .3300, .3000, .6000, .1500, .0600)
    actual = image.info.get("chromaticity", white_rgb)
    return len(actual) == 8 and all(abs(a-b) < .0001 for a,b in zip(actual, white_rgb))


def gamma_to_srgb(work, gamma):
    if not 0 < gamma <= 10:
        raise ImageError("无法验证 PNG 伽马值")
    def srgb(n):
        linear = (n/255) ** (1/gamma)
        return round(255 * (12.92*linear if linear <= .0031308 else 1.055*linear**(1/2.4)-.055))
    lut = [srgb(i) for i in range(256)]
    rgb = work.convert("RGB").point(lut*3)
    if work.mode == "RGBA":
        rgb.putalpha(work.getchannel("A"))
    return rgb


@lru_cache(maxsize=1)
def srgb_profile():
    return ImageCms.ImageCmsProfile(ImageCms.createProfile("sRGB")).tobytes()


def carries_srgb_nclx(image):
    color = image.info.get("nclx_profile") or {}
    return (image.format == "HEIF" and not image.info.get("icc_profile")
            and (color.get("color_primaries"), color.get("transfer_characteristics")) == (1, 13))


def prepare(image, target):
    work = ImageOps.exif_transpose(image)
    data = metadata(work)
    alpha = "A" in work.getbands() or "transparency" in work.info
    if data.get("icc_profile") and work.mode not in ("RGB", "RGBA", "P"):
        try:
            source_profile = ImageCms.ImageCmsProfile(BytesIO(data["icc_profile"]))
            dest_profile = ImageCms.ImageCmsProfile(ImageCms.createProfile("sRGB"))
            converted = ImageCms.profileToProfile(work.convert("L") if work.mode == "LA" else work,
                source_profile, dest_profile, outputMode="RGB")
            if alpha:
                converted.putalpha(work.convert("RGBA").getchannel("A"))
            work = converted
            data["icc_profile"] = dest_profile.tobytes()
        except (ImageCms.PyCMSError, OSError, ValueError) as exc:
            raise ImageError("无法验证源图的 ICC 转换") from exc
    if alpha and target == "JPEG":
        rgba = work.convert("RGBA")
        work = Image.new("RGB", rgba.size, "white")
        work.paste(rgba, mask=rgba.getchannel("A"))
    else:
        mode = "RGBA" if alpha else "RGB"
        if work.mode != mode:
            work = work.convert(mode)
    if image.format == "PNG" and target != "PNG" and not data.get("icc_profile") and "srgb" not in image.info:
        if not standard_primaries(image):
            raise ImageError("目标格式不能可靠表示自定义 PNG 色度，请保留 PNG")
        if gamma := image.info.get("gamma"):
            work = gamma_to_srgb(work, gamma)
            data["icc_profile"] = ImageCms.ImageCmsProfile(ImageCms.createProfile("sRGB")).tobytes()
    if target != "HEIF" and carries_srgb_nclx(image):
        data["icc_profile"] = srgb_profile()
    return work, data


def png_options(data, chunks):
    options = data.copy()
    extra = PngImagePlugin.PngInfo()
    for name, value in chunks.items():
        extra.add(name, value)
    if xmp := options.pop("xmp", None):
        extra.add_itxt("XML:com.adobe.xmp", xmp.decode("utf-8") if isinstance(xmp, bytes) else xmp)
    options["pnginfo"] = extra
    return options
