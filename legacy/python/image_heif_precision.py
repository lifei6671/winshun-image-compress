"""Native-depth HEVC recompression and SDR error measurement for single opaque HEIC photos."""
from dataclasses import dataclass
from io import BytesIO
from math import sqrt

from PIL import Image, ImageMath

from image_heif import inspect_heif
from image_safety import MAX_INPUT


# The evaluator holds two packed 16-bit RGB surfaces alongside the 8-bit perceptual check.
MAX_NATIVE_PIXELS = 16_000_000
PROFILE_KEYS = ("color_primaries", "transfer_characteristics", "matrix_coefficients", "full_range_flag")
UNSUPPORTED_INFO = ("aux", "depth_images", "thumbnails", "metadata", "icc_profile", "content_light_level",
                    "mastering_display_colour_volume", "mastering_display_color_volume",
                    "ambient_viewing_environment", "nominal_diffuse_white_luminance")


def _errors(reference, candidate):
    """Measure every RGB code value and the worst 8×8 block without allocating full float RGB images."""
    width, height = reference.size  # one I;16 sample per channel, width is 3 × image width
    rows = max(8, min(128, (262144 // width // 8) * 8))
    squared_sum = worst_block = 0.0
    peak = 0
    for y in range(0, height, rows):
        stripe = (0, y, width, min(y + rows, height))
        a = reference.crop(stripe).convert("I")
        b = candidate.crop(stripe).convert("I")
        absolute = ImageMath.lambda_eval(lambda e: abs(e["a"] - e["b"]), a=a, b=b)
        squared = ImageMath.lambda_eval(lambda e: e["a"] * e["a"], a=absolute)
        mean_square = squared.convert("F").resize((1, 1), Image.Resampling.BOX).getpixel((0, 0))
        squared_sum += mean_square * width * a.height
        peak = max(peak, absolute.getextrema()[1])
        worst_block = max(worst_block, absolute.convert("F").reduce((24, 8)).getextrema()[1])
    return sqrt(squared_sum / (width * height)), worst_block, peak


@dataclass
class PrecisionHEIC:
    native: object
    plane: Image.Image
    facts: object

    @property
    def depth(self):
        return self.facts.depth

    @property
    def chroma(self):
        return self.native.info["chroma"]

    @classmethod
    def open(cls, raw, facts=None):
        if not raw or len(raw) > MAX_INPUT:
            return None
        facts = facts if facts is not None else inspect_heif(raw)
        if (not facts.safe_to_encode or facts.depth not in (10, 12) or facts.has_alpha or facts.icc_sha256
                or not facts.nclx or facts.nclx[:2] != (1, 13) or facts.nclx[2] not in (1, 6)
                or not facts.size or max(facts.size) > 16384 or facts.size[0] * facts.size[1] > MAX_NATIVE_PIXELS):
            return None
        try:
            import pillow_heif

            native = pillow_heif.open_heif(raw, convert_hdr_to_8bit=False, hdr_to_16bit=False)
            info = native.info
            if (len(native) != 1 or native.size != facts.size or native.mode != f"RGB;{facts.depth}"
                    or info.get("bit_depth") != facts.depth or info.get("chroma") not in (420, 422, 444)
                    or any(info.get(key) for key in UNSUPPORTED_INFO)
                    or tuple((info.get("nclx_profile") or {}).get(k) for k in PROFILE_KEYS) != facts.nclx):
                return None
            if info.get("exif"):
                exif = Image.Exif()
                exif.load(info["exif"])
                if exif.get(274, 1) != 1:
                    return None
            # The libheif output is unshifted little-endian RGB samples in the actual coded precision.
            data = native.data
            width, height = facts.size
            if native.size != facts.size or native.stride < width * 6 or len(data) < height * native.stride:
                return None
            plane = Image.frombuffer("I;16", (3 * width, height), data, "raw", "I;16", native.stride, 1)
            if plane.getextrema()[1] >= 1 << facts.depth:
                return None
            return cls(native, plane, facts)
        except (ImportError, ValueError, OSError, SyntaxError, RuntimeError, EOFError):
            return None

    def encode(self, quality, chroma, preset, threads):
        out = BytesIO()
        self.native.save(out, bit_depth=self.depth, quality=quality, save_all=False, chroma=str(chroma),
                         save_nclx_profile=True, **dict(zip(PROFILE_KEYS, self.facts.nclx)),
                         enc_params={"preset": preset, "x265:pools": str(threads), "x265:frame-threads": "1"})
        return out.getvalue()

    def evaluate(self, candidate, mode, quality=80):
        facts = inspect_heif(candidate)
        if facts != self.facts:
            return None
        decoded = self.open(candidate, facts)
        if decoded is None or any(decoded.native.info.get(k) != self.native.info.get(k) for k in ("exif", "xmp")):
            return None
        rmse, block, peak = _errors(self.plane, decoded.plane)
        if mode in ("custom", "lossy"):
            mode = "high" if quality >= 88 else ("extreme" if quality < 65 else "smart")
        # Additional full-depth guards in normalized SDR code units. The display/edge gate is applied separately.
        limits = {"high": (1.8, 5, 36), "smart": (3.6, 10, 65), "extreme": (6.5, 17, 95)}
        if mode not in limits:
            return None
        step = ((1 << self.depth) - 1) / 255
        if any(value > limit * step for value, limit in zip((rmse, block, peak), limits[mode])):
            return None
        return {"native_depth": self.depth, "native_rmse_codes": round(rmse, 5),
                "native_worst_block_mae_codes": round(block, 5), "native_peak_error_codes": peak}

