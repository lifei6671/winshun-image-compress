"""Check the store package and run its native entry point using only the host Qt layout."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile
import zipfile
import zlib

REGISTRY_COMMIT = "d6d9d44d6bb0dbf3f510930a2b8b8f731529d325"
HOST_LIBS = ("Core", "Gui", "Network", "OpenGL", "Qml", "QmlMeta", "QmlModels", "QmlWorkerScript",
             "Quick", "QuickControls2", "QuickControls2Basic", "QuickControls2BasicStyleImpl",
             "QuickControls2Impl", "QuickEffects", "QuickLayouts", "QuickShapes", "QuickTemplates2")


def simulated_host(sdk, host):
    """Create the shared host layout on CI machines without WinShun installed."""
    host.mkdir()
    for name in HOST_LIBS:
        shutil.copy2(sdk/"bin"/f"Qt6{name}.dll", host)
    # WinShun provides the concrete Basic style, without a generic Controls qmldir.
    for module in ("QML", "QtQml", "QtQml/Models", "QtQml/WorkerScript", "QtQuick", "QtQuick/Window",
                   "QtQuick/Layouts", "QtQuick/Templates", "QtQuick/Controls/impl",
                   "QtQuick/Controls/Basic", "QtQuick/Controls/Basic/impl"):
        target = host/"qml"/module
        target.mkdir(parents=True, exist_ok=True)
        for path in (sdk/"qml"/module).iterdir():
            if path.is_file() and path.suffix.lower() in ("", ".qml", ".js", ".dll") and not path.name.endswith("plugind.dll"):
                shutil.copy2(path,target)
    (host/"platforms").mkdir()
    for item in ("qwindows.dll", "qoffscreen.dll"):
        shutil.copy2(sdk/"plugins/platforms"/item, host/"platforms"/item)
    return host


def fixture(path):
    def chunk(kind, payload):
        return struct.pack(">I", len(payload)) + kind + payload + struct.pack(">I", zlib.crc32(kind+payload))
    width, height = 240, 164
    pixels = b"".join(b"\0"+b"".join(b"\x23\x56\xb2" if x < 140 and y < 110 else b"\xff\xff\xff"
                                    for x in range(width)) for y in range(height))
    path.write_bytes(b"\x89PNG\r\n\x1a\n"+chunk(b"IHDR", struct.pack(">2I5B", width,height,8,2,0,0,0))
                     +chunk(b"IDAT", zlib.compress(pixels, 0))+chunk(b"IEND", b""))


def smoke_native(root, work, host, ci):
    env = {k:v for k,v in os.environ.items()
           if not k.upper().startswith(("QT_", "QML", "PYTHON", "WS_QT"))}
    env["WS_QT_DIR"] = str(host.resolve())
    env["PATH"] = os.pathsep.join((str(Path(os.environ["SystemRoot"])/"System32"), os.environ["SystemRoot"]))
    env["WS_DATA_DIR"] = str(work/"data")
    if ci:
        env.update(QT_QPA_PLATFORM="offscreen", QT_QUICK_BACKEND="software")
    exe = root/"WinShunImageCompress.exe"
    def run(args):
        result = subprocess.run([str(exe), *map(str,args)], cwd=work, env=env, stdin=subprocess.DEVNULL,
                                capture_output=True, encoding="utf-8", errors="replace", timeout=60)
        if result.returncode:
            raise RuntimeError(f"Native command {args[0]} failed ({result.returncode}): {result.stdout} {result.stderr}")
        return json.loads(result.stdout)
    source = work/"source.png"
    fixture(source)
    initial = hashlib.sha256(source.read_bytes()).digest()
    for fmt in ("png","jpg","webp","avif","heic"):
        data = run(["--process", source, "--mode","smart","--format",fmt,"--output-dir",work])
        output = Path(data["output"])
        with output.open("rb") as stream:
            head = stream.read(48)
        end = min(len(head), int.from_bytes(head[:4], "big"))
        brands = {head[8:12], *(head[i:i+4] for i in range(16,end-3,4))} if head[4:8]==b"ftyp" else set()
        match = {"png":head.startswith(b"\x89PNG\r\n\x1a\n"),"jpg":head.startswith(b"\xff\xd8\xff"),
                 "webp":head[:4]==b"RIFF" and head[8:12]==b"WEBP",
                 "avif":b"avif" in brands,
                 "heic":bool({b"heic", b"heix"} & brands)}
        if not match[fmt] or output.resolve()==source.resolve() or output.stat().st_size!=data["after"]:
            raise ValueError(f"Incorrect native {fmt} output: {data}")
    actual = run(["--self-test",work/"ui"])
    screen = work/"ui/window.png"
    if actual.get("self_test")!="passed" or not screen.is_file() or screen.stat().st_size<256:
        raise ValueError(f"Native QML queue or screenshot failed: {actual}")
    if hashlib.sha256(source.read_bytes()).digest()!=initial:
        raise ValueError("Source image was modified")


def verify(package, registry, smoke=True, host_qt=None, qt_sdk=None):
    revision = subprocess.check_output(["git","-C",str(registry),"rev-parse","HEAD"],text=True).strip()
    if revision != REGISTRY_COMMIT:
        raise SystemExit("Official checker revision must be "+REGISTRY_COMMIT)
    sys.path.insert(0,str(registry/"tools"))
    import check
    with zipfile.ZipFile(package) as archive:
        manifest = json.loads(archive.read("plugin.json"))
        result = check.check_package(package.read_bytes(),manifest["id"],manifest["version"],
                                     package.name,unreviewed_native=True)
        for warning in result.warnings:
            print("Warning:", warning)
        if result.errors:
            raise SystemExit("\n".join(result.errors))
        files = json.loads(archive.read("PACKAGE-CONTENTS.json"))["files"]
        if set(files)|{"PACKAGE-CONTENTS.json"} != set(archive.namelist()):
            raise ValueError("Archive inventory is incomplete")
        for path,digest in files.items():
            if hashlib.sha256(archive.read(path)).hexdigest()!=digest:
                raise ValueError(f"Archive digest mismatch: {path}")
            name = Path(path).name.lower()
            if name.startswith(("qt6","pyside","python3")) or name.endswith((".py",".pyc",".pyd")):
                raise ValueError(f"Unexpected runtime dependency: {path}")
        if smoke:
            with tempfile.TemporaryDirectory(prefix="winshun-native-check-") as scratch:
                work=Path(scratch)
                root=work/"plugin"
                archive.extractall(root)
                if qt_sdk:
                    host=simulated_host(qt_sdk,work/"host")
                else:
                    host=host_qt or Path(os.environ["LOCALAPPDATA"])/"Programs/WinShun"
                smoke_native(root, work, host, bool(qt_sdk))
    with package.open("rb") as stream:
        digest=hashlib.file_digest(stream,"sha256").hexdigest()
    print(json.dumps({"official_check":"passed","smoke":smoke,"sha256":digest,"bytes":package.stat().st_size}))
    return result


if __name__ == "__main__":
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("package",type=Path)
    parser.add_argument("--registry",type=Path,required=True)
    parser.add_argument("--no-smoke",action="store_true")
    runtime=parser.add_mutually_exclusive_group()
    runtime.add_argument("--host-qt",type=Path)
    runtime.add_argument("--qt-sdk",type=Path)
    args=parser.parse_args()
    verify(args.package,args.registry,not args.no_smoke,args.host_qt,args.qt_sdk)
