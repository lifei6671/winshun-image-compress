"""Assemble the native WinShun ZIP. All runtime files are local and explicitly accounted for."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import tempfile
import zipfile

ROOT = Path(__file__).resolve().parents[1]
MIB = 1024 * 1024


def build(stage, output, dependencies):
    app = json.loads((ROOT / "plugin.json").read_bytes())
    lock = json.loads((ROOT / "tools/native-deps.lock.json").read_bytes())
    cli = json.loads((ROOT / "tools/native-lock.json").read_bytes())["files"]
    exe = "WinShunImageCompress.exe"
    if app["runtime"]["program"] != exe:
        raise ValueError("Native manifest entry does not match the launcher")
    hashes = dict(cli)
    files = {name: ROOT/name for name in cli}
    for name in ("plugin.json", "README.md", "ENGINE.md", "RELEASE.md", "NATIVE-MIGRATION.md", "CHANGELOG.md",
                 "LICENSE", "THIRD-PARTY.md", "COPYRIGHT-libimagequant",
                 "LICENSE-WinShun-SDK.txt",
                 "assets/image-compress-v2.ico", "assets/image-compress.png", "ui/Main.qml", "ui/Settings.qml", "ui/WindowChrome.qml", "ui/AppButton.qml", "ui/AppFieldSurface.qml",
                 "ui/UiTheme.qml", "ui/AppComboBox.qml", "ui/AppCheckIndicator.qml", "ui/AppScrollBar.qml", "ui/AppToolTip.qml", "ui/ImageViewer.qml"):
        files[name] = ROOT/name
    for name in (exe, "ImageCompressApp.dll", *lock["heif_runtime"]):
        files[name] = stage/name
    hashes.update(lock["heif_runtime"])
    if {p.name for p in stage.iterdir() if p.suffix.lower() in (".dll", ".exe", ".pyd")} != {
            exe, "ImageCompressApp.dll", *lock["heif_runtime"]}:
        raise ValueError("Native install stage has unexpected or missing runtime binaries")
    for name in ("tools/native-deps.lock.json", "tools/native-lock.json", "tools/dependency-sources.json"):
        files[name] = ROOT/name
    for name in ("GCC-exception-3.1.txt", "LGPL-3.0.txt", "winpthreads-COPYING.txt"):
        files["third_party/licenses/" + name] = ROOT/"third_party/licenses"/name
    for name in ("LICENSES_bundled.txt", "LICENSE.txt"):
        files["third_party/heif/" + name] = dependencies/"native-deps/heif/licenses"/name
    prefix = dependencies/"vcpkg/installed"/lock["vcpkg"]["triplet"]
    library_ports = ("aom", "libavif", "libwebp", "giflib", "tiff", "zlib", "lcms", "libjpeg-turbo",
                     "liblzma", "libyuv", "nu-book-zxing-cpp")
    for port in library_ports:
        base = prefix/"share"/port
        for name in ("copyright", "vcpkg.spdx.json"):
            files[f"third_party/vcpkg/{port}/{name}"] = base/name
    output.mkdir(parents=True, exist_ok=True)
    name = app["id"] + "-" + app["version"] + ".wsplugin"
    result = output/name
    if result.exists():
        raise FileExistsError(result)
    with tempfile.TemporaryDirectory(dir=output) as temp:
        pending = Path(temp)/name
        contents = {}
        total = 0
        with zipfile.ZipFile(pending, "w") as archive:
            def write(path, data):
                nonlocal total
                total += len(data)
                if len(data) > 64*MIB or total > 256*MIB:
                    raise ValueError(f"Unpacked store limit exceeded: {path}")
                item = zipfile.ZipInfo(path, (2026,1,1,0,0,0))
                item.create_system = 0
                archive.writestr(item, data, compress_type=zipfile.ZIP_DEFLATED, compresslevel=9)
            for name, path in sorted(files.items()):
                data = path.read_bytes()
                actual = hashlib.sha256(data).hexdigest()
                if name in hashes and hashes[name] != actual:
                    raise ValueError(f"Locked dependency changed: {name}")
                contents[name] = actual
                write(name, data)
            write("PACKAGE-CONTENTS.json", (json.dumps({"files":contents}, indent=2, sort_keys=True)+"\n").encode())
        if pending.stat().st_size > 64*MIB:
            raise ValueError("Compressed store limit exceeded")
        if os.name == "nt":
            pending.rename(result)
        else:
            os.link(pending, result)
    print(f"{result}: {result.stat().st_size:,} bytes, expanded {total:,} bytes")
    return result


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--stage", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--dependencies", type=Path, required=True)
    args = parser.parse_args()
    build(args.stage, args.output, args.dependencies)
