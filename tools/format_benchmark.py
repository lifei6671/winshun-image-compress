"""Explicit WebP and AVIF conversions on public corpus samples, with the same external evaluator."""
import json
from pathlib import Path
import sys
import time

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT/"benchmarks"))
import run
from benchmark_metrics import evaluate


def main():
    samples = json.loads((run.HERE/"samples.json").read_text(encoding="utf-8"))
    base = run.CACHE/"format-supplement"
    rows = []
    for sample in samples:
        if sample["id"] not in ("portrait","transparent-icon","code-screenshot"):
            continue
        source = Path(sample["path"])
        assert run.sha(source) == sample["sha256"]
        for target in ("webp","avif"):
            for old in (True,False):
                mode = "lossy" if old else "smart"
                engine = run.load_engine(old=old)
                folder = base/sample["id"]/target/mode
                folder.mkdir(parents=True,exist_ok=True)
                start = time.perf_counter()
                row = dict(sample=sample["id"], source_sha256=sample["sha256"], target=target,
                           mode=mode, input_bytes=source.stat().st_size)
                try:
                    result = engine.process_file(source,engine.Options(mode,target,80,str(folder)))
                    row.update(output_bytes=result.after, output_sha256=run.sha(result.output),
                               api_s=time.perf_counter()-start, metrics=getattr(result,"metrics",None))
                    evidence = evaluate(source,Path(result.output),sample,run.TOOLS,folder)
                    for key in ("ssimulacra2_min","ssimulacra2_roi_min","alpha_mae","visual_size_equal","warnings"):
                        row[key] = evidence.get(key)
                except (ValueError, OSError) as exc:
                    row.update(error=str(exc),api_s=time.perf_counter()-start)
                rows.append(row)
    out = run.HERE/"results/format-supplement.json"
    out.write_text(json.dumps(rows,ensure_ascii=False,indent=2),encoding="utf-8")
    print(out)


if __name__ == "__main__":
    main()
