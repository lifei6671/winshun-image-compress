"""Actual libheif containers exercise display, graph and precision admission."""
from hashlib import sha256
from io import BytesIO
import struct
import unittest

from image_engine import ROOT  # load the deployed decode stack
from image_heif import avif_to_heic_issue, icc_sdr_issue, inspect_heif, heif_source_issue, verify_heif_candidate
from PIL import Image, ImageCms
import pillow_heif


def encoded(image=None, **options):
    if image is None:
        image = Image.new("RGB", (96, 80), (140, 40, 10))
    stream = BytesIO()
    image.save(stream, "HEIF", quality=options.pop("quality", 85), **options)
    return stream.getvalue()


class HeifContainerTests(unittest.TestCase):
    def test_odd_size_alpha_exif_xmp_and_icc(self):
        icc = ImageCms.ImageCmsProfile(ImageCms.createProfile("sRGB")).tobytes()
        tags = Image.Exif()
        tags[315] = "Camera"
        color = Image.new("RGBA", (37, 71), (15, 30, 40, 90))
        raw = encoded(color, exif=tags.tobytes(), xmp=b"<x:xmpmeta/>", icc_profile=icc)
        facts = inspect_heif(raw)
        self.assertTrue(facts.safe_to_encode, facts.reason)
        self.assertTrue(facts.has_alpha)
        self.assertEqual((facts.depth, facts.size, facts.icc_sha256), (8, color.size, sha256(icc).hexdigest()))
        self.assertEqual(facts.metadata, {b"Exif", b"mime"})
        with Image.open(BytesIO(raw)) as source:
            self.assertEqual(heif_source_issue(source, facts), "")
            self.assertTrue(verify_heif_candidate(source, raw, facts))
            different = encoded(color, exif=tags.tobytes(), xmp=b"<x:other/>", icc_profile=icc)
            self.assertFalse(verify_heif_candidate(source, different, facts))

    def test_standard_identity_matrix_444(self):
        raw = encoded(chroma=444, quality=-1, color_primaries=1, transfer_characteristics=13,
                      matrix_coefficients=0, full_range_flag=1, save_nclx_profile=True)
        facts = inspect_heif(raw)
        self.assertTrue(facts.safe_to_encode, facts.reason)
        self.assertEqual(facts.nclx, (1, 13, 0, True))
        with Image.open(BytesIO(raw)) as decoded:
            self.assertEqual(heif_source_issue(decoded, facts), "")

    def test_actual_high_depth_and_8bit_substitution(self):
        eight = encoded()
        for bits in (10, 12):
            with self.subTest(bits=bits):
                pixels = struct.pack("<HHH", 62000, 32000, 16000) * (96*80)
                image = pillow_heif.from_bytes("RGB;16", (96,80), pixels)
                image.info["bit_depth"] = bits
                stream = BytesIO()
                image.save(stream, quality=90)
                data = stream.getvalue()
                facts = inspect_heif(data)
                self.assertTrue(facts.safe_to_encode, facts.reason)
                self.assertEqual(facts.depth, bits)
                with Image.open(BytesIO(data)) as source:
                    self.assertEqual(heif_source_issue(source, facts), "")
                    self.assertFalse(verify_heif_candidate(source, eight, facts))

    def test_hvcc_without_pixi(self):
        # Remove pixi and its association from a real single-image container.
        # Keep mdat in place by moving the freed bytes to a top-level free box.
        data = bytearray(encoded())
        pixi = data.index(b"pixi") - 4
        ipma = data.index(b"ipma") - 4
        size = struct.unpack_from(">I", data, pixi)[0]
        end = ipma + struct.unpack_from(">I",data,ipma)[0]
        for label, shrink in ((b"meta", size+1),(b"iprp",size+1),(b"ipco",size),(b"ipma",1)):
            offset = data.index(label)-4
            struct.pack_into(">I", data, offset, struct.unpack_from(">I",data,offset)[0]-shrink)
        data[ipma+18] -= 1
        self.assertEqual(data[end-1], 4)
        data[end-1:end] = struct.pack(">I4s",size+1,b"free")+bytes(size-7)
        del data[pixi:pixi+size]
        facts = inspect_heif(data)
        self.assertEqual((facts.safe_to_encode,facts.depth), (True,8), facts.reason)
        with Image.open(BytesIO(data)) as decoded:
            decoded.load()
            self.assertEqual(heif_source_issue(decoded, facts), "")

    def test_grid_multiple_frames_hdr_aux_and_orientation_are_protected(self):
        im = Image.new("RGB", (192,128))
        tags = Image.Exif()
        tags[274] = 6
        variants = [
            dict(tile_size=64),
            dict(save_all=True, append_images=[im.copy()]),
            dict(thumbnails=[32]),
            dict(exif=tags.tobytes()),
            dict(color_primaries=9, transfer_characteristics=16, matrix_coefficients=9),
            dict(content_light_level={"max_content_light_level":800, "max_pic_average_light_level":300}),
            dict(pixel_aspect_ratio=(2,1)),
        ]
        for settings in variants:
            with self.subTest(keys=list(settings)):
                facts = inspect_heif(encoded(im, **settings))
                self.assertFalse(facts.safe_to_encode)
                self.assertTrue(facts.reason)
        raw = encoded(Image.new("RGBA", im.size))
        self.assertIn(b"auxid:1",raw)
        self.assertFalse(inspect_heif(raw.replace(b"auxid:1",b"auxid:2")).safe_to_encode)

    def test_avif_sdr_with_dedicated_icc_and_standard_alpha(self):
        icc = ImageCms.ImageCmsProfile(ImageCms.createProfile("sRGB")).tobytes()
        for mode, kwargs in (("RGB",{}), ("RGB",{"icc_profile":icc}), ("RGBA",{})):
            with self.subTest(mode=mode,icc=bool(kwargs)):
                image = Image.new(mode, (100,80),(120,77,10,90) if mode=="RGBA" else "red")
                stream = BytesIO()
                image.save(stream,"AVIF",max_threads=1,**kwargs)
                raw = stream.getvalue()
                with Image.open(BytesIO(raw)) as decoded:
                    decoded.load()
                    self.assertEqual(avif_to_heic_issue(raw, decoded), "")
                    if kwargs:
                        self.assertIn(b"nclx"+struct.pack(">HH",2,2),raw)
                    nclx=raw.index(b"nclx")
                    hdr=raw[:nclx+6]+struct.pack(">H",16)+raw[nclx+8:]
                    self.assertTrue(avif_to_heic_issue(hdr,decoded))
                    high=bytearray(raw)
                    high[raw.index(b"av1C")+6] |= 0x40
                    self.assertTrue(avif_to_heic_issue(high,decoded))
                    self.assertTrue(avif_to_heic_issue(raw.replace(b"ispe",b"zzzz",1),decoded))

    def test_avif_metadata_and_extra_items(self):
        source = Image.new("RGB",(128,96),"red")
        for kwargs in ({"save_all":True,"append_images":[Image.new("RGB",source.size,"blue")]},
                       {"xmp":b"<hdrgm:Version>1</hdrgm:Version>"}):
            with self.subTest(keys=list(kwargs)):
                stream=BytesIO()
                source.save(stream,"AVIF",max_threads=1,**kwargs)
                raw=stream.getvalue()
                with Image.open(BytesIO(raw)) as decoded:
                    self.assertTrue(avif_to_heic_issue(raw,decoded))

    def test_icc_sdr_rejects_abnormal_trc_cicp_and_tag_bounds(self):
        standard = ImageCms.ImageCmsProfile(ImageCms.createProfile("sRGB")).tobytes()
        self.assertEqual(icc_sdr_issue(standard), "")
        keys = {standard[i:i+4]: i for i in range(132,132+12*struct.unpack_from(">I",standard,128)[0],12)}
        bad_table=bytearray(standard)
        struct.pack_into(">I",bad_table,keys[b"rXYZ"]+4,len(standard)+10)
        self.assertTrue(icc_sdr_issue(bad_table))
        unusual=bytearray(standard)
        trc=struct.unpack_from(">I",standard,keys[b"rTRC"]+4)[0]
        unusual[trc:trc+16]=struct.pack(">4s4xH2xI",b"para",0,4*65536)
        self.assertTrue(icc_sdr_issue(unusual))
        for transfer in (16,18):
            hdr=bytearray(standard)
            i=keys[b"desc"]
            hdr[i:i+4]=b"cicp"
            where=struct.unpack_from(">I",standard,i+4)[0]
            hdr[where:where+12]=b"cicp"+bytes((0,0,0,0,9,transfer,9,1))
            self.assertTrue(icc_sdr_issue(hdr))

    def test_concrete_grid_and_clli_protection_message(self):
        raw = encoded(Image.new("RGB", (192, 128)), tile_size=64)
        with Image.open(BytesIO(raw)) as image:
            # libheif reports these facts together for camera grid images.
            image.info["content_light_level"] = {"max_content_light_level": 700, "max_pic_average_light_level": 320}
            issue = heif_source_issue(image, inspect_heif(raw))
            self.assertIn("3×2 网格", issue)
            self.assertIn("CLLI", issue)

    def test_unknown_required_property_conflicting_depth_and_truncation(self):
        raw = encoded()
        data = bytearray(raw)
        at = data.index(b"pixi") + 4 + 5
        data[at] = 12
        for blob in (data, raw[:-5], raw.replace(b"hvcC",b"zzzz",1), raw[:20]):
            with self.subTest(size=len(blob)):
                self.assertFalse(inspect_heif(blob).safe_to_encode)


if __name__ == "__main__":
    unittest.main()

