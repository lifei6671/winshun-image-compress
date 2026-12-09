"""End-to-end HEIC conversions through the same bounded worker and safe publisher as the UI."""
from io import BytesIO
from pathlib import Path
import tempfile
import threading
import time
import unittest
from unittest.mock import patch

import image_engine as engine
from image_safety import ImageError
from PIL import Image, ImageChops, ImageCms, ImageDraw, ImageOps, PngImagePlugin


class HeicTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.image = Image.new("RGB", (240, 158), (225, 237, 244))
        draw = ImageDraw.Draw(self.image)
        draw.rectangle((7, 9, 101, 86), fill=(25, 45, 102))
        draw.text((20, 101), "LOCAL HEIC 0123456789", fill="black")

    def run_file(self, path, fmt="heic", mode="smart"):
        return engine.process_file(path, engine.Options(mode, fmt, 80, str(self.root)))

    def test_still_inputs_and_exif_icc_xmp(self):
        icc = ImageCms.ImageCmsProfile(ImageCms.createProfile("sRGB")).tobytes()
        xmp = b"<x:xmpmeta>local test</x:xmpmeta>"
        exif = Image.Exif()
        exif[271] = "Local camera"
        for fmt, ext in (("JPEG","jpg"), ("PNG","png"), ("WEBP","webp"), ("AVIF","avif")):
            with self.subTest(fmt=fmt):
                path = self.root / ("input." + ext)
                options = {"icc_profile":icc, "exif":exif.tobytes(), "xmp":xmp}
                if fmt == "PNG":
                    text = PngImagePlugin.PngInfo()
                    text.add_itxt("XML:com.adobe.xmp",xmp.decode())
                    options["pnginfo"] = text
                self.image.save(path,fmt,**options)
                result = self.run_file(path)
                self.assertLessEqual(result.metrics["attempts"], 6)
                self.assertIn("ssimulacra2",result.metrics["score"])
                with Image.open(result.output) as decoded:
                    self.assertEqual((decoded.format, decoded.size), ("HEIF", self.image.size))
                    self.assertEqual(decoded.getexif()[271], "Local camera")
                    self.assertEqual(decoded.info["icc_profile"], icc)
                    self.assertEqual(decoded.info["xmp"], xmp)

    def test_exif_orientation_applied_once(self):
        exif = Image.Exif()
        exif[274], exif[272] = 6, "test camera"
        path = self.root/"rotated.jpg"
        self.image.save(path, exif=exif,quality=95)
        result = self.run_file(path)
        with Image.open(path) as source, Image.open(result.output) as target:
            reference = ImageOps.exif_transpose(source)
            self.assertEqual(target.size,reference.size)
            self.assertEqual(target.getexif().get(274,1),1)
            self.assertEqual(target.getexif()[272],"test camera")
            for xy in ((110,24),(10,5),(140,230)):
                self.assertLess(max(abs(a-b) for a,b in zip(target.getpixel(xy),reference.getpixel(xy))),10)

    def test_same_format_shrinks_and_reads_in_other_formats(self):
        source = self.root / "source.HEIF"
        self.image.save(source, "HEIF", quality=98, chroma=444)
        original = source.read_bytes()
        result = self.run_file(source, "auto")
        self.assertTrue(result.output.endswith(".HEIF"))
        self.assertLess(result.after,len(original))
        self.assertEqual(source.read_bytes(),original)
        self.assertIn("x265",result.note)
        copy = self.run_file(source,"auto","lossless")
        self.assertEqual(Path(copy.output).read_bytes(),original)
        as_png = self.run_file(source,"png")
        with Image.open(as_png.output) as decoded:
            self.assertEqual((decoded.format,decoded.size),("PNG",self.image.size))

    def test_strict_identity_matrix_and_alpha(self):
        source = self.root/"rgba.png"
        pic = self.image.convert("RGBA")
        pic.putalpha(Image.linear_gradient("L").resize(pic.size))
        pic.save(source)
        result = self.run_file(source,"heif","lossless")
        self.assertTrue(result.output.endswith(".heif"))
        with Image.open(result.output) as target:
            self.assertEqual(target.mode,"RGBA")
            self.assertEqual(target.info["bit_depth"],8)
            self.assertIsNone(ImageChops.difference(pic,target).getbbox(alpha_only=False))

    def test_heic_to_png_embeds_equivalent_srgb_and_keeps_xmp(self):
        source = self.root/"camera.heic"
        xmp = b"<x:xmpmeta>retain</x:xmpmeta>"
        self.image.save(source, quality=80, xmp=xmp)
        output = self.run_file(source,"png","lossless")
        with Image.open(output.output) as result, Image.open(source) as reference:
            self.assertIn("sRGB", ImageCms.getProfileDescription(ImageCms.ImageCmsProfile(
                BytesIO(result.info["icc_profile"]))))
            self.assertEqual(result.info["XML:com.adobe.xmp"].encode(),xmp)
            self.assertEqual(result.convert("RGB").tobytes(),reference.tobytes())
        with self.assertRaises(ImageError):
            self.run_file(source,"bmp","lossless")

    def test_deep_heic_uses_both_quality_gates(self):
        from test_heif_precision import fixture
        from image_heif import inspect_heif
        for depth in (10,12):
            path = self.root/f"deep-{depth}.heic"
            path.write_bytes(fixture(depth))
            result = self.run_file(path,"auto")
            self.assertLess(result.after,result.before)
            self.assertEqual(inspect_heif(Path(result.output).read_bytes()).depth,depth)
            score = result.metrics["score"]
            self.assertEqual(score["native_precision"]["native_depth"],depth)
            self.assertGreaterEqual(score["ssimulacra2"],65)

    def test_preserves_density_and_tiff_labels(self):
        from image_inputs import physical_dpi
        path = self.root/"print.tiff"
        self.image.save(path,dpi=(300,300),tiffinfo={272:"Local camera",315:"Local author"})
        for mode in ("smart","lossless"):
            result = self.run_file(path,"heic",mode)
            with Image.open(result.output) as target:
                self.assertEqual(physical_dpi(target),(300.,300.))
                self.assertEqual(target.getexif()[272],"Local camera")
                self.assertEqual(target.getexif()[315],"Local author")

    def test_icc_does_not_replace_png_background(self):
        info = PngImagePlugin.PngInfo()
        info.add(b"bKGD", b"\x00\xff"*3)
        path = self.root/"background.png"
        icc = ImageCms.ImageCmsProfile(ImageCms.createProfile("sRGB")).tobytes()
        self.image.convert("RGBA").save(path,pnginfo=info,icc_profile=icc)
        with self.assertRaisesRegex(ImageError, "背景"):
            self.run_file(path)

    def test_large_candidate_and_encoder_missing(self):
        src = self.root/"tiny.heic"
        Image.new("RGB", (72,66)).save(src,quality=1)
        original = src.read_bytes()
        final = self.run_file(src,"auto")
        self.assertLessEqual(final.after,len(original))
        path = self.root/"test.png"
        self.image.save(path)
        opts = engine.Options("smart","heic")
        with patch("image_codecs.capabilities",return_value={"heic":False}):
            def core(f):
                return engine.compress(f,opts,threading.Event(),lambda *_:None,time.monotonic()+5)
            self.assertIn("x265",core(src)[0])
            with self.assertRaisesRegex(ImageError,"x265"):
                core(path)

    def test_protected_grid_and_hdr_cross_conversion_write_nothing(self):
        source = self.root/"grid.heic"
        self.image.save(source,"HEIF",tile_size=64)
        original = source.read_bytes()
        keep = self.run_file(source,"auto")
        self.assertEqual(Path(keep.output).read_bytes(),original)
        with self.assertRaises(ImageError):
            self.run_file(source,"png")
        self.assertEqual(list(self.root.glob("*.png")),[])
        high = self.root/"depth.png"
        Image.new("I;16",(128,80),9231).save(high)
        for mode in ("smart","lossless"):
            with self.assertRaises(ImageError):
                self.run_file(high, "heic", mode)
