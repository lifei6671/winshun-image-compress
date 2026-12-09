"""Build a deterministic Windows x64 WinShun package from verified wheels and native tools."""
import argparse
import base64
import csv
import hashlib
import io
import json
from pathlib import Path
import platform
import re
import subprocess
import sys
import tempfile
import zipfile

ROOT = Path(__file__).resolve().parents[1]
MIB = 1024 * 1024
MAX_PACKAGE, MAX_UNPACKED, MAX_FILE = 64 * MIB, 256 * MIB, 64 * MIB
CONTENTS = "PACKAGE-CONTENTS.json"


def sha256(data):
    return hashlib.sha256(data).hexdigest()


def locked_wheels(wheelhouse):
    names = {}
    for line in (ROOT / "requirements-win-x64.lock").read_text(encoding="utf-8").splitlines():
        if not line.strip() or line.startswith("#"):
            continue
        match = re.fullmatch(r"([\w.-]+)==(\S+)\s+--hash=sha256:([a-f0-9]{64})", line)
        if not match:
            raise ValueError(f"不支持的依赖锁条目：{line}")
        package, version, digest = match.groups()
        prefix = package.replace("-", "_").lower() + "-" + version + "-"
        matches = [p for p in wheelhouse.glob("*.whl") if p.name.lower().startswith(prefix)]
        verified = []
        for wheel in matches:
            with wheel.open("rb") as stream:
                if hashlib.file_digest(stream, "sha256").hexdigest() == digest:
                    verified.append(wheel)
        if len(verified) != 1:
            raise ValueError(f"找不到唯一且哈希匹配的 wheel：{package} {version}")
        names[verified[0]] = digest
    return names


def runtime_member(name, config):
    parts = name.split("/")
    if parts[0].endswith(".data"):
        # wheels install purelib and platlib at site-packages root (notably libheif's DLLs).
        if len(parts) < 3 or parts[1] not in ("platlib", "purelib"):
            raise ValueError(f"未声明的 wheel 安装布局：{name}")
        return "/".join(parts[2:])
    if parts[0].endswith(".dist-info"):
        return None if parts[-1] in ("RECORD", "entry_points.txt") else name
    if parts[0] == "shiboken6":
        return name if name.removeprefix("shiboken6/") in config["shiboken6"] + config["vc_runtime"] else None
    if parts[0] != "PySide6":
        return name
    local = name.removeprefix("PySide6/")
    if local in config["pyside6"] + config["vc_runtime"]:
        return name
    if local.startswith("support/") and local.endswith(".py"):
        return name
    if local.startswith("qml/"):
        folder, _, filename = local[4:].rpartition("/")
        if folder in config["qml_modules"] and (filename == "qmldir" or filename.endswith((".qml", ".dll", ".js"))):
            return name
    return None


def check_sizes(compressed, expanded, largest):
    for value, maximum, title in ((compressed, MAX_PACKAGE, "压缩包"), (expanded, MAX_UNPACKED, "解压总量"),
                                  (largest, MAX_FILE, "单文件")):
        if value > maximum:
            raise ValueError(f"{title}超出 Win顺 限额：{value:,} > {maximum:,} 字节")


def write_archive(path, wheels, config):
    native = json.loads((ROOT / "tools/native-lock.json").read_text(encoding="utf-8"))["files"]
    paths = set(config["application"]) | set(native)
    paths.update(p.relative_to(ROOT).as_posix() for p in (ROOT / "third_party/licenses").rglob("*") if p.is_file())
    hashes = {}
    expanded = largest = 0
    with zipfile.ZipFile(path, "w") as bundle:
        def add(name, data):
            nonlocal expanded, largest
            if name in hashes:
                raise ValueError(f"重复的包文件：{name}")
            expanded += len(data)
            largest = max(largest, len(data))
            check_sizes(0, expanded, largest)
            digest = hashlib.sha256(data).digest()
            info = zipfile.ZipInfo(name, (2026, 1, 1, 0, 0, 0))
            info.create_system = 0
            bundle.writestr(info, data, compress_type=zipfile.ZIP_DEFLATED, compresslevel=9)
            hashes[name] = digest.hex()
            return "sha256=" + base64.urlsafe_b64encode(digest).decode().rstrip("=")

        for name in sorted(paths):
            data = (ROOT / name).read_bytes()
            if name in native and sha256(data) != native[name]:
                raise ValueError(f"编码器或对应源文件校验失败：{name}")
            add(name, data)
        for wheel in sorted(wheels):
            rows = []
            with zipfile.ZipFile(wheel) as archive:
                record, = [n for n in archive.namelist() if n.endswith(".dist-info/RECORD")]
                for item in sorted(archive.infolist(), key=lambda i: i.filename):
                    if item.is_dir():
                        continue
                    target = runtime_member(item.filename, config)
                    if target:
                        data = archive.read(item)
                        rows.append((target, add("vendor/" + target, data), len(data)))
            # RECORD now lists exactly the redistributed subset using installed, relative wheel paths.
            rows.append((record, "", ""))
            contents = io.StringIO(newline="")
            csv.writer(contents, lineterminator="\n").writerows(sorted(rows))
            add("vendor/" + record, contents.getvalue().encode())
        required = {"vendor/PySide6/" + name for name in config["pyside6"]}
        required.update("vendor/PySide6/qml/" + module + "/qmldir" for module in config["qml_modules"])
        required.update("vendor/shiboken6/" + name for name in config["shiboken6"])
        if missing := required.difference(hashes):
            raise ValueError("锁定 wheel 中缺少运行文件：" + ", ".join(sorted(missing)))
        manifest = {"wheels": {p.name: d for p, d in sorted(wheels.items())}, "files": hashes}
        add(CONTENTS, (json.dumps(manifest, sort_keys=True, indent=2) + "\n").encode())
    check_sizes(path.stat().st_size, expanded, largest)
    return expanded, largest


def build(output, wheelhouse=None):
    if sys.version_info[:2] != (3, 14) or sys.platform != "win32" or platform.machine().lower() != "amd64":
        raise SystemExit("请用 Windows x64 CPython 3.14 构建")
    config = json.loads((ROOT / "tools/runtime-files.json").read_text(encoding="utf-8"))
    manifest = json.loads((ROOT / "plugin.json").read_text(encoding="utf-8"))
    output.mkdir(parents=True, exist_ok=True)
    final = output / f"{manifest['id']}-{manifest['version']}.wsplugin"
    if final.exists():
        raise FileExistsError(f"目标包已存在：{final}")
    with tempfile.TemporaryDirectory(dir=output) as scratch:
        work = Path(scratch)
        if wheelhouse is None:
            wheelhouse = work / "wheels"
            subprocess.run([sys.executable, "-m", "pip", "download", "--disable-pip-version-check", "--no-deps",
                            "--only-binary=:all:", "--require-hashes", "-r", str(ROOT / "requirements-win-x64.lock"),
                            "--dest", str(wheelhouse)], check=True)
        wheels = locked_wheels(wheelhouse)
        package = work / "package.partial"
        expanded, largest = write_archive(package, wheels, config)
        # Windows rename is atomic and fails if another builder has already published this name.
        package.rename(final)
    print(f"压缩 {final.stat().st_size:,} 字节，展开 {expanded:,} 字节，最大单文件 {largest:,} 字节")
    return final


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    parser.add_argument("--wheelhouse", type=Path)
    args = parser.parse_args()
    print(build(args.output, args.wheelhouse))

