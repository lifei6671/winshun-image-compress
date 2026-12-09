"""Download only public reproducible fixtures/tools. Never reads or uploads private images."""
import argparse
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import urllib.request
import zipfile
import run

FILES={
 'originals/Fronalpstock_big.jpg':('https://upload.wikimedia.org/wikipedia/commons/3/3f/Fronalpstock_big.jpg','24eb29eccdf0af691b406d1a3d22c0ef5d761cc454d8a917848c33958f6fc857'),
 'originals/astronaut.png':('https://raw.githubusercontent.com/imageio/imageio-binaries/master/images/astronaut.png','88431cd9653ccd539741b555fb0a46b61558b301d4110412b5bc28b5e3ea6cb5'),
 'tools/jxl-0.13.0.zip':('https://github.com/libjxl/libjxl/releases/download/v0.13.0/jxl-x64-windows-static.zip','e394519c05ea9e5b83947f89b40afbf1ea7c631a608406c5de945a4c5bdcdcb7'),
 'tools/mozjpeg-4.0.3.zip':('https://github.com/mozilla/mozjpeg/releases/download/v4.0.3/mozjpeg-v4.0.3-win-x64.zip','c8db69b2bbf9cff05447e60454b55317f719d9793b9100597bfcd4682836f7ee')}


def main():
    parser=argparse.ArgumentParser();parser.add_argument('--sevenzip',default='7z');args=parser.parse_args()
    for relative,(url,digest) in FILES.items():
        path=run.CACHE/relative;path.parent.mkdir(parents=True,exist_ok=True)
        if not path.is_file():
            request=urllib.request.Request(url,headers={'User-Agent':'WinShun-local-image-benchmark/1.0'})
            with urllib.request.urlopen(request,timeout=90) as source,path.open('wb') as dest:shutil.copyfileobj(source,dest)
        if run.sha(path)!=digest:raise RuntimeError('SHA256 mismatch: '+str(path))
    folder=run.CACHE/'tools/jxl-0.13.0';exe=folder/'x64-windows-static/bin/butteraugli_main.exe'
    if not exe.is_file():
        subprocess.run([args.sevenzip,'x','-y',str(run.CACHE/'tools/jxl-0.13.0.zip'),'-o'+str(folder)],check=True)
    if run.sha(exe)!='29f2f121148ac205097e25756d6181c082662770b610e2779279ce07cf20261c':raise RuntimeError('Butteraugli SHA mismatch')
    old=run.CACHE/'tools/mozjpeg-4.0.3'
    binary=old/'static/Release/cjpeg-static.exe'
    if not binary.is_file():
        with zipfile.ZipFile(run.CACHE/'tools/mozjpeg-4.0.3.zip') as archive:archive.extractall(old)
    if run.sha(binary)!='dac0b9d64f660a150ef03a6137836592528c30fc3fd5e39511c2cff7a8206ae1':raise RuntimeError('MozJPEG4.0.3 SHA mismatch')
    print('Public samples verified. Set WINSHUN_BENCH_BUTTERAUGLI='+str(exe))


if __name__=='__main__':main()
