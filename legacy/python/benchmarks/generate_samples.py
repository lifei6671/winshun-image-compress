"""Reproducible calibration corpus. Public originals and generated outputs stay in cache."""
from pathlib import Path
import argparse
import hashlib
import json
import os
import struct
import sys

HERE = Path(__file__).resolve().parent
PLUGIN = HERE.parent
CACHE = Path(os.environ.get("WINSHUN_BENCH_CACHE", Path.home() / ".codex/tmp/winshun-smart-benchmark-cache"))
sys.path[:0] = [str(PLUGIN / "vendor"), str(CACHE / "metrics_vendor")]
import numpy as np
from PIL import Image, ImageDraw, ImageFont, ImageCms
import qrcode

LANDSCAPE = {"source": "https://commons.wikimedia.org/wiki/File:Fronalpstock_big.jpg", "author": "Hannes Röst", "license": "CC-BY-SA-3.0", "license_url": "https://creativecommons.org/licenses/by-sa/3.0/"}
PORTRAIT = {"source": "https://scikit-image.org/docs/stable/api/skimage.data.html#skimage.data.astronaut", "author": "NASA / Eileen Collins portrait", "license": "public-domain", "download": "https://raw.githubusercontent.com/imageio/imageio-binaries/master/images/astronaut.png"}
OWN = {"source": "generate_samples.py", "author": "Reproducible synthetic benchmark fixture", "license": "GPL-3.0-or-later"}


def font(size, mono=False):
    candidates = [Path("C:/Windows/Fonts/consola.ttf") if mono else Path("C:/Windows/Fonts/msyh.ttc"),
        Path(os.environ.get("LOCALAPPDATA", "")) / "Programs/WinShun/fonts/AlibabaPuHuiTi-3-55-Regular.ttf"]
    for path in candidates:
        if path.is_file():
            return ImageFont.truetype(str(path), size)
    return ImageFont.load_default(size=size)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--private", type=Path, help="Record an external authorized local photo without copying it")
    args = parser.parse_args()
    folder = CACHE / "samples"
    folder.mkdir(parents=True, exist_ok=True)
    manifest = []

    def add(name, image, category, provenance=OWN, *, extension="png", features=(), rois=(), **save):
        path = folder / (name + "." + extension)
        if extension == "png":
            save.setdefault("compress_level", 6)
        image.save(path, **save)
        record(path, name, category, provenance, features, rois)

    def record(path, name, category, provenance, features=(), rois=()):
        manifest.append({"id": name, "path": str(path), "category": category, "provenance": provenance,
            "features": list(features), "rois": list(rois), "sha256": hashlib.sha256(path.read_bytes()).hexdigest()})

    with Image.open(CACHE / "originals/Fronalpstock_big.jpg") as source:
        landscape = source.resize((1536, 690), Image.Resampling.LANCZOS).convert("RGB")
        high_res = source.resize((4096, 1840), Image.Resampling.LANCZOS).convert("RGB")
    add("landscape", landscape, "landscape", {**LANDSCAPE, "changes": "resized to 1536x690, metadata omitted"}, features=["natural"], rois=[[.35,.35,.6,.7]])
    add("high-resolution", high_res, "high_resolution", {**LANDSCAPE, "changes": "resized to 4096x1840, metadata omitted"}, features=["natural", "large"], rois=[[.35,.35,.5,.65]])
    with Image.open(CACHE / "originals/astronaut.png") as source:
        portrait = source.convert("RGB")
    add("portrait", portrait, "portrait", PORTRAIT, features=["natural", "face"], rois=[[.32,.06,.6,.37]])
    add("landscape-jpeg95",landscape,"landscape",{**LANDSCAPE,"changes":"resized, JPEG quality95 4:4:4"},extension="jpg",quality=95,subsampling=0,features=["natural"],rois=[[.35,.35,.6,.7]])
    add("portrait-jpeg95",portrait,"portrait",{**PORTRAIT,"changes":"JPEG quality95 4:4:4"},extension="jpg",quality=95,subsampling=0,features=["natural","face"],rois=[[.32,.06,.6,.37]])
    phone = landscape.crop((400, 0, 1060, 660)).resize((960, 960), Image.Resampling.LANCZOS)
    exif = Image.Exif(); exif[274] = 6; exif[271] = "Synthetic benchmark proxy"; exif[272] = "Not an actual phone capture"
    add("phone-exif-proxy", phone, "phone_photo_proxy", {**LANDSCAPE, "changes": "crop/resize, JPEG and synthetic EXIF orientation; not a phone photograph"}, extension="jpg", quality=94, subsampling=0, exif=exif, features=["natural", "orientation"], rois=[[.25,.2,.7,.6]])

    software = Image.new("RGB", (1280, 800), "#f8f9fa"); d = ImageDraw.Draw(software)
    d.rectangle((0,0,1279,54), fill="#ffffff"); d.text((24,13), "图片创作工作台  /  Image workflow", fill="#202020", font=font(21))
    d.rectangle((0,55,219,799), fill="#eceef0")
    for y, text in enumerate(["内容", "素材", "图片压缩", "设置"]): d.text((24,90+y*54),text,fill="#444444",font=font(17))
    for row in range(14):
        y=90+row*45
        d.rectangle((244,y,1245,y+37), fill="#ffffff" if row%2==0 else "#f0f0f3")
        d.text((260,y+9),f"{row+1:02d}  文档与素材 image_{row:03d}.png   生成状态已完成",fill="#222222",font=font(14))
        d.text((1050,y+9),"1.28 MB",fill="#888888",font=font(13))
    add("software-screenshot",software,"software_screenshot",features=["text","flat"],rois=[[.2,.09,.72,.28]])
    code = Image.new("RGB", (1280,800), "#191919"); d=ImageDraw.Draw(code)
    lines=['from pathlib import Path','import threading','','def compress_image(source, quality=80):','    """本地处理，保留原始图片。"""','    if quality < 1 or quality > 95:','        raise ValueError("quality out of range")','    output = source.with_suffix(".webp")','    return image.save(output, quality=quality)','','# Typography / punctuation / thin red-blue syntax','values = [0, 1, 2, 3, 5, 8, 13, 21]','path = r"C:\\图片\\工作目录\\原图.png"','assert original.size == output.size']
    for i in range(27):
        line=lines[i%len(lines)]; y=46+i*26
        d.text((24,y),f"{i+1:>3}",fill="#777777",font=font(14,True))
        d.text((88,y),line,fill=('#b4a4ff' if i%3==0 else '#61dafb' if i%3==1 else '#eeeeee'),font=font(15,True))
    add("code-screenshot",code,"code_screenshot",features=["text","flat"],rois=[[.06,.1,.75,.35]])
    web=Image.new("RGB",(1280,900),"white");d=ImageDraw.Draw(web)
    d.rectangle((0,0,1279,56),fill="#fafafa");d.text((35,15),"示例网页  /  Articles and photographs",fill="#242424",font=font(21))
    web.paste(portrait.resize((240,240)),(950,100))
    for i in range(21):
        d.text((50,100+i*32),"文章正文与排版示例：颜色、细线、文字边缘都应清晰。" if i%2==0 else "A readable page preserves small glyphs, punctuation and gradients.",fill="#343434",font=font(17))
    add("webpage-screenshot",web,"webpage_screenshot",{**PORTRAIT,"changes":"portrait placed into a generated web layout"},features=["text","mixed"],rois=[[.03,.1,.7,.35],[.74,.11,.94,.38]])

    icon=Image.new("RGBA",(512,512),(0,0,0,0));d=ImageDraw.Draw(icon)
    d.rounded_rectangle((34,34,477,440),radius=74,fill=(62,99,221,80),outline=(62,99,221,255),width=20)
    d.ellipse((290,100,400,210),fill=(255,197,61,230));d.polygon([(60,400),(210,180),(300,320),(375,220),(455,400)],fill=(48,164,108,180))
    d.polygon([(50,420),(200,420),(200,380),(260,450),(200,510),(200,475),(50,475)],fill=(247,107,21,255))
    # Soft transparency and opaque colored fringes exercise matte/halo failures.
    add("transparent-icon",icon,"transparent_icon",features=["alpha","flat"],rois=[[.04,.05,.35,.35],[.1,.73,.55,1.]])
    cartoon=Image.new("RGB",(1024,768),"#b8e6fa");d=ImageDraw.Draw(cartoon)
    d.ellipse((750,50,910,210),fill="#ffc53d");d.polygon([(0,500),(200,170),(440,500)],fill="#30a46c");d.polygon([(280,550),(670,170),(1024,550)],fill="#56b68b")
    d.rectangle((0,550,1024,768),fill="#d1e5a0");d.rounded_rectangle((390,390,690,650),radius=25,fill="#fff7ed",outline="#242424",width=4)
    d.polygon([(360,400),(540,275),(720,400)],fill="#f76b15");d.rectangle((440,450,500,515),fill="#3e63dd");d.rectangle((570,450,630,515),fill="#3e63dd")
    add("cartoon",cartoon,"cartoon",features=["flat","edges"],rois=[[.35,.34,.72,.68]])
    yy,xx=np.mgrid[0:768,0:1024]
    gradient=np.stack((xx*255/1023,yy*255/767,(xx+yy)*255/1790),axis=2).astype(np.uint8)
    add("gradient",Image.fromarray(gradient),"gradient",features=["gradient"],rois=[[.15,.15,.65,.65]])
    gray=(np.tile(np.linspace(90,150,1500,dtype=np.uint8),(1000,1)))
    add("subtle-gray-gradient",Image.fromarray(gray).convert("RGB"),"gradient",features=["gradient","banding"],rois=[[.05,.15,.95,.75]])
    qr=qrcode.QRCode(version=5,error_correction=qrcode.constants.ERROR_CORRECT_H,box_size=12,border=4)
    qr.add_data("https://example.com/image-benchmark?fixture=20261209");qr.make(fit=True)
    add("qr-code",qr.make_image(fill_color="black",back_color="white").convert("RGB"),"qr_code",features=["qr","text","flat"],rois=[[.1,.1,.9,.9]])
    noise=np.random.default_rng(20261209).integers(0,256,(512,512,3),dtype=np.uint8)
    add("noise",Image.fromarray(noise),"noise",features=["noise"],rois=[[.1,.1,.8,.8]])
    high=(np.tile(np.linspace(0,65535,1024,dtype=np.uint16),(768,1)))
    add("high-depth-gray",Image.frombytes("I;16",(1024,768),high.astype('<u2').tobytes()),"high_bit_depth",features=["high_depth","exact_only"])
    # A real mixed 8/16-bit TIFF: the second page must never be silently downcast.
    n=10; sz=2+n*12+4; p0=8;p1=p0+sz;b0=p1+sz;b1=b0+6;x0=b1+6;x1=x0+3
    def ifd(bits,pixel,nbytes,nextptr):
        tags=[(256,4,1,1),(257,4,1,1),(258,3,3,bits),(259,3,1,1),(262,3,1,2),(273,4,1,pixel),(277,3,1,3),(278,4,1,1),(279,4,1,nbytes),(284,3,1,1)]
        return struct.pack('<H',len(tags))+b''.join(struct.pack('<HHII',*t) for t in tags)+struct.pack('<I',nextptr)
    path=folder/'mixed-depth.tiff';path.write_bytes(struct.pack('<2sHI',b'II',42,p0)+ifd(b0,x0,3,p1)+ifd(b1,x1,6,0)+struct.pack('<HHH',8,8,8)+struct.pack('<HHH',16,16,16)+bytes([20,30,40])+struct.pack('<HHH',10001,20002,30003))
    record(path,"mixed-depth","multi_page",OWN,["high_depth","animated","exact_only"])
    frames=[Image.new("RGB",(256,192),color) for color in ("#3e63dd","#ffc53d","#30a46c")]
    add("animation-gif",frames[0],"animation",extension="gif",save_all=True,append_images=frames[1:],duration=[80,120,200],loop=0,features=["animated","exact_only"])
    add("animation-webp",frames[0],"animation",extension="webp",save_all=True,append_images=frames[1:],duration=[80,120,200],loop=0,lossless=True,features=["animated","exact_only"])
    add("multi-page",frames[0],"multi_page",extension="tiff",save_all=True,append_images=frames[1:],compression="raw",features=["animated","exact_only"])
    add("already-jpeg",landscape,"already_compressed",LANDSCAPE,extension="jpg",quality=75,subsampling=2,optimize=True,features=["natural","already"],rois=[[.35,.3,.6,.7]])
    add("already-webp",portrait,"already_compressed",PORTRAIT,extension="webp",quality=80,method=6,features=["natural","already"],rois=[[.32,.06,.6,.37]])
    add("already-palette",software.quantize(colors=64),"already_compressed",features=["text","flat","already"],optimize=True)
    add("tiny",Image.new("RGBA",(1,1),(20,30,40,80)),"tiny",features=["alpha","exact_only"])
    icc=ImageCms.ImageCmsProfile(ImageCms.createProfile("sRGB")).tobytes()
    add("icc-portrait",portrait,"icc_profile",PORTRAIT,features=["natural","icc"],icc_profile=icc)
    for name,data in (("broken.png",b'not an image'),("truncated.jpg",(folder/'already-jpeg.jpg').read_bytes()[:80])):
        path=folder/name;path.write_bytes(data);record(path,Path(name).stem,"invalid",OWN,["invalid"])
    if args.private:
        record(args.private,"private-local-photo","local_photo_unknown_camera",{"source":"user-authorized local file; not copied or uploaded","license":"private-not-redistributable"},["natural","private"],[[.2,.15,.65,.55]])
    (HERE/'samples.json').write_text(json.dumps(manifest,ensure_ascii=False,indent=2),encoding='utf-8')
    print(json.dumps({"samples":len(manifest),"cache":str(CACHE),"manifest":str(HERE/'samples.json')}))


if __name__ == "__main__":
    main()
