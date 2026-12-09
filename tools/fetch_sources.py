"""Prepare the separately downloadable source archives for the Windows runtime."""

import argparse
import hashlib
import json
from pathlib import Path
import re
import shutil
import tempfile
from urllib.request import urlopen


ROOT = Path(__file__).resolve().parents[1]
LOCK = ROOT / "tools/dependency-sources.json"
MANIFEST = "sources-manifest.json"


def _inventory():
    data = json.loads(LOCK.read_bytes())
    wheels = {}
    for line in (ROOT / "requirements-win-x64.lock").read_text().splitlines():
        match = re.fullmatch(r"([\w-]+)==(\S+) --hash=sha256:([0-9a-f]{64})", line)
        if not match:
            raise ValueError(f"Unsupported wheel lock entry: {line}")
        name, version, digest = match.groups()
        wheels[name] = (version, digest)
    if wheels != {name: (item["version"], item["sha256"]) for name, item in data["wheels"].items()}:
        raise ValueError("Wheel lock changed. Update the corresponding source inventory.")
    native = json.loads((ROOT / "tools/native-lock.json").read_bytes())["upstream"]
    if {name: (item[0], item[2]) for name, item in native.items()} != {
        name: (item["version"], item["upstream_sha256"]) for name, item in data["native"].items()
    }:
        raise ValueError("Native lock changed. Update the corresponding source inventory.")
    used = {name for group in ("wheels", "native") for item in data[group].values() for name in item["source_archives"]}
    archives = data["archives"]
    if used != set(archives) or any(not re.fullmatch(r"[A-Za-z0-9_+][A-Za-z0-9_.+-]*", n) for n in archives):
        raise ValueError("Invalid or unreferenced source archive names")
    return archives


def _verify_file(path, record):
    if path.is_symlink() or not path.is_file() or path.stat().st_size != record["bytes"]:
        raise ValueError(f"Missing or incorrect source archive: {path.name}")
    with path.open("rb") as stream:
        if hashlib.file_digest(stream, "sha256").hexdigest() != record["sha256"]:
            raise ValueError(f"Source archive SHA-256 mismatch: {path.name}")


def verify_sources(directory: Path) -> None:
    """Check the exact release attachment set and contents without using the network."""
    directory = Path(directory)
    archives = _inventory()
    expected = set(archives) | {MANIFEST}
    if not directory.is_dir() or {p.name for p in directory.iterdir()} != expected:
        raise ValueError("Source release directory does not match the locked attachment set")
    manifest = directory / MANIFEST
    if manifest.is_symlink() or not manifest.is_file() or manifest.read_bytes() != LOCK.read_bytes():
        raise ValueError("Source release manifest differs from the repository lock")
    for name, record in archives.items():
        _verify_file(directory / name, record)


def _fetch(target, record, cache):
    local = [ROOT / record["repository_file"]] if "repository_file" in record else []
    if cache:
        local.append(cache / target.name)
    with tempfile.TemporaryDirectory(dir=target.parent) as scratch:
        candidate = Path(scratch) / target.name
        for path in local:
            if path.exists():
                shutil.copyfile(path, candidate)
                _verify_file(candidate, record)
                candidate.replace(target)
                return
        errors = []
        for url in record["urls"]:
            try:
                with urlopen(url, timeout=60) as source, candidate.open("wb") as dest:
                    shutil.copyfileobj(source, dest, 1024 * 1024)
                _verify_file(candidate, record)
                candidate.replace(target)
                return
            except (OSError, ValueError) as error:
                errors.append(f"{url}: {error}")
        raise ValueError(f"Could not verify {target.name}\n" + "\n".join(errors))


def prepare(directory: Path, cache=None):
    archives = _inventory()
    directory.mkdir(parents=True, exist_ok=True)
    extra = {p.name for p in directory.iterdir()} - set(archives) - {MANIFEST}
    if extra:
        raise ValueError(f"Unexpected files in source release directory: {sorted(extra)}")
    manifest = directory / MANIFEST
    if manifest.is_symlink() or (manifest.exists() and manifest.read_bytes() != LOCK.read_bytes()):
        raise ValueError("Existing release manifest differs. Choose a new output directory.")
    for name, record in archives.items():
        target = directory / name
        if target.exists():
            _verify_file(target, record)
        else:
            _fetch(target, record, cache)
        print(f"Verified {name}", flush=True)
    if not manifest.exists():
        with tempfile.TemporaryDirectory(dir=directory) as scratch:
            pending = Path(scratch) / MANIFEST
            shutil.copyfile(LOCK, pending)
            pending.replace(manifest)
    verify_sources(directory)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--cache", type=Path, help="Read already downloaded archives by their locked names")
    parser.add_argument("--verify-only", action="store_true")
    args = parser.parse_args()
    if args.verify_only:
        verify_sources(args.output)
    else:
        prepare(args.output, args.cache)
