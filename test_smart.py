"""Regression tests for the decoded-quality gate, safety boundary and worker lifecycle."""
from concurrent.futures import ThreadPoolExecutor
from io import BytesIO
from pathlib import Path
import struct
import tempfile
import threading
import time
import unittest
from unittest.mock import patch

import image_engine as engine
import image_codecs as codecs
from image_inputs import avif_sdr, png_chunks
from image_quality import analyze, Evaluator, qr_payloads
from image_safety import ImageError, Cancelled, publish, validate_frames
from image_strategy import policy
from image_tasks import run_job
from PIL import Image, ImageCms, ImageDraw, PngImagePlugin


class SmartTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.src = self.root/"test.png"
        self.image = Image.new("RGB", (320,240),"white")
        ImageDraw.Draw(self.image).text((50,65),"Example 12345",fill="blue")
        self.image.save(self.src,compress_level=0)

    def core(self, options):
        outputs = []
        engine.compress(self.src, options, threading.Event(),
            lambda data,info: outputs.append((data,info)), time.monotonic()+12)
        return outputs

    def test_no_tools_same_format_and_cross_format_fallback(self):
        missing = {key:False for key in codecs.PROGRAMS}
        with patch.object(codecs,"capabilities",return_value=missing):
            data, info = self.core(engine.Options("smart","jpg"))[-1]
            self.assertIn("Pillow JPEG", info["note"])
            self.assertEqual(Image.open(BytesIO(data)).size,self.image.size)
            self.assertLess(len(self.core(engine.Options())[-1][0]), self.src.stat().st_size)

    def test_failed_quality_keeps_verified_input_or_lossless(self):
        with patch("image_quality.Score.meets",return_value=False):
            data, _ = self.core(engine.Options())[-1]
            with Image.open(BytesIO(data)) as output:
                self.assertEqual(output.convert("RGB").tobytes(),self.image.tobytes())
            with self.assertRaisesRegex(ImageError,"画质"):
                self.core(engine.Options("smart","jpg"))

    def test_quality_detects_one_small_colored_glyph_and_alpha(self):
        im = Image.new("RGBA",(1000,600),"white")
        changed = im.copy()
        ImageDraw.Draw(changed).rectangle((72,110,87,125),fill="red")
        quality = Evaluator(im,None,analyze(im))
        score = quality.evaluate(changed)
        self.assertGreater(score.structure,.98)
        self.assertFalse(score.meets(policy(engine.Options()).limits))
        changed = im.copy()
        changed.putpixel((80,120),(255,255,255,0))
        self.assertEqual(quality.evaluate(changed).alpha_error,255)

    def test_qr_payload_after_compression_and_guard(self):
        import zxingcpp
        barcode = zxingcpp.create_barcode("offline:image-compress", zxingcpp.BarcodeFormat.QRCode)
        qr = zxingcpp.write_barcode_to_image(barcode,scale=6)
        original = Image.frombytes("L",(qr.shape[1],qr.shape[0]),bytes(qr)).convert("RGB")
        original.save(self.src,compress_level=0)
        expected = qr_payloads(original)
        self.assertTrue(expected)
        result = engine.process_file(self.src,engine.Options("smart","jpg"))
        with Image.open(result.output) as out:
            self.assertEqual(qr_payloads(out),expected)
        blank = Image.new("RGB",original.size,"white")
        self.assertFalse(Evaluator(original,None,analyze(original)).evaluate(blank).qr_equal)

    def test_white_qr_on_transparent_background(self):
        import zxingcpp
        code = zxingcpp.write_barcode_to_image(zxingcpp.create_barcode("alpha QR",zxingcpp.BarcodeFormat.QRCode),scale=5)
        alpha = Image.frombytes("L",(code.shape[1],code.shape[0]),bytes(code))
        original = Image.new("RGBA",alpha.size,"white")
        original.putalpha(alpha)
        ev = Evaluator(original,None,analyze(original))
        self.assertFalse(ev.codes[0])
        self.assertTrue(ev.codes[1])
        self.assertFalse(ev.evaluate(Image.new("RGBA",alpha.size,"white")).qr_equal)

    def test_heif_wide_gamut_and_non_square_aspect(self):
        self.src = self.root/"p3.heic"
        self.image.save(self.src,format="HEIF", color_primaries=12, transfer_characteristic=13,
                        pixel_aspect_ratio=(2,1))
        with Image.open(self.src) as im:
            self.assertEqual(im.info["nclx_profile"]["color_primaries"],12)
        for mode in ("lossless","smart"):
            self.assertEqual(self.core(engine.Options(mode))[-1][0],self.src.read_bytes())
            with self.assertRaises(ImageError):
                self.core(engine.Options(mode,"png"))

    def test_time_and_attempt_budgets_modes(self):
        for mode in ("smart","high","extreme","lossy"):
            with self.subTest(mode=mode):
                r = engine.process_file(self.src,engine.Options(mode))
                self.assertGreater(r.metrics["attempts"],0)
                self.assertLessEqual(r.metrics["attempts"],policy(engine.Options(mode)).attempts)
                self.assertLessEqual(r.after,r.before)

    def test_timeout_uses_valid_checkpoint_and_cancel_cleans(self):
        image = Image.effect_noise((2000,1600),37).convert("RGB")
        image.save(self.src,compress_level=0)
        with self.assertRaisesRegex(ImageError,"时限"):
            run_job(self.src,engine.Options(),threading.Event(),0)
        r = run_job(self.src,engine.Options(),threading.Event(),1.1)
        self.assertIn("时限",r.note)
        with Image.open(r.output) as check:
            self.assertEqual(check.size,image.size)
            check.load()
        event = threading.Event()
        timer = threading.Timer(.4,event.set)
        timer.start()
        try:
            with self.assertRaises(Cancelled):
                run_job(self.src,engine.Options(),event,12)
        finally:
            timer.join()
        self.assertEqual(set(self.root.iterdir()),{self.src,Path(r.output)})

    def test_concurrent_writers_and_occupied_destination(self):
        original = self.src.read_bytes()
        occupied = self.root/"test-compressed.png"
        occupied.write_bytes(b"keep")
        def write(i):
            return publish(self.src,self.root,".png",True,bytes([i]),threading.Event())
        with ThreadPoolExecutor(max_workers=8) as pool:
            results=list(pool.map(write,range(20)))
        self.assertEqual(len(set(results)),20)
        self.assertEqual([p.read_bytes() for p in results],[bytes([i]) for i in range(20)])
        self.assertEqual(occupied.read_bytes(),b"keep")
        self.assertEqual(self.src.read_bytes(),original)

    def test_high_entropy_jpeg_conversion_with_and_without_mozjpeg(self):
        import random
        im = Image.frombytes("RGB",(256,256),random.Random(127).randbytes(256*256*3))
        im.save(self.src)
        tools = codecs.capabilities()
        for moz in (True,False):
            with self.subTest(moz=moz), patch.object(codecs,"capabilities",return_value=dict(tools,mozjpeg=moz)):
                data,info = self.core(engine.Options("smart","jpg"))[-1]
                with Image.open(BytesIO(data)) as out:
                    out.load()
                    self.assertEqual(out.size,im.size)
                self.assertIsNotNone(info["metrics"]["score"])

    def test_multi_picture_jpeg_preserves_every_image(self):
        self.src = self.root/"phone.jpg"
        self.image.save(self.src,"MPO",save_all=True,append_images=[self.image.convert("L")])
        with Image.open(self.src) as im:
            self.assertEqual(im.format,"MPO")
            self.assertEqual(im.n_frames,2)
        for mode in ("smart","lossless"):
            self.assertEqual(self.core(engine.Options(mode))[-1][0],self.src.read_bytes())
            with self.assertRaisesRegex(ImageError,"多图"):
                self.core(engine.Options(mode,"png"))

    def test_complex_formats_retain_all_layers_and_pages(self):
        ico = self.root/"layers.ico"
        self.image.save(ico,sizes=[(16,16),(32,32),(64,64)])
        tiff = self.root/"pages.tif"
        self.image.save(tiff,save_all=True,append_images=[self.image.convert("L")])
        for src in (ico,tiff):
            r = engine.process_file(src,engine.Options())
            if src == ico:
                self.assertEqual(Path(r.output).read_bytes(),src.read_bytes())
            else:
                self.assertLess(r.after,r.before)
                with Image.open(src) as orig, Image.open(r.output) as out:
                    self.assertEqual(orig.n_frames,out.n_frames)
                    for frame in range(orig.n_frames):
                        orig.seek(frame)
                        out.seek(frame)
                        self.assertEqual(orig.mode,out.mode)
                        self.assertEqual(orig.tobytes(),out.tobytes())
            with self.assertRaisesRegex(ImageError,"多"):
                engine.process_file(src,engine.Options("smart","jpg"))

    def test_png_hdr_and_aspect_survive_missing_optimizer(self):
        extra = PngImagePlugin.PngInfo()
        extra.add(b"cICP",bytes([9,16,0,1]))
        extra.add(b"pHYs",struct.pack(">IIB",2,1,0))
        self.image.save(self.src,pnginfo=extra)
        with patch.object(codecs,"capabilities",return_value={k:False for k in codecs.PROGRAMS}):
            source=self.src.read_bytes()
            data, _ = self.core(engine.Options("lossless"))[-1]
            self.assertEqual(png_chunks(data),png_chunks(source))
            with self.assertRaises(ImageError):
                self.core(engine.Options("smart","jpg"))

    def test_loop_with_transparent_first_frame_keeps_original(self):
        self.src = self.root/"loop.gif"
        first = Image.new("RGBA",(40,40),(0,0,0,0))
        ImageDraw.Draw(first).rectangle((2,2,10,10), fill="red")
        second = first.copy()
        ImageDraw.Draw(second).rectangle((16,16,28,28), fill="blue")
        first.save(self.src,save_all=True,append_images=[second],duration=[70,130],loop=0,disposal=1)
        data, _ = self.core(engine.Options("lossless"))[-1]
        self.assertEqual(data,self.src.read_bytes())

    def test_hdr_container_depth(self):
        def box(tag,data):
            return struct.pack(">I4s",len(data)+8,tag)+data
        def make(bits,transfer):
            props=box(b"pixi",bytes([0,0,0,0,3,bits,bits,bits]))
            props+=box(b"colr",b"nclx"+struct.pack(">HHHB",1,transfer,1,128))
            return box(b"meta",bytes(4)+box(b"iprp",box(b"ipco",props)))
        self.assertTrue(avif_sdr(make(8,13)))
        self.assertFalse(avif_sdr(make(10,13)))
        self.assertFalse(avif_sdr(make(8,16)))

    def test_strict_conversion_cannot_drop_physical_resolution(self):
        self.image.save(self.src,dpi=(200,200))
        with self.assertRaises(ImageError):
            self.core(engine.Options("lossless","webp"))

    def test_invalid_cmyk_icc_never_tagged_as_rgb(self):
        self.src=self.root/"cmyk.jpg"
        srgb=ImageCms.ImageCmsProfile(ImageCms.createProfile("sRGB")).tobytes()
        self.image.convert("CMYK").save(self.src,icc_profile=srgb)
        self.assertEqual(self.core(engine.Options())[-1][0],self.src.read_bytes())
        with self.assertRaisesRegex(ImageError,"ICC"):
            self.core(engine.Options("smart","png"))

    def test_valid_icc_exif_orientation_input_to_jpeg(self):
        srgb=ImageCms.ImageCmsProfile(ImageCms.createProfile("sRGB")).tobytes()
        exif=Image.Exif()
        exif[274]=6
        self.image.save(self.src,exif=exif,icc_profile=srgb)
        data,info=self.core(engine.Options("smart","jpg"))[-1]
        with Image.open(BytesIO(data)) as out:
            self.assertEqual(out.size,self.image.size[::-1])
            self.assertEqual(out.getexif().get(274,1),1)
            self.assertEqual(out.info["icc_profile"],srgb)
        self.assertIn("ssimulacra2",info["metrics"]["score"])

    def test_memory_rejection_precedes_decode(self):
        with Image.open(self.src) as image, patch("image_safety.available_memory",return_value=1024):
            with self.assertRaisesRegex(ImageError,"内存"):
                validate_frames(image,self.src.read_bytes(),threading.Event())


if __name__ == "__main__":
    unittest.main()
