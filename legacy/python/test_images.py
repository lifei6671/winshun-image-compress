"""Regression tests use generated images and temporary output, never user images."""
from pathlib import Path
from io import BytesIO
import json
import os
import subprocess
import sys
import tempfile
import threading
import unittest

import image_engine as e
from PIL import Image, ImageDraw


class ImageTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.root = Path(self.temp.name)
        self.image = Image.new("RGBA", (320, 240), "white")
        draw = ImageDraw.Draw(self.image)
        for x in range(320):
            draw.line((x, 0, x, 239), fill=(x % 256, x // 2, 120, 0 if x < 20 else 200))
        draw.text((30, 60), "IMAGE COMPRESS", fill=(20, 20, 20, 255))
        self.source = self.root / "测试图片.png"
        self.image.save(self.source, compress_level=0)

    def tearDown(self):
        self.temp.cleanup()

    def process(self, source=None, mode="lossless", output="auto", quality=80):
        return e.process_file(source or self.source, e.Options(mode, output, quality, str(self.root / "output")))

    def test_png_lossless_preserves_every_pixel_and_original(self):
        raw = self.source.read_bytes()
        result = self.process()
        with Image.open(result.output) as output:
            self.assertEqual(output.convert("RGBA").tobytes(), self.image.tobytes())
        self.assertLess(result.after, result.before)
        self.assertEqual(raw, self.source.read_bytes())

    def test_png_lossy_quantization_shrinks_with_transparency(self):
        result = self.process(mode="lossy")
        with Image.open(result.output) as output:
            self.assertIn(output.mode, ("P", "RGBA"))
            if output.mode == "RGBA":
                self.assertEqual(output.tobytes(), self.image.tobytes())
            self.assertEqual(output.size, self.image.size)
            self.assertEqual(output.convert("RGBA").getpixel((0, 0))[3], 0)
        self.assertLess(result.after, result.before // 4)

    def test_jpeg_real_lossless_and_exif_orientation(self):
        source = self.root / "照片.jpg"
        exif = Image.Exif()
        exif[274] = 6
        self.image.convert("RGB").save(source, quality=93, exif=exif)
        result = self.process(source)
        with Image.open(source) as before, Image.open(result.output) as after:
            self.assertEqual(before.tobytes(), after.tobytes())
            self.assertEqual(after.getexif()[274], 6)
        self.assertLessEqual(result.after, result.before)

    def test_lossless_webp_keeps_invisible_rgb(self):
        result = self.process(output="webp")
        with Image.open(result.output) as output:
            self.assertEqual(output.convert("RGBA").tobytes(), self.image.tobytes())

    def test_transparent_jpeg_has_white_background(self):
        result = self.process(mode="lossy", output="jpg", quality=90)
        with Image.open(result.output) as output:
            pixel = output.getpixel((2, 2))
            self.assertTrue(all(channel > 245 for channel in pixel), pixel)

    def test_jpeg_native_encoding_keeps_original_resolution(self):
        from PIL import JpegImagePlugin
        original = self.source.read_bytes()
        result = self.process(mode="lossy", output="jpg", quality=90)
        with Image.open(result.output) as output:
            output.load()
            self.assertEqual(output.format, "JPEG")
            self.assertEqual(output.size, self.image.size)
            self.assertIn(JpegImagePlugin.get_sampling(output), (0, 1, 2))
            self.assertTrue(output.info.get("progressive"))
        self.assertTrue(result.note.startswith(("Pillow JPEG", "MozJPEG")), result.note)
        self.assertEqual(original, self.source.read_bytes())

    def test_small_jpeg_keeps_original_encoding_when_reencode_is_larger(self):
        import random
        from PIL import JpegImagePlugin
        image = Image.frombytes("RGB", (128, 128), random.Random(3).randbytes(128 * 128 * 3))
        source = self.root / "already-small.jpg"
        image.save(source, quality=30, subsampling=2, optimize=True)
        original = source.read_bytes()
        result = self.process(source, mode="lossy", output="jpg", quality=90)
        self.assertEqual(Path(result.output).read_bytes(), original)
        self.assertEqual(result.after, result.before)
        self.assertIn("保留原始内容", result.note)
        with Image.open(result.output) as output:
            self.assertEqual(JpegImagePlugin.get_sampling(output), 2)

    def test_lossless_jpeg_conversion_is_rejected(self):
        with self.assertRaisesRegex(e.ImageError, "JPG"):
            self.process(output="jpg")
        self.assertFalse((self.root / "output").exists())

    def test_lossless_avif_conversion_is_rejected(self):
        with self.assertRaises(e.ImageError):
            self.process(output="avif")

    def test_common_format_inputs(self):
        for fmt, ext in [("JPEG", "jpg"), ("WEBP", "webp"), ("BMP", "bmp"),
                         ("TIFF", "tiff"), ("GIF", "gif"), ("ICO", "ico"), ("AVIF", "avif"), ("HEIF", "heic")]:
            with self.subTest(fmt=fmt):
                source = self.root / ("input." + ext)
                image = self.image.resize((64, 64)).convert("RGB")
                kwargs = {"sizes": [(64, 64)]} if fmt == "ICO" else {}
                image.save(source, fmt, **kwargs)
                if fmt == "AVIF":
                    with self.assertRaises(e.ImageError):
                        self.process(source, output="png")
                    result = self.process(source, output="png", mode="lossy")
                    self.assertTrue(Path(result.output).is_file())
                    continue
                result = self.process(source, output="png")
                with Image.open(source) as original, Image.open(result.output) as output:
                    self.assertEqual(original.convert("RGBA").tobytes(), output.convert("RGBA").tobytes())

    def test_lossy_outputs(self):
        for fmt in ("png", "jpg", "webp", "avif"):
            with self.subTest(fmt=fmt):
                result = self.process(mode="lossy", output=fmt)
                with Image.open(result.output) as output:
                    self.assertEqual(output.size, self.image.size)

    def test_animation_never_loses_frames(self):
        source = self.root / "animated.gif"
        self.image.convert("RGB").save(source, save_all=True,
            append_images=[Image.new("RGB", self.image.size, "red")], duration=[100, 200], loop=0)
        result = self.process(source)
        with Image.open(source) as before, Image.open(result.output) as after:
            self.assertEqual(before.n_frames, after.n_frames)
            for index in range(before.n_frames):
                before.seek(index)
                after.seek(index)
                self.assertEqual(before.convert("RGBA").tobytes(), after.convert("RGBA").tobytes())
                self.assertEqual(before.info["duration"], after.info["duration"])
        with self.assertRaisesRegex(e.ImageError, "动画"):
            self.process(source, mode="lossy", output="jpg")

    def test_16bit_png_lossless(self):
        source = self.root / "16bit.png"
        image = Image.new("I;16", (32, 32))
        image.putdata([i * 63 for i in range(1024)])
        image.save(source)
        result = self.process(source)
        with Image.open(source) as before, Image.open(result.output) as after:
            self.assertEqual(before.tobytes(), after.tobytes())

    def test_duplicates_never_overwrite(self):
        first, second = self.process(), self.process()
        self.assertNotEqual(first.output, second.output)
        self.assertTrue(Path(first.output).is_file())

    def test_default_output_is_next_to_source_with_suffix_and_no_overwrite(self):
        original = self.source.read_bytes()
        first = e.process_file(self.source, e.Options(mode="lossless"))
        second = e.process_file(self.source, e.Options(mode="lossless"))
        converted = e.process_file(self.source, e.Options(mode="lossy", output_format="webp"))
        self.assertEqual(Path(first.output), self.root / "测试图片-compressed.png")
        self.assertEqual(Path(second.output), self.root / "测试图片-compressed-1.png")
        self.assertEqual(Path(converted.output), self.root / "测试图片-converted.webp")
        self.assertEqual(self.source.read_bytes(), original)
        self.assertFalse((self.root / "compressed").exists())

    def test_multipage_tiff_preserves_later_page_high_bit_depth(self):
        import struct
        ifd_size = 2 + 10 * 12 + 4
        first_ifd = 8
        second_ifd = first_ifd + ifd_size
        first_bits = second_ifd + ifd_size
        second_bits = first_bits + 6
        first_pixel = second_bits + 6
        second_pixel = first_pixel + 3

        def ifd(bits, pixel, byte_count, next_pointer):
            tags = [(256, 4, 1, 1), (257, 4, 1, 1), (258, 3, 3, bits),
                    (259, 3, 1, 1), (262, 3, 1, 2), (273, 4, 1, pixel),
                    (277, 3, 1, 3), (278, 4, 1, 1), (279, 4, 1, byte_count), (284, 3, 1, 1)]
            return struct.pack("<H", len(tags)) + b"".join(struct.pack("<HHII", *tag) for tag in tags) + struct.pack("<I", next_pointer)

        raw = struct.pack("<2sHI", b"II", 42, first_ifd)
        raw += ifd(first_bits, first_pixel, 3, second_ifd) + ifd(second_bits, second_pixel, 6, 0)
        raw += struct.pack("<HHH", 8, 8, 8) + struct.pack("<HHH", 16, 16, 16)
        raw += bytes([20, 30, 40]) + struct.pack("<HHH", 10001, 20002, 30003)
        source = self.root / "mixed-depth.tiff"
        source.write_bytes(raw)
        result = self.process(source)
        self.assertEqual(Path(result.output).read_bytes(), raw)
        with Image.open(result.output) as output:
            output.seek(1)
            self.assertEqual(output.tag_v2[258], (16, 16, 16))
        with self.assertRaises(e.ImageError):
            self.process(source, output="png")

    def test_cancel_does_not_write(self):
        cancel = threading.Event()
        cancel.set()
        with self.assertRaises(e.Cancelled):
            e.process_file(self.source, e.Options(), cancel)
        self.assertEqual(list(self.root.iterdir()), [self.source])

    def test_invalid_image_and_directory(self):
        source = self.root / "broken.png"
        source.write_bytes(b"not an image")
        with self.assertRaises(e.ImageError):
            self.process(source)
        with self.assertRaises(e.ImageError):
            e.collect_files([self.root / "missing.png"])
        with self.assertRaises(e.ImageError):
            e.collect_files([])
        with self.assertRaises((FileExistsError, NotADirectoryError)):
            e.process_file(self.source, e.Options(output_dir=str(self.source)))

    def test_folder_batch_and_quoted_paths(self):
        parsed = e.parse_paths(f'"{self.source}" "{self.source}"')
        self.assertEqual(len(e.collect_files(parsed)), 1)
        self.assertEqual(e.collect_files([self.root]), [self.source])


class ProtocolTests(unittest.TestCase):
    def test_missing_dependencies_are_reported_in_query(self):
        with tempfile.TemporaryDirectory() as directory:
            import shutil
            target = Path(directory)
            for name in ("main.py", "image_engine.py", "winshun.py", "launcher.py"):
                shutil.copyfile(e.ROOT / name, target / name)
            request = {"jsonrpc": "2.0", "id": 1, "method": "query", "params": {"text": ""}}
            result = subprocess.run([sys.executable, "-S", "-B", str(target / "main.py")],
                input=json.dumps(request).encode(), capture_output=True, timeout=10)
            row = json.loads(result.stdout)["result"]["items"][0]
            self.assertFalse(row["valid"])
            self.assertEqual(row["id"], "dependency-error")

    def test_sdk_round_trip_and_queries_have_no_side_effects(self):
        requests = [
            {"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {"capabilities": {"hostUi": True}}},
            {"jsonrpc": "2.0", "id": 2, "method": "query", "params": {"text": ""}},
            {"jsonrpc": "2.0", "id": 3, "method": "query", "params": {"text": "C:\\missing.png"}},
            {"jsonrpc": "2.0", "id": 4, "method": "shutdown", "params": {}}]
        result = subprocess.run([sys.executable, "-B", str(e.ROOT / "main.py")],
            input="\n".join(json.dumps(item) for item in requests).encode(), capture_output=True, timeout=20)
        self.assertEqual(result.returncode, 0, result.stderr.decode())
        messages = [json.loads(line) for line in result.stdout.splitlines()]
        self.assertEqual([message["id"] for message in messages], [1, 2, 3, 4])
        self.assertEqual(messages[1]["result"]["items"][0]["id"], "open")
        self.assertEqual(messages[2]["result"]["items"][0]["data"]["paths"], ["C:\\missing.png"])


if __name__ == "__main__":
    unittest.main(verbosity=2)

