import json
from pathlib import Path
import struct
import tempfile
import unittest
import zlib
import run
import numpy as np
from PIL import Image
from benchmark_metrics import evaluate,frame_integrity,normalise
from report import exact_display,paired


class Measurements(unittest.TestCase):
    def setUp(self):
        self.temp=tempfile.TemporaryDirectory(dir=run.CACHE);self.root=Path(self.temp.name)
    def tearDown(self):self.temp.cleanup()
    def save(self,name,image):
        path=self.root/name;image.save(path);return path
    def test_exact_and_local_damage(self):
        rng=np.random.default_rng(42);a=rng.integers(0,256,(384,512,3),dtype=np.uint8)
        source=self.save('a.png',Image.fromarray(a));copy=self.save('copy.png',Image.fromarray(a))
        exact=evaluate(source,copy,{}, {},self.root)
        self.assertTrue(exact['pixels_exact']);self.assertEqual(exact['ssim_rgb_min'],1)
        b=a.copy();b[128:192,256:320]=255-b[128:192,256:320]
        damaged=self.save('damaged.png',Image.fromarray(b));score=evaluate(source,damaged,{}, {},self.root)
        self.assertFalse(score['pixels_exact']);self.assertLess(score['ssim_tile_min'],score['ssim_rgb_min']-.1)
    def test_alpha_loss_is_visible_on_black(self):
        a=Image.new('RGBA',(128,128),(255,255,255,0));source=self.save('alpha.png',a)
        output=self.save('opaque.png',Image.new('RGB',a.size,'white'))
        result=evaluate(source,output,{}, {},self.root)
        self.assertEqual(result['alpha_mae'],255);self.assertEqual(len(result['psnr_db']),2)
        self.assertEqual(result['max_abs_error'],[0,255])
    def test_gamma_normalisation(self):
        from PIL.PngImagePlugin import PngInfo
        pixels=np.tile(np.arange(256,dtype=np.uint8),(64,1));image=Image.fromarray(pixels).convert('RGB')
        info=PngInfo();info.add(b'gAMA',struct.pack('>I',45455))
        source=self.root/'gamma.png';image.save(source,pnginfo=info)
        actual,warnings=normalise(source)
        linear=(pixels.astype(np.float64)/255)**(1/.45455)
        expected=np.rint(np.where(linear<=.0031308,12.92*linear,1.055*linear**(1/2.4)-.055)*255).astype(np.uint8)
        self.assertTrue(np.array_equal(np.asarray(actual)[:,:,0],expected));self.assertFalse(warnings)
    def test_frame_and_high_precision_integrity(self):
        frames=[Image.new('RGB',(32,32),color) for color in ['red','blue']]
        source=self.root/'multi.tiff';frames[0].save(source,save_all=True,append_images=frames[1:])
        output=self.save('single.png',frames[0]);self.assertFalse(frame_integrity(source,output)['frame_count_equal'])
        pixels=np.arange(1024,dtype=np.uint16).reshape(32,32)
        high=self.save('high.png',Image.fromarray(pixels));low=self.save('low.png',Image.fromarray((pixels//4).astype(np.uint8)))
        self.assertFalse(frame_integrity(high,low)['pixels_exact'])
        self.assertFalse(frame_integrity(high,low)['precision_equal'])
    def test_native_rgb16_tiff_low_bits_are_not_hidden_by_pillow_rgb8(self):
        import tifffile
        a=np.full((32,32,3),32768,dtype=np.uint16);b=a.copy();b[0,0,0]+=1
        first=self.root/'a.tiff';second=self.root/'b.tiff'
        tifffile.imwrite(first,a,photometric='rgb',metadata=None)
        tifffile.imwrite(second,b,photometric='rgb',metadata=None)
        with Image.open(first) as x,Image.open(second) as y:self.assertEqual(x.tobytes(),y.tobytes())
        result=frame_integrity(first,second)
        self.assertTrue(result['precision_equal']);self.assertFalse(result['pixels_exact'])
    def test_windows_job_includes_child_peak(self):
        job=run.MemoryJob();before=job.peak()
        run.subprocess.run([run.sys.executable,'-c','import time; a=bytearray(24*1024*1024); time.sleep(.02)'],check=True)
        self.assertIsNone(job.error);self.assertGreater(job.peak(),before+16)
    def test_report_never_pairs_different_sources_or_drops_display_semantics(self):
        row={'status':'ok','source_unchanged':True,'frame_count_equal':True,'visual_size_equal':True,
             'precision_equal':True,'source_frames':1,'alpha_mae':0,'ssimulacra2_min':90,
             'ssimulacra2_roi_min':90,'pixels_exact':True,'max_abs_error':[0],
             'source_sha256':'first','output_bytes':100,'output_format':'PNG'}
        self.assertEqual(paired({'a':row},{'a':{**row,'source_sha256':'second'}},strict=True)['count'],0)
        self.assertEqual(paired({'a':row},{'a':{**row,'output_bytes':90}},strict=True)['count'],1)
        self.assertEqual(paired({'a':row},{'a':{**row,'output_format':'BMP'}},strict=True)['count'],0)
        self.assertFalse(exact_display({**row,'max_abs_error':[9]}))


if __name__=='__main__':unittest.main()
