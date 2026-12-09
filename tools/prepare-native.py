"""Build-time only: resolve hash-locked Qt SDK archives and native HEIF/quantization inputs."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import shutil
import subprocess
import tarfile
import tempfile
from urllib.request import urlopen
import zipfile

ROOT = Path(__file__).resolve().parents[1]
LOCK = json.loads((ROOT / "tools/native-deps.lock.json").read_bytes())


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def fetch(cache, record):
    path = cache / record["file"]
    if path.exists():
        if digest(path) != record["sha256"]:
            raise ValueError(f"Build cache hash mismatch: {path}")
        return path
    with tempfile.TemporaryDirectory(dir=cache) as scratch:
        temp = Path(scratch)/path.name
        with urlopen(record["url"], timeout=120) as source, temp.open("wb") as dest:
            shutil.copyfileobj(source, dest, 1024*1024)
        if digest(temp) != record["sha256"]:
            raise ValueError(f"Downloaded file hash mismatch: {path.name}")
        temp.rename(path)
    return path


def qt_sdk(cache, cmake=None):
    qt = cache/"qt"
    qt.mkdir(exist_ok=True)
    for record in LOCK["qt"]:
        archive = fetch(cache, record)
        stamp = qt/(".extracted-" + record["sha256"])
        if not stamp.is_file():
            extractor = cmake or shutil.which("cmake")
            if not extractor:
                raise ValueError("Qt SDK extraction requires CMake; use build-native.ps1 or pass --cmake")
            # Windows Server 2022's system tar lacks the SDK's 7z/LZMA codec.
            subprocess.run([str(extractor), "-E", "tar", "xf", str(archive)], cwd=qt, check=True)
            stamp.touch()


def write_changed(path, data):
    if isinstance(data, str):
        data = data.encode("utf-8")
    if not path.exists() or path.read_bytes() != data:
        path.write_bytes(data)
        return True
    return False


def c_sources(archive, prefix, output, suffixes):
    output.mkdir(parents=True, exist_ok=True)
    with tarfile.open(archive) as src:
        for entry in src:
            if not entry.isfile() or not entry.name.startswith(prefix):
                continue
            name = entry.name.removeprefix(prefix)
            if "/" not in name and name.endswith(suffixes):
                write_changed(output/name, src.extractfile(entry).read())


def prepare(cache, with_qt=False, cmake=None):
    cache.mkdir(parents=True, exist_ok=True)
    if with_qt:
        qt_sdk(cache, cmake)
    deps = cache/"native-deps"
    quant_rel = "third_party/sources/imagequant-1.1.6.tar.gz"
    native = json.loads((ROOT/"tools/native-lock.json").read_bytes())["files"]
    if digest(ROOT/quant_rel) != native[quant_rel]:
        raise ValueError("imagequant source hash mismatch")
    c_sources(ROOT/quant_rel, "imagequant-1.1.6/libimagequant/", deps/"imagequant", (".h", ".c"))

    heif = deps/"heif"
    headers = heif/"include/libheif"
    c_sources(fetch(cache, LOCK["heif_headers"]), "libheif-1.23.7/libheif/api/libheif/", headers, (".h", ".h.in"))
    version = (headers/"heif_version.h.in").read_text(encoding="utf-8")
    for key, value in (("MAJOR","1"), ("MINOR","23"), ("PATCH","7")):
        version = version.replace("@PROJECT_VERSION_" + key + "@", value)
    write_changed(headers/"heif_version.h", version.replace("@PLUGIN_DIRECTORY@", ""))
    bins = heif/"bin"
    bins.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(fetch(cache, LOCK["heif_dlls"])) as wheel:
        licenses = heif/"licenses"
        licenses.mkdir(exist_ok=True)
        for item in wheel.infolist():
            if ".dist-info/licenses/" in item.filename and not item.is_dir():
                write_changed(licenses/Path(item.filename).name, wheel.read(item))
            if ".data/platlib/" in item.filename and item.filename.lower().endswith(".dll"):
                write_changed(bins/Path(item.filename).name, wheel.read(item))
    actual = {entry.name: digest(entry) for entry in bins.glob("*.dll")}
    if actual != LOCK["heif_runtime"]:
        raise ValueError("Prepared native HEIF runtime differs from locked DLL set")
    dll, = bins.glob("libheif-*.dll")
    lib = heif/"lib"
    lib.mkdir(exist_ok=True)
    exports = subprocess.check_output(["dumpbin", "/nologo", "/exports", str(dll)], text=True, errors="replace")
    symbols = re.findall(r"^\s*\d+\s+[A-F\d]+\s+[A-F\d]{8,16}\s+(heif_\w+)\s*$", exports, flags=re.M|re.I)
    if "heif_context_alloc" not in symbols or "heif_context_get_encoder_for_format" not in symbols:
        raise ValueError("No expected HEIF exports in verified DLL")
    definition = lib/"heif.def"
    changed = write_changed(definition, "LIBRARY " + dll.name + "\nEXPORTS\n" + "\n".join(symbols) + "\n")
    if not changed and (lib/"heif.lib").exists():
        return
    subprocess.run(["lib", "/nologo", "/machine:x64", "/Brepro", "/def:"+str(definition),
                    "/out:"+str(lib/"heif.lib")], check=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("cache", type=Path)
    parser.add_argument("--qt", action="store_true")
    parser.add_argument("--cmake", type=Path, help="CMake executable used to extract the Qt SDK")
    args = parser.parse_args()
    prepare(args.cache.resolve(), args.qt, args.cmake)
