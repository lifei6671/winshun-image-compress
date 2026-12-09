"""Bounded reference analysis and decoded-candidate checks in display space."""
from collections import Counter
from dataclasses import dataclass
from io import BytesIO

from image_safety import ImageError
from PIL import Image, ImageChops, ImageCms, ImageMath
try:
    import zxingcpp
except (ImportError, OSError):
    zxingcpp = None


@dataclass(frozen=True)
class Features:
    kind: str
    colors: int
    gradient: float
    edges: float
    transparent: bool


def analyze(work):
    preview = work.copy() if max(work.size) <= 192 else work.resize(
        (max(1, round(work.width*192/max(work.size))), max(1, round(work.height*192/max(work.size)))),
        Image.Resampling.NEAREST)
    colors = preview.getcolors(1024)
    count = len(colors) if colors else 1025
    gray = preview.convert("L")
    diff = ImageChops.difference(gray, ImageChops.offset(gray, 1, 0)).histogram()
    dy = ImageChops.difference(gray, ImageChops.offset(gray, 0, 1)).histogram()
    hist = [x+y for x,y in zip(diff, dy)]
    total = sum(hist)
    edges = sum(hist[35:])/total
    smooth = sum(hist[1:9])/total
    flat = hist[0]/total
    kind = "graphic" if count <= 128 or flat > .65 else ("mixed" if flat > .32 or count < 600 else "photo")
    return Features(kind, count, smooth, edges, work.mode == "RGBA")


def display_rgb(image, icc):
    rgb = image.convert("RGB") if image.mode != "RGB" else image
    if icc:
        try:
            src = ImageCms.ImageCmsProfile(BytesIO(icc))
            rgb = ImageCms.profileToProfile(rgb, src, ImageCms.createProfile("sRGB"), outputMode="RGB")
        except (OSError, ImageCms.PyCMSError, ValueError) as exc:
            raise ImageError("ICC 配置无法应用到解码结果") from exc
    return rgb


def planes(work, icc, gamma=None):
    rgb = display_rgb(work, icc)
    if gamma:
        from image_inputs import gamma_to_srgb
        rgb = gamma_to_srgb(rgb, gamma)
    if work.mode != "RGBA":
        return [rgb]
    a = work.getchannel("A")
    return [Image.composite(rgb, Image.new("RGB", rgb.size, bg), a) for bg in ("white", "black")]


def block_moments(gray):
    values = gray.convert("F")
    square = ImageMath.lambda_eval(lambda p: p["x"] * p["x"], x=values)
    return values, tuple(values.reduce(8).get_flattened_data()), tuple(square.reduce(8).get_flattened_data())


def block_ssim(reference, gray):
    x, means, squares = reference
    y, other_means, other_squares = block_moments(gray)
    cross = ImageMath.lambda_eval(lambda p: p["x"]*p["y"], x=x, y=y).reduce(8)
    scores = []
    for a,b,aa,bb,ab in zip(means, other_means, squares, other_squares, cross.get_flattened_data()):
        variance = max(0, aa-a*a) + max(0, bb-b*b)
        scores.append((2*a*b+6.5025)*(2*(ab-a*b)+58.5225) / ((a*a+b*b+6.5025)*(variance+58.5225)))
    return sum(scores)/len(scores)


def views(image):
    """Overview plus unscaled detail patches from a spatially distributed grid."""
    factor = min(1, 192 / max(image.size))
    size = tuple(max(1, round(x*factor)) for x in image.size)
    if size == image.size:
        return [image.convert("L")]
    out = [image.resize(size, Image.Resampling.LANCZOS).convert("L")]
    width, height = min(64,image.width), min(64,image.height)
    for fy,fx in ((0,0),(.25,.75),(.5,.5),(.75,.25),(1,1)):
        x, y = round((image.width-width)*fx), round((image.height-height)*fy)
        out.append(image.crop((x,y,x+width,y+height)).convert("L"))
    return out


def qr_payloads(rgb):
    if zxingcpp is None:
        return None
    gray = rgb.convert("L")
    # Native decoder downsamples internally and reports multiple codes.
    return Counter(item.bytes for item in zxingcpp.read_barcodes(gray, formats=zxingcpp.BarcodeFormat.QRCode)
                   if item.valid)


@dataclass(frozen=True)
class Score:
    structure: float
    detail: float
    local_error: float
    alpha_error: int
    qr_equal: bool

    def meets(self, limits):
        return (self.structure >= limits[0] and self.detail >= limits[1] and
                self.local_error <= limits[2] and self.alpha_error <= limits[3] and self.qr_equal)


class Evaluator:
    def __init__(self, work, icc, features, gamma=None):
        self.work = work
        self.icc = icc
        self.gamma = gamma
        self.planes = planes(work, icc, gamma)
        self.reference = [[block_moments(v) for v in views(p)] for p in self.planes]
        self.codes = [qr_payloads(p) for p in self.planes]
        self.features = features

    @staticmethod
    def write_proxy(plane, path):
        ratio = min(1, (4_000_000 / (plane.width*plane.height))**.5)
        size = tuple(max(1, round(ratio * n)) for n in plane.size)
        rgb = plane.resize(size, Image.Resampling.LANCZOS, reducing_gap=2) if ratio < 1 else plane
        rgb.save(path, compress_level=1, icc_profile=None, exif=b"")

    def perceptual(self, directory, cancel, deadline):
        from image_codecs import run_tool
        from pathlib import Path
        directory = Path(directory)
        scores, details = [], []
        for i, plane in enumerate(self.candidate_planes):
            ref = directory / f"ref-{i}.png"
            if not ref.exists():
                self.write_proxy(self.planes[i], ref)
            out = directory / "test.png"
            self.write_proxy(plane, out)
            def compare(reference):
                return float(run_tool("ssimulacra2", [str(reference), str(out)], b"", cancel, deadline))
            scores.append(compare(ref))
            if min(plane.size) >= 128 and max(plane.size) > 192:
                x,y = self.worst_blocks[i]
                x = min(max(0,8*x-60),plane.width-128)
                y = min(max(0,8*y-60),plane.height-128)
                box = (x,y,x+128,y+128)
                local = directory / "detail.png"
                self.write_proxy(self.planes[i].crop(box),local)
                self.write_proxy(plane.crop(box),out)
                details.append(compare(local))
        return min(scores), min(details) if details else None

    def evaluate(self, decoded):
        if decoded.size != self.work.size:
            raise ValueError("候选结果改变了尺寸")
        if decoded.info.get("icc_profile") != self.icc:
            raise ValueError("候选结果改变了 ICC 配置")
        if self.work.mode == "RGB" and ("A" in decoded.getbands() or "transparency" in decoded.info):
            rgba = decoded.convert("RGBA")
            if rgba.getchannel("A").getextrema()[0] != 255:
                raise ValueError("候选结果引入了透明像素")
            normalized = rgba.convert("RGB")
        else:
            normalized = decoded.convert(self.work.mode)
        alpha = 0
        if self.work.mode == "RGBA":
            alpha = ImageChops.difference(self.work.getchannel("A"), normalized.getchannel("A")).getextrema()[1]
        other = planes(normalized, self.icc, self.gamma)
        self.candidate_planes = other
        scores, details, worst = [], [], 0
        self.worst_blocks = []
        for source, candidate, cached in zip(self.planes, other, self.reference):
            delta = ImageChops.difference(source, candidate)
            # Worst full-resolution 8x8 mean channel error catches an isolated colored glyph.
            r,g,b = delta.reduce(8).split()
            errors = ImageChops.lighter(ImageChops.lighter(r,g),b)
            peak = errors.getextrema()[1]
            at = errors.tobytes().index(peak)
            self.worst_blocks.append((at % errors.width, at // errors.width))
            worst = max(worst, peak)
            vals = [block_ssim(a,b) for a,b in zip(cached, views(candidate))]
            scores.append(vals[0])
            details.append(min(vals))
        qr = all(not codes or codes == qr_payloads(p) for codes,p in zip(self.codes,other))
        if any(codes is None for codes in self.codes):
            # Without a QR decoder, allow only exact displayed pixels for graphic inputs.
            qr = self.features.kind == "photo" or all(
                ImageChops.difference(a,b).getbbox() is None for a,b in zip(self.planes, other))
        return Score(min(scores), min(details), worst, alpha, qr)
