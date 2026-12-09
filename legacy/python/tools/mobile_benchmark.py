"""Reproduce the two original phone-image checks with benchmarks/run.py."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import urllib.request

ROOT = Path(__file__).resolve().parents[1]
SAMPLES = (
    ("iphone13-mpo", "Apple_IPhone_2024.jpg", "2/2c", "a8a4058ca272dc40e802b8d5e102c643f0aa0cbb941db0ebdb0cbddca30bcafa"),
    ("iphone5s-jpeg", "Cheonmasan_Station_20131130_111426.jpg", "1/17", "a424dfc8c3b0debc4ecbd114addda93bceb90a8ae7c39df0dd31a19148341ead"),
)


def run(cache, fetch, output):
    rows = []
    for name, filename, prefix, sha in SAMPLES:
        source = cache/"originals"/filename
        url = f"https://upload.wikimedia.org/wikipedia/commons/{prefix}/{filename}"
        if not source.exists() and fetch:
            source.parent.mkdir(parents=True,exist_ok=True)
            with urllib.request.urlopen(url,timeout=45) as response:
                data = response.read()
            if hashlib.sha256(data).hexdigest() != sha:
                raise ValueError("源图哈希不一致")
            source.write_bytes(data)
        if hashlib.sha256(source.read_bytes()).hexdigest() != sha:
            raise ValueError(str(source))
        sample = {"id":name, "path":str(source), "category":"phone", "features":["photo"],
                  "sha256":sha, "rois":[[.35,.35,.6,.6]]}
        for method in ("old-lossy","smart","lossless"):
            payload = {"sample":sample, "method":method, "repeat":0,
                       "directory":str(cache/"mobile"/name/method)}
            raw = subprocess.check_output([sys.executable,"-X","utf8","-B",str(ROOT/"benchmarks/run.py"),
                                          "--worker",json.dumps(payload)],timeout=240)
            row = json.loads(raw)
            row.update(source_url="https://commons.wikimedia.org/wiki/File:"+filename,source_license="CC0-1.0")
            rows.append(row)
    output.write_text(json.dumps(rows,ensure_ascii=False,indent=2),encoding="utf-8")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output",type=Path)
    parser.add_argument("--fetch",action="store_true")
    args = parser.parse_args()
    run(Path(os.environ.get("WINSHUN_BENCH_CACHE",Path.home()/".codex/tmp/winshun-smart-benchmark-cache")),
        args.fetch,args.output)
