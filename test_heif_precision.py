"""Native HEIC regression tests. Run --calibrate PUBLIC_PHOTO_DIR for the decoded quality table."""
from array import array
from dataclasses import replace
from io import BytesIO
from math import cos, sin
from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent / "vendor"))
from PIL import Image

try:
    import pillow_heif
except ImportError:
    pillow_heif = None

from image_heif import inspect_heif
from image_heif_precision import PrecisionHEIC, _errors


def encode_surface(depth, size, codes, transfer=13, exif=None):
    native = pillow_heif.from_bytes(f"RGB;{depth}", size, array("H", codes).tobytes())
    data = BytesIO()
    native.save(data, bit_depth=depth, quality=95, chroma="444", color_primaries=1,
                transfer_characteristics=transfer, matrix_coefficients=6, full_range_flag=1,
                exif=exif, enc_params={"preset": "ultrafast", "x265:pools": "1", "x265:frame-threads": "1"})
    return data.getvalue()


def fixture(depth, pattern="landscape", **options):
    width, height = 260, 148
    limit = (1 << depth) - 1
    codes = array("H")
    for y in range(height):
        for x in range(width):
            u, v = x / width, y / height
            if pattern == "gradient":
                color = (u, (u + v) / 2, v)
            elif pattern == "edges":
                color = (.84, .24, .15) if (x // 6 + y // 9) % 2 else (.14, .8, .6)
            elif v < .45 + .16 * sin(u * 10) + .04 * cos(u * 18):
                color = (.2 + .4 * v, .36 + .48 * v, .86 - .28 * v)
            else:
                m = (sin(x * .14 + y * .11) + cos(x * .04 - y * .03)) * .035
                color = (.25 + u * .25 + m, .46 + v * .17 + m, .1 + u * .09 + m)
            codes.extend(int(c * limit) for c in color)
    return encode_surface(depth, (width, height), codes, **options)


@unittest.skipIf(pillow_heif is None, "pillow-heif unavailable")
class NativeHeicTests(unittest.TestCase):
    def test_10_and_12_bit_compress_decode_and_measure_real_code_values(self):
        for depth in (10, 12):
            with self.subTest(depth=depth):
                raw = fixture(depth, "gradient")
                source = PrecisionHEIC.open(raw)
                self.assertIsNotNone(source)
                candidate = source.encode(70, 420, "ultrafast", 1)
                self.assertLess(len(candidate), len(raw))
                decoded = PrecisionHEIC.open(candidate)
                self.assertEqual((decoded.depth, decoded.native.mode, decoded.chroma), (depth, f"RGB;{depth}", 420))
                codes = memoryview(decoded.native.data).cast("H")
                self.assertGreater(len(set(codes)), 256)
                report = source.evaluate(candidate, "high")
                self.assertEqual(report["native_depth"], depth)
                self.assertGreater(report["native_rmse_codes"], 0)
                self.assertEqual(source.evaluate(raw, "high")["native_peak_error_codes"], 0)

    def test_reject_depth_change_in_both_directions_and_8_bit_candidate(self):
        originals = {depth: fixture(depth) for depth in (10, 12)}
        eight = BytesIO()
        pillow_heif.from_bytes("RGB", (260, 148), bytes(260 * 148 * 3)).save(eight, quality=80)
        self.assertIsNone(PrecisionHEIC.open(eight.getvalue()))
        for depth, alternative in ((10, 12), (12, 10)):
            s = PrecisionHEIC.open(originals[depth])
            self.assertIsNone(s.evaluate(originals[alternative], "smart"))
            self.assertIsNone(s.evaluate(eight.getvalue(), "extreme"))

    def test_edges_require_local_and_global_gates(self):
        for depth in (10, 12):
            s = PrecisionHEIC.open(fixture(depth, "edges"))
            self.assertIsNone(s.evaluate(s.encode(70, 420, "ultrafast", 1), "extreme"))
            self.assertIsNotNone(s.evaluate(s.encode(85, 444, "ultrafast", 1), "high"))

    def test_native_measurement_detects_low_bits_and_last_partial_block(self):
        size = (3 * 19, 137)
        source = Image.new("I;16", size, 512)
        candidate = source.copy()
        candidate.putpixel((size[0] - 1, size[1] - 1), 513)
        rmse, block, peak = _errors(source, candidate)
        self.assertAlmostEqual(rmse, (size[0] * size[1]) ** -.5, places=7)
        self.assertAlmostEqual(block, 1 / 9, places=6)
        self.assertEqual(peak, 1)

    def test_known_sdr_and_resource_limits(self):
        source = fixture(10)
        facts = inspect_heif(source)
        for changes in ({"has_alpha": True}, {"icc_sha256": "unknown"}, {"size": (5000, 4000)},
                        {"nclx": (1, 13, 9, True)}, {"safe_to_encode": False}):
            self.assertIsNone(PrecisionHEIC.open(source, replace(facts, **changes)))
        self.assertIsNone(PrecisionHEIC.open(fixture(10, transfer=16)))
        self.assertIsNone(PrecisionHEIC.open(b"invalid"))

    def test_same_pixels_with_changed_exif_are_rejected(self):
        exif = Image.Exif()
        exif[315] = "test author"
        tagged = fixture(10, exif=exif.tobytes())
        s = PrecisionHEIC.open(tagged)
        self.assertIsNotNone(s.evaluate(s.encode(85, 444, "ultrafast", 1), "high"))
        self.assertIsNone(s.evaluate(fixture(10), "extreme"))


def calibration(folder):
    """Generate 10/12-bit SDR fixtures with sub-8-bit interpolation from local licensed benchmark photos."""
    print("source,depth,original_bytes,quality,chroma,encoded_bytes,rmse_255,block_255,peak_255,passed")
    for path in sorted(folder.iterdir()):
        if path.suffix.lower() not in (".png", ".jpg", ".jpeg"):
            continue
        with Image.open(path) as photo:
            rgb = photo.convert("RGB")
            rgb.thumbnail((520, 440))
            size = (389, 271)
            channels = [band.convert("F").resize(size, Image.Resampling.BICUBIC).get_flattened_data() for band in rgb.split()]
        for depth in (10, 12):
            scale = ((1 << depth) - 1) / 255
            codes = (round(min(255, max(0, channel)) * scale) for pixel in zip(*channels) for channel in pixel)
            raw = encode_surface(depth, size, codes)
            original = PrecisionHEIC.open(raw)
            for quality, chroma in ((58, 420), (71, 444), (76, 444), (89, 444), (42, 420), (55, 444)):
                candidate = original.encode(quality, chroma, "veryfast", 1)
                decoded = PrecisionHEIC.open(candidate)
                errors = tuple(round(x / scale, 3) for x in _errors(original.plane, decoded.plane))
                passed = "+".join(m for m in ("high", "smart", "extreme") if original.evaluate(candidate, m))
                print(path.name, depth, len(raw), quality, chroma, len(candidate), *errors, passed, sep=",")


if __name__ == "__main__":
    if len(sys.argv) == 3 and sys.argv[1] == "--calibrate":
        calibration(Path(sys.argv[2]))
    else:
        unittest.main()

