"""Build the standalone ZIP with a private, hash-locked Qt runtime. Python is build-time only."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import posixpath
import runpy
import shutil
import subprocess
import tarfile
import tempfile
from urllib.request import urlopen
import zipfile

ROOT = Path(__file__).resolve().parents[1]
LOCK = ROOT/"tools/portable-deps.lock.json"
FONT_LOCK = ROOT/"tools/portable-font.lock.json"


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def check(path, expected):
    if not path.is_file() or digest(path) != expected:
        raise ValueError("Locked runtime file missing or changed: " + str(path))


def copy(source, target):
    target.parent.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(source, target)


def ui_font(cache, target):
    """Only the standalone distribution carries the unmodified host-matching font."""
    lock = json.loads(FONT_LOCK.read_bytes())
    fetch = runpy.run_path(str(ROOT/"tools/prepare-native.py"))["fetch"]
    cache.mkdir(parents=True, exist_ok=True)
    for destination, record in lock["files"].items():
        copy(fetch(cache, record), target/destination)
    copy(FONT_LOCK, target/"tools/portable-font.lock.json")


def qt_runtime(qt, target, app, lock):
    env = dict(os.environ)
    env["PATH"] = str(qt/"bin") + os.pathsep + env.get("PATH", "")
    command = [str(qt/"bin/windeployqt.exe"), "--release", "--qmldir", str(ROOT/"ui"),
               "--no-translations", "--no-system-d3d-compiler", "--no-system-dxc-compiler",
               "--no-opengl-sw", "--no-compiler-runtime", "--no-ffmpeg", "--no-patchqt",
               "--skip-plugin-types", "generic,imageformats,networkinformation,tls,qmltooling,qmllint,qmlls,styles,sqldrivers",
               "--exclude-plugins", "qdirect2d,qminimal,qoffscreen", "--dry-run", "--json",
               "--dir", str(target), str(app)]
    result = subprocess.run(command, env=env, capture_output=True, text=True, encoding="utf8", timeout=120)
    if result.returncode:
        raise ValueError("windeployqt failed: " + result.stdout + result.stderr)
    files = json.loads(result.stdout)["files"]
    selected = {Path(item["source"]).relative_to(qt).as_posix(): item for item in files
                if not item["source"].endswith(".qmltypes")}
    if set(selected) != set(lock["qt_files"]):
        raise ValueError("QML deployment dependencies changed; update the reviewed portable runtime lock")
    for name, item in selected.items():
        source = qt/name
        check(source, lock["qt_files"][name])
        destination = Path(item["target"])/source.name
        if not destination.resolve().is_relative_to(target.resolve()):
            raise ValueError("Qt deployment path escaped private runtime")
        copy(source, destination)
    for name, expected in lock["qt_metadata"].items():
        check(qt/name, expected)
        copy(qt/name, target.parent/"third_party/qt"/name)


def compiler_runtime(cache, override, target, lock):
    record = lock["crt_archive"]
    if override:
        for name, expected in lock["crt_files"].items():
            check(override/name, expected)
            copy(override/name, target/name)
        return
    archive = cache/record["file"]
    if not archive.exists():
        with tempfile.TemporaryDirectory(dir=cache) as temp:
            pending = Path(temp)/record["file"]
            with urlopen(record["url"], timeout=60) as source, pending.open("wb") as dest:
                shutil.copyfileobj(source, dest, 1024*1024)
            check(pending, record["sha256"])
            pending.rename(archive)
    check(archive, record["sha256"])
    with zipfile.ZipFile(archive) as package:
        for name, expected in lock["crt_files"].items():
            data = package.read(record["prefix"]+name)
            if hashlib.sha256(data).hexdigest() != expected:
                raise ValueError("MSVC redistributable DLL hash mismatch: " + name)
            (target/name).write_bytes(data)


def qt_notices(sources, target, lock):
    # Read source tarballs sequentially, avoiding repeated decompression for each notice.
    for filename, record in lock["sources"].items():
        archive = sources/filename
        prefix = record["prefix"]
        selected = set()
        attributes = {}
        with tarfile.open(archive, "r|*") as stream:
            for member in stream:
                if member.isfile() and member.name.endswith("/qt_attribution.json"):
                    raw = stream.extractfile(member).read()
                    attributes[member.name] = raw
                    data = json.loads(raw, strict=False)
                    for item in data if isinstance(data, list) else [data]:
                        names = item.get("LicenseFile", [])
                        for name in [names] if isinstance(names, str) else names:
                            selected.add(posixpath.normpath(posixpath.join(posixpath.dirname(member.name), name)))
        for name in selected:
            if not name.startswith(prefix):
                raise ValueError("Qt license path escaped source archive")
        found = set()
        with tarfile.open(archive, "r|*") as stream:
            for member in stream:
                if not member.isfile() or not member.name.startswith(prefix):
                    continue
                relative = member.name.removeprefix(prefix)
                if relative.startswith("LICENSES/") or member.name in selected or relative == ".tag":
                    file = target/record["module"]/relative
                    file.parent.mkdir(parents=True, exist_ok=True)
                    file.write_bytes(stream.extractfile(member).read())
                    found.add(member.name)
        if selected-found:
            raise ValueError("A Qt attribution license is missing: " + str(selected-found))
        for name, raw in attributes.items():
            file = target/record["module"]/name.removeprefix(prefix)
            file.parent.mkdir(parents=True, exist_ok=True)
            file.write_bytes(raw)
        if record["module"] == "qtbase" and (target/"qtbase/.tag").read_text().strip() != record["commit"]:
            raise ValueError("Qt base source commit differs from the distributed SDK")


def build(stage, output, dependencies, qt, launcher=None, source_cache=None, redist=None):
    stage, output, dependencies, qt = map(Path, (stage, output, dependencies, qt))
    stage, dependencies, qt = stage.resolve(), dependencies.resolve(), qt.resolve()
    launcher = (Path(launcher) if launcher else stage.parent/"ImageCompress.exe").resolve()
    lock = json.loads(LOCK.read_bytes())
    version = json.loads((ROOT/"plugin.json").read_bytes())["version"]
    name = f"ImageCompress-{version}-windows-x64-portable"
    output.mkdir(parents=True, exist_ok=True)
    result = output/(name+".zip")
    if result.exists():
        raise FileExistsError(result)
    if not launcher.is_file():
        raise FileNotFoundError("Build the ImageCompress launcher first: " + str(launcher))
    sources = dependencies/"portable-source-materials"
    collector = runpy.run_path(str(ROOT/"tools/portable-sources.py"))
    collector["prepare"](sources, source_cache)
    with tempfile.TemporaryDirectory(dir=output) as temp:
        work = Path(temp)
        app = work/name
        app.mkdir()
        native = runpy.run_path(str(ROOT/"tools/native-package.py"))["build"](stage, work/"native", dependencies)
        with zipfile.ZipFile(native) as archive:
            for item in archive.infolist():
                if item.filename not in {"plugin.json", "WinShunImageCompress.exe", "README.md", "PACKAGE-CONTENTS.json"}:
                    file = app/item.filename
                    file.parent.mkdir(parents=True, exist_ok=True)
                    file.write_bytes(archive.read(item))
        copy(launcher, app/"ImageCompress.exe")
        copy(ROOT/"PORTABLE.md", app/"README.md")
        copy(ROOT/"PORTABLE-THIRD-PARTY.md", app/"PORTABLE-THIRD-PARTY.md")
        if (ROOT/"PORTABLE-VALIDATION.md").is_file():
            copy(ROOT/"PORTABLE-VALIDATION.md", app/"PORTABLE-VALIDATION.md")
        copy(LOCK, app/"tools/portable-deps.lock.json")
        ui_font(dependencies/"portable-fonts", app)
        (app/"qt.conf").write_bytes(b"[Paths]\nPrefix=runtime\nLibraries=.\nPlugins=.\nQmlImports=qml\n")
        qt_runtime(qt, app/"runtime", app/"ImageCompressApp.dll", lock)
        compiler_runtime(dependencies, redist, app/"runtime", lock)
        qt_notices(sources, app/"third_party/qt", lock)
        for mode, script in (("install", "安装右键菜单.cmd"), ("uninstall", "卸载右键菜单.cmd")):
            action = "安装" if mode == "install" else "移除"
            content = (f'@echo off\r\nchcp 65001 >nul\r\n'
                       f'start "" /wait "%~dp0ImageCompress.exe" --{mode}-menu >nul 2>&1\r\n'
                       f'if errorlevel 1 (\r\n  echo 右键菜单{action}失败。\r\n'
                       f'  echo 请在命令行运行 ImageCompress.exe --{mode}-menu 查看详情。\r\n'
                       f') else (\r\n  echo 右键菜单已{action}。\r\n)\r\npause\r\n')
            (app/script).write_bytes(content.encode("utf8"))
        contents = {p.relative_to(app).as_posix(): digest(p) for p in sorted(app.rglob("*")) if p.is_file()}
        manifest = {"edition":"portable", "version":version, "qt_version":lock["qt_version"], "files":contents}
        (app/"PACKAGE-CONTENTS.json").write_text(json.dumps(manifest, indent=2, sort_keys=True)+"\n", encoding="utf8")
        pending = work/result.name
        total = 0
        with zipfile.ZipFile(pending, "w") as archive:
            for file in sorted(app.rglob("*")):
                if not file.is_file():
                    continue
                data = file.read_bytes()
                total += len(data)
                item = zipfile.ZipInfo(name+"/"+file.relative_to(app).as_posix(), (2026,1,1,0,0,0))
                item.create_system = 0
                archive.writestr(item, data, compress_type=zipfile.ZIP_DEFLATED, compresslevel=9)
        if os.name == "nt":
            pending.rename(result)
        else:
            os.link(pending, result)
    print(json.dumps({"package":str(result),"bytes":result.stat().st_size,"expanded_bytes":total,"sha256":digest(result)}))
    return result


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--stage", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--dependencies", type=Path, required=True)
    parser.add_argument("--qt-sdk", type=Path, required=True)
    parser.add_argument("--launcher", type=Path)
    parser.add_argument("--source-cache", type=Path)
    parser.add_argument("--redist", type=Path)
    args = parser.parse_args()
    build(args.stage, args.output, args.dependencies, args.qt_sdk, args.launcher, args.source_cache, args.redist)
