"""Actual sequential shared-process batch throughput, with quality scoring outside timer."""
import argparse
import json
import subprocess
import sys
import time
from pathlib import Path
import run


def main():
    p=argparse.ArgumentParser();p.add_argument('--run-id',required=True)
    p.add_argument('--method',choices=['old-lossy','old-lossless','smart','high','extreme','lossless'],required=True)
    p.add_argument('--samples',default='landscape-jpeg95,portrait-jpeg95,code-screenshot,transparent-icon,gradient')
    p.add_argument('--repeat',type=int,default=3);args=p.parse_args()
    if not run.re.fullmatch('[A-Za-z0-9_-]+',args.run_id):p.error('invalid run-id')
    wanted=set(args.samples.split(','));samples=[s for s in json.loads((run.HERE/'samples.json').read_text(encoding='utf-8')) if s['id'] in wanted]
    if not samples:p.error('no matching samples')
    old=args.method.startswith('old-');engine=run.load_engine(old);mode=args.method.removeprefix('old-')
    fingerprint={f.name:run.sha(f) for f in sorted(run.PLUGIN.glob('image_*.py'))}
    job=run.MemoryJob();destination=run.CACHE/'runs'/args.run_id;destination.mkdir(parents=True,exist_ok=True)
    rows=[]
    for repeat in range(args.repeat):
        start=time.perf_counter();items=[]
        for sample in samples:
            if not old and fingerprint!={f.name:run.sha(f) for f in sorted(run.PLUGIN.glob('image_*.py'))}:raise RuntimeError('Engine changed during batch')
            source=Path(sample['path']);output=destination/args.method/str(repeat)/sample['id'];output.mkdir(parents=True,exist_ok=True)
            try:
                result=engine.process_file(source,engine.Options(mode,'auto',80,str(output)))
                items.append({'sample_id':sample['id'],'output_bytes':Path(result.output).stat().st_size,'output_sha256':run.sha(result.output),
                              'metrics':getattr(result,'metrics',None),'source_unchanged':run.sha(source)==sample['sha256']})
            except Exception as exc:items.append({'sample_id':sample['id'],'error':type(exc).__name__+': '+str(exc)})
        elapsed=time.perf_counter()-start;ok=sum('error' not in r for r in items)
        rows.append({'repeat':repeat,'wall_s':elapsed,'completed':ok,'files_per_s':ok/elapsed,'items':items})
    answer={'method':args.method,'engine_sha256':run.sha(run.BASELINE if old else run.PLUGIN/'image_engine.py'),
            'helpers':fingerprint,'sample_manifest_sha256':run.sha(run.HERE/'samples.json'),'rows':rows,
            'batch_wall_p50_s':run.percentile([r['wall_s'] for r in rows],.5),'batch_wall_p95_s':run.percentile([r['wall_s'] for r in rows],.95),
            'parent_peak_workingset_mib':run.peak_memory(),'tree_peak_commit_mib':job.peak(),'memory_job_error':job.error}
    path=destination/(args.method+'-batch.json');path.write_text(json.dumps(answer,ensure_ascii=False,indent=2),encoding='utf-8');print(path)


if __name__=='__main__':main()
