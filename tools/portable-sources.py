"""Collect the exact Qt sources used by the portable runtime, separately from plugin sources."""
import argparse
import hashlib
import json
from pathlib import Path
import shutil
import tempfile
from urllib.request import urlopen

ROOT = Path(__file__).resolve().parents[1]
LOCK = ROOT / "tools/portable-deps.lock.json"
MANIFEST = "portable-sources-manifest.json"


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def verify_file(path, record):
    if path.is_symlink() or not path.is_file() or path.stat().st_size != record["bytes"] or digest(path) != record["sha256"]:
        raise ValueError("Missing or changed Qt source: " + path.name)


def verify_sources(directory):
    directory = Path(directory)
    records = json.loads(LOCK.read_bytes())["sources"]
    if not directory.is_dir() or {p.name for p in directory.iterdir()} != set(records) | {MANIFEST}:
        raise ValueError("Portable source attachments do not match their lock")
    if (directory/MANIFEST).is_symlink() or (directory/MANIFEST).read_bytes() != LOCK.read_bytes():
        raise ValueError("Portable source manifest differs from the repository")
    for name, record in records.items():
        verify_file(directory/name, record)


def prepare(directory, cache=None):
    directory = Path(directory)
    cache = Path(cache) if cache else None
    records = json.loads(LOCK.read_bytes())["sources"]
    directory.mkdir(parents=True, exist_ok=True)
    if {p.name for p in directory.iterdir()} - set(records) - {MANIFEST}:
        raise ValueError("Unexpected files in portable source directory")
    manifest = directory/MANIFEST
    if manifest.exists() and manifest.read_bytes() != LOCK.read_bytes():
        raise ValueError("Choose a fresh portable source output directory")
    for name, record in records.items():
        target = directory/name
        if target.exists():
            verify_file(target, record)
            continue
        with tempfile.TemporaryDirectory(dir=directory) as temp:
            pending = Path(temp)/name
            if cache and (cache/name).is_file():
                shutil.copyfile(cache/name, pending)
            else:
                errors = []
                for url in record["urls"]:
                    try:
                        with urlopen(url, timeout=60) as source, pending.open("wb") as output:
                            shutil.copyfileobj(source, output, 1024*1024)
                        verify_file(pending, record)
                        break
                    except (OSError, ValueError) as error:
                        errors.append(str(error))
                else:
                    raise ValueError("Cannot obtain " + name + ": " + "; ".join(errors))
            verify_file(pending, record)
            pending.rename(target)
        print("Verified", name, flush=True)
    if not manifest.exists():
        with manifest.open("xb") as output:
            output.write(LOCK.read_bytes())
    verify_sources(directory)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--cache", type=Path)
    parser.add_argument("--verify-only", action="store_true")
    args = parser.parse_args()
    verify_sources(args.output) if args.verify_only else prepare(args.output, args.cache)
