"""Check the actual archive with pinned official tools, then smoke-test its isolated runtime."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import zipfile

REGISTRY_COMMIT = "d6d9d44d6bb0dbf3f510930a2b8b8f731529d325"
SMOKE = r"""
import sys,time,json,hashlib
from pathlib import Path
sys.path.insert(0,sys.argv[1])
import image_engine as engine
import main
from types import SimpleNamespace
from PIL import Image,ImageDraw,ImageChops
from desktop_ui import ImageWindow
from PySide6.QtCore import QObject,QUrl
root, data = Path(sys.argv[1]),Path(sys.argv[2])
assert main.query(SimpleNamespace(text=""), None)[0]["id"] == "open"
assert all(engine.CODECS.values()),engine.CODECS
source=data/"input.png"
im=Image.new("RGB",(240,164),"white")
ImageDraw.Draw(im).rectangle((10,14,120,132),fill="royalblue")
im.save(source,compress_level=0)
digest=hashlib.sha256(source.read_bytes()).hexdigest()
for fmt in ("png","jpg","webp","avif","heic"):
 result=engine.process_file(source,engine.Options("smart",fmt,80,str(data)))
 with Image.open(result.output) as out:
  out.load()
  assert out.size==im.size and out.format==engine.FORMATS[fmt]
again=engine.process_file(source,engine.Options("lossless","heic",80,str(data)))
with Image.open(again.output) as out:
 assert out.format=="HEIF"
 assert not ImageChops.difference(im.convert("RGBA"),out.convert("RGBA")).getbbox(alpha_only=False)
assert hashlib.sha256(source.read_bytes()).hexdigest()==digest
ui=ImageWindow(data/"window",show=False)
try:
 for theme in ("light","dark"):
  ui.apply_appearance({"theme":theme})
  ui.app.processEvents()
 modes=ui.root.findChild(QObject,"compressionMode")
 codes=modes.property("codes").toVariant()
 for mode in ("smart","high","lossless","lossy","jpeg","lossy"):
  index=codes.index(mode)
  modes.setProperty("currentIndex",index);modes.activated.emit(index)
  ui.app.processEvents()
  spin=ui.root.findChild(QObject,"outputQuality")
  numeric=mode in ("lossy","jpeg")
  assert spin.property("contentItem").isVisible()==numeric
  if numeric:
   assert int(spin.property("contentItem").property("text"))==ui.quality
 ui.outputDir=str(data);ui.outputFormat="png";ui.mode="high"
 ui.dropUrls([QUrl.fromLocalFile(str(source))])
 item=next(iter(ui.entries.values()))
 deadline=time.monotonic()+24
 while not (item.result or item.error) and time.monotonic()<deadline:
  ui.app.processEvents();ui.poll();time.sleep(.02)
 assert item.result,item.error
 ui.root.show()
 ui.app.processEvents()
 assert not ui.root.grabWindow().isNull()
 print(json.dumps({"query":True,"codecs":engine.CODECS,"formats":5,"qt_queue":True,"quality_mode_switch":True}))
finally:
 ui.dispose()
"""


def verify(package, registry, smoke=True):
    revision = subprocess.check_output(
        ["git", "-C", str(registry), "rev-parse", "HEAD"], text=True).strip()
    if revision != REGISTRY_COMMIT:
        raise SystemExit("Official checker revision must be " + REGISTRY_COMMIT)
    sys.path.insert(0, str(registry/"tools"))
    import check

    with zipfile.ZipFile(package) as archive:
        manifest = json.loads(archive.read("plugin.json"))
    result = check.check_package(package.read_bytes(),manifest["id"],manifest["version"],
                                 package.name,unreviewed_native=True)
    for warning in result.warnings:
        print("Warning:",warning)
    if result.errors:
        raise SystemExit("\n".join(result.errors))
    if smoke:
        with tempfile.TemporaryDirectory(prefix="winshun-release-smoke-") as temp:
            root = Path(temp)/"plugin"
            data = Path(temp)/"data"
            data.mkdir()
            with zipfile.ZipFile(package) as archive:
                archive.extractall(root)
            subprocess.run([sys.executable,"-I","-S","-B","-X","utf8","-c",SMOKE,str(root),str(data)],
                           env=dict(os.environ,QT_QPA_PLATFORM="offscreen"),check=True,timeout=90)
    with package.open("rb") as stream:
        digest = hashlib.file_digest(stream,"sha256").hexdigest()
    print(json.dumps({"official_check":"passed","smoke":smoke,"sha256":digest,"bytes":package.stat().st_size}))
    return result


if __name__ == "__main__":
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("package",type=Path)
    parser.add_argument("--registry",type=Path,required=True)
    parser.add_argument("--no-smoke",action="store_true")
    args=parser.parse_args()
    verify(args.package,args.registry,not args.no_smoke)
