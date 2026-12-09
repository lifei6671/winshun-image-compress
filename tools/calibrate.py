"""Compare decoded JPEG/PNG/WebP/AVIF candidates to an independent SSIMULACRA2 score."""
import argparse
import csv
from io import BytesIO
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import threading
import time

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from image_engine import Options
from image_inputs import prepare
from image_quality import Evaluator, analyze, planes, display_rgb
from image_strategy import policy
import image_codecs as codec
from PIL import Image


def external_quality(evaluator, metric, ref, distorted):
    full, local = [], []
    def compare(a,b):
        a.save(ref)
        b.save(distorted)
        return float(subprocess.check_output([metric,ref,distorted],timeout=30))
    for i,(a,b) in enumerate(zip(evaluator.planes,evaluator.candidate_planes)):
        full.append(compare(a,b))
        if min(a.size) >= 128 and max(a.size)>192:
            x,y = evaluator.worst_blocks[i]
            x = min(max(0,8*x-60),a.width-128)
            y = min(max(0,8*y-60),a.height-128)
            box = x,y,x+128,y+128
            local.append(compare(a.crop(box),b.crop(box)))
    return min(full),min(local) if local else None,len(full)


def measure(manifest, metric, destination):
    pick = {"landscape", "portrait", "software-screenshot", "gradient", "cartoon", "code-screenshot", "transparent-icon", "qr-code"}
    rows = []
    with tempfile.TemporaryDirectory() as temp:
        ref, distorted = (Path(temp)/name for name in ("ref.png", "out.png"))
        for item in json.loads(manifest.read_text(encoding="utf-8")):
            if item["id"] not in pick:
                continue
            for fmt in ("jpeg", "png", "webp", "avif"):
                with Image.open(item["path"]) as src:
                    work, meta = prepare(src, fmt.upper())
                    work.thumbnail((576,448))
                    alpha = work.getchannel("A") if work.mode == "RGBA" else None
                    work = display_rgb(work, meta.get("icc_profile"))
                    if alpha is not None:
                        work.putalpha(alpha)
                    work.info.clear()
                features = analyze(work)
                evaluator = Evaluator(work,None,features)
                for q in (45, 65, 80, 90):
                    start = time.monotonic()
                    if fmt == "jpeg":
                        data = codec.jpeg(work,q,2,{},True,threading.Event(),start+12)
                    elif fmt == "png":
                        try:
                            data = codec.quantize_png(work,work.convert("RGBA").tobytes(),256,.5,max(1,q-42),q,{},{})
                        except RuntimeError:
                            continue
                    elif fmt == "webp":
                        data = codec.webp(work,q,4,False,{})
                    else:
                        data = codec.avif(work,q,"4:2:0",8,{})
                    encode_s = time.monotonic()-start
                    with Image.open(BytesIO(data)) as decoded:
                        decoded.load()
                        score = evaluator.evaluate(decoded)
                    external,detail,count = external_quality(evaluator,metric,ref,distorted)
                    row = dict(sample=item["id"], codec=fmt, q=q, size=len(data), encode_s=encode_s,
                               ssimulacra2=external, ssimulacra2_detail=detail, backgrounds=count, **vars(score))
                    for mode in ("smart", "high", "extreme"):
                        row[mode] = score.meets(policy(Options(mode)).limits)
                    rows.append(row)
        # Exercise alpha directly; opaque photographs cannot calibrate alpha error.
        matte = Image.new("RGBA",(256,256),(35,130,235,255))
        ramp = Image.linear_gradient("L")
        matte.putalpha(ramp)
        ev = Evaluator(matte,None,analyze(matte))
        for levels in (4,8,16,32,48,64,128):
            weak = matte.copy()
            weak.putalpha(ramp.point([round(round(i*(levels-1)/255)*255/(levels-1)) for i in range(256)]))
            encoded = codec.save(weak,"PNG")
            with Image.open(BytesIO(encoded)) as check:
                score = ev.evaluate(check)
            external,detail,count = external_quality(ev,metric,ref,distorted)
            row = dict(sample="alpha-ramp",codec="alpha-levels",q=levels,size=len(encoded),encode_s=None,
                       ssimulacra2=external,ssimulacra2_detail=detail,backgrounds=count,**vars(score))
            for mode in ("smart","high","extreme"):
                row[mode] = score.meets(policy(Options(mode)).limits)
            rows.append(row)
    with destination.open("w",newline="",encoding="utf-8") as out:
        writer = csv.DictWriter(out,fieldnames=rows[0].keys())
        writer.writeheader()
        writer.writerows(rows)


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    for name in ("manifest","ssimulacra2","output"):
        cli.add_argument(name,type=Path)
    args = cli.parse_args()
    measure(args.manifest,args.ssimulacra2,args.output)
