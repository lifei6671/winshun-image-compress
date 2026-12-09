"""Isolated-process image benchmark. Never uploads data; never overwrites source files."""
from pathlib import Path
import argparse
import ctypes
from ctypes import wintypes
import hashlib
import importlib.util
import importlib.metadata
import json
import os
import platform
import re
import statistics
import subprocess
import sys
import time

HERE=Path(__file__).resolve().parent
PLUGIN=HERE.parent
CACHE=Path(os.environ.get('WINSHUN_BENCH_CACHE',Path.home()/'.codex/tmp/winshun-smart-benchmark-cache'))
sys.path[:0]=[str(PLUGIN),str(PLUGIN/'vendor'),str(CACHE/'metrics_vendor')]
BASELINE=HERE/'baseline/image_engine.py'
CODEC=Path.home()/'.codex/tmp/winshun-smart-codec-review'
TOOLS={'ssimulacra2':PLUGIN/'bin/ssimulacra2/ssimulacra2.exe',
       'butteraugli':CODEC/'x64-windows-static/bin/butteraugli_main.exe',
       'mozjpeg':PLUGIN/'bin/mozjpeg/cjpeg.exe',
       'oxipng':PLUGIN/'bin/oxipng/oxipng.exe'}
TOOLS={name:Path(os.environ.get('WINSHUN_BENCH_'+name.upper(),path)) for name,path in TOOLS.items()}
METHODS=('old-lossy','old-jpeg','old-lossless','smart','high','extreme','lossless','smart-jpg','jpeg',
         'pillow-png','pillow-jpeg90','pillow-webp80','mozjpeg90','oxipng2')
QUALITY_FIELDS=('pixels_exact','precision_equal','frame_count_equal','source_frames','output_frames','timing_equal',
                'visual_size_equal','alpha_mae','psnr_db','max_abs_error','p99_abs_error','ssim_rgb_min','ssim_tile_min',
                'ssimulacra2_min','ssimulacra2_roi_min','butteraugli_max','warnings')


def sha(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()


def peak_memory(handle=None):
    class Counters(ctypes.Structure):
        _fields_=[('cb',wintypes.DWORD),('PageFaultCount',wintypes.DWORD)]+[(name,ctypes.c_size_t) for name in
            ('PeakWorkingSetSize','WorkingSetSize','QuotaPeakPagedPoolUsage','QuotaPagedPoolUsage',
             'QuotaPeakNonPagedPoolUsage','QuotaNonPagedPoolUsage','PagefileUsage','PeakPagefileUsage','PrivateUsage')]
    api=ctypes.WinDLL('psapi',use_last_error=True)
    api.GetProcessMemoryInfo.argtypes=(wintypes.HANDLE,ctypes.POINTER(Counters),wintypes.DWORD)
    api.GetProcessMemoryInfo.restype=wintypes.BOOL
    if handle is None:
        kernel=ctypes.WinDLL('kernel32');kernel.GetCurrentProcess.restype=wintypes.HANDLE
        handle=kernel.GetCurrentProcess()
    data=Counters();data.cb=ctypes.sizeof(data)
    return data.PeakWorkingSetSize/1048576 if api.GetProcessMemoryInfo(handle,ctypes.byref(data),data.cb) else None


class MemoryJob:
    """Windows Job peak committed memory, including recursively spawned encoder tasks."""
    def __init__(self):
        self.kernel=ctypes.WinDLL('kernel32',use_last_error=True)
        self.kernel.CreateJobObjectW.argtypes=(ctypes.c_void_p,wintypes.LPCWSTR)
        self.kernel.CreateJobObjectW.restype=wintypes.HANDLE
        self.kernel.GetCurrentProcess.restype=wintypes.HANDLE
        self.kernel.AssignProcessToJobObject.argtypes=(wintypes.HANDLE,wintypes.HANDLE)
        self.kernel.QueryInformationJobObject.argtypes=(wintypes.HANDLE,ctypes.c_int,ctypes.c_void_p,wintypes.DWORD,ctypes.c_void_p)
        self.kernel.CloseHandle.argtypes=(wintypes.HANDLE,)
        self.handle=self.kernel.CreateJobObjectW(None,None)
        self.error=None
        if not self.handle or not self.kernel.AssignProcessToJobObject(self.handle,self.kernel.GetCurrentProcess()):
            self.error=ctypes.get_last_error()
    def peak(self):
        if self.error is not None:return None
        # JOBOBJECT_EXTENDED_LIMIT_INFORMATION layout on Windows x64 (144 bytes).
        data=ctypes.create_string_buffer(144)
        if not self.kernel.QueryInformationJobObject(self.handle,9,data,len(data),None):
            self.error=ctypes.get_last_error();return None
        return ctypes.c_size_t.from_buffer(data,136).value/1048576


def load_engine(old=False):
    path=BASELINE if old else PLUGIN/'image_engine.py'
    spec=importlib.util.spec_from_file_location('bench_engine',path)
    module=importlib.util.module_from_spec(spec);sys.modules[spec.name]=module;spec.loader.exec_module(module)
    module.ROOT=PLUGIN
    return module


def direct(method,source,directory):
    from PIL import Image,ImageOps
    if method=='oxipng2':
        if source.suffix.lower()!='.png':raise ValueError('comparator only accepts PNG')
        output=directory/'output.png'
        subprocess.run([str(TOOLS['oxipng']),'-o','2','--out',str(output),str(source)],capture_output=True,check=True,timeout=60,
            creationflags=getattr(subprocess,'CREATE_NO_WINDOW',0))
        return output
    with Image.open(source) as original:
        if getattr(original,'n_frames',1)!=1:raise ValueError('single-frame comparator')
        image=ImageOps.exif_transpose(original)
        if method=='pillow-png':
            output=directory/'output.png';image.save(output,optimize=True)
        elif method=='pillow-webp80':
            output=directory/'output.webp';image.save(output,quality=80,method=6)
        else:
            rgba=image.convert('RGBA');image=Image.new('RGB',image.size,'white');image.paste(rgba,mask=rgba.getchannel('A'))
            output=directory/'output.jpg'
            if method=='pillow-jpeg90':image.save(output,quality=90,subsampling=0,optimize=True,progressive=True)
            elif method=='mozjpeg90':
                from io import BytesIO
                ppm=BytesIO();image.save(ppm,'PPM')
                subprocess.run([str(TOOLS['mozjpeg']),'-quality','90','-sample','1x1','-optimize','-progressive','-outfile',str(output)],
                    input=ppm.getvalue(),capture_output=True,check=True,timeout=60,creationflags=getattr(subprocess,'CREATE_NO_WINDOW',0))
            else:raise ValueError('unknown direct method')
        return output


def worker(payload):
    if not payload.get('tools'):
        environment=Path(payload['directory']).parents[3]/'environment.json'
        if environment.is_file():payload['tools']=json.loads(environment.read_text(encoding='utf-8'))['tools']
    if payload.get('tools'):
        TOOLS.update({name:Path(value['path']) for name,value in payload['tools'].items()})
    sample=payload['sample'];method=payload['method'];directory=Path(payload['directory']);directory.mkdir(parents=True,exist_ok=True)
    source=Path(sample['path']);before=source.stat().st_size
    result={'sample_id':sample['id'],'category':sample['category'],'features':sample['features'],'method':method,
            'repeat':payload['repeat'],'input_bytes':before,'source_sha256':sample['sha256'],
            'tool_sha256':{name:sha(path) for name,path in TOOLS.items() if path.is_file()}}
    job=MemoryJob()
    children=[];original_popen=subprocess.Popen
    def tracked(*args,**kwargs):
        process=original_popen(*args,**kwargs);children.append(process);return process
    subprocess.Popen=tracked
    engine=None
    if method.startswith('old-') or method in ('smart','high','extreme','lossless','smart-jpg','jpeg'):
        engine=load_engine(method.startswith('old-'))
        result['engine_sha256']=sha(BASELINE if method.startswith('old-') else PLUGIN/'image_engine.py')
        if not method.startswith('old-'):
            result['engine_helper_sha256']={p.name:sha(p) for p in sorted(PLUGIN.glob('image_*.py'))}
    started=time.perf_counter()
    try:
        if engine:
            mode={'old-lossy':'lossy','old-jpeg':'lossy','old-lossless':'lossless','smart-jpg':'smart','jpeg':'lossy'}.get(method,method)
            fmt='jpg' if method in ('old-jpeg','smart-jpg','jpeg') else 'auto'
            quality=90 if method in ('old-jpeg','jpeg') else 80
            encoded=engine.process_file(source,engine.Options(mode,fmt,quality,str(directory)))
            output=Path(encoded.output)
            result.update(note=encoded.note,engine_metrics=getattr(encoded,'metrics',None))
        else:
            output=direct(method,source,directory)
        result.update(output=str(output),output_bytes=output.stat().st_size,output_sha256=sha(output),status='ok')
    except Exception as exc:
        result.update(status='error',error=type(exc).__name__+': '+str(exc))
    result['encode_total_s']=time.perf_counter()-started
    result['peak_encoder_mib']=peak_memory()
    result['peak_encoder_tree_commit_mib']=job.peak()
    result['memory_job_error']=job.error
    peaks=[peak_memory(int(p._handle)) for p in children if getattr(p,'_handle',None)]
    result['max_encoder_child_peak_mib']=max((value for value in peaks if value is not None),default=None)
    subprocess.Popen=original_popen
    if result['status']=='ok':
        try:
            reference=(payload.get('quality_references') or {}).get(result['output_sha256']) or payload.get('quality_reference') or {}
            if result['output_sha256']==reference.get('output_sha256') and reference.get('ssimulacra2_min') is not None:
                result.update({key:reference[key] for key in QUALITY_FIELDS if key in reference})
                result.update(external_quality_s=0,quality_reused=True)
                if reference.get('quality_origin_run'):result['quality_origin_run']=reference['quality_origin_run']
            else:
                from benchmark_metrics import evaluate
                result.update(evaluate(source,output,sample,TOOLS,directory))
        except Exception as exc:
            result['metric_error']=type(exc).__name__+': '+str(exc)
    result['source_unchanged']=sha(source)==sample['sha256']
    print(json.dumps(result,ensure_ascii=True,allow_nan=False))


def percentile(values, fraction):
    values=sorted(values)
    if not values:return None
    position=(len(values)-1)*fraction;low=int(position);high=min(low+1,len(values)-1)
    return values[low]+(values[high]-values[low])*(position-low)


def aggregate(rows):
    result={}
    for method in sorted({row['method'] for row in rows}):
        items=[row for row in rows if row['method']==method];ok=[row for row in items if row['status']=='ok']
        times=[row['encode_total_s'] for row in ok if 'encode_total_s' in row]
        result[method]={'runs':len(items),'successful':len(ok),'errors':len(items)-len(ok),
            'encode_p50_s':percentile(times,.5),'encode_p95_s':percentile(times,.95),
            'external_evaluation_p50_s':percentile([r['external_quality_s'] for r in ok if 'external_quality_s' in r],.5),
            'encoder_peak_mib':max((r.get('peak_encoder_mib',0) or 0 for r in items),default=0),
            'summed_encoding_s':sum(times),'encoding_files_per_s':len(ok)/sum(times) if sum(times) else None}
    return result


def main():
    parser=argparse.ArgumentParser()
    parser.add_argument('--worker')
    parser.add_argument('--worker-file',type=Path)
    parser.add_argument('--run-id',default='baseline')
    parser.add_argument('--methods',default='old-lossy,old-jpeg,old-lossless,pillow-jpeg90,mozjpeg90,oxipng2')
    parser.add_argument('--samples',default='')
    parser.add_argument('--repeat',type=int,default=3)
    parser.add_argument('--timeout',type=int,default=240)
    parser.add_argument('--reuse-quality-from',default='',help='Comma-separated completed compatible run IDs; encoding always reruns')
    args=parser.parse_args()
    if args.worker_file:
        worker(json.loads(args.worker_file.read_text(encoding='utf-8')));return
    if args.worker:
        worker(json.loads(args.worker));return
    if args.repeat<1:parser.error('repeat must be positive')
    if not re.fullmatch('[A-Za-z0-9_-]+',args.run_id):parser.error('run-id must be a simple identifier')
    methods=args.methods.split(',')
    if any(method not in METHODS for method in methods):parser.error('unknown method')
    samples=json.loads((HERE/'samples.json').read_text(encoding='utf-8'))
    if args.samples:
        wanted=set(args.samples.split(','));samples=[s for s in samples if s['id'] in wanted]
    destination=CACHE/'runs'/args.run_id;destination.mkdir(parents=True,exist_ok=True)
    metadata={'python':sys.version,'platform':platform.platform(),'processor':platform.processor(),
              'dependency_versions':{name:importlib.metadata.version(name) for name in ('Pillow','numpy','scikit-image','qrcode')},
              'benchmark_script_sha256':{p.name:sha(p) for p in sorted(HERE.glob('*.py'))},
              'quality_cache_runs':list(filter(None,args.reuse_quality_from.split(','))),
              'samples_manifest_sha256':sha(HERE/'samples.json'),'methods':methods,
              'baseline_sha256':sha(BASELINE),'current_sha256':sha(PLUGIN/'image_engine.py'),
              'engine_helper_sha256':{p.name:sha(p) for p in sorted(PLUGIN.glob('image_*.py'))},
              'tools':{name:{'path':str(path),'sha256':sha(path)} for name,path in TOOLS.items() if path.is_file()},
              'run_started_utc':time.strftime('%Y-%m-%dT%H:%M:%SZ',time.gmtime()),'repeats':args.repeat}
    meta=destination/'environment.json'
    if meta.exists():
        previous=json.loads(meta.read_text(encoding='utf-8'))
        if previous['samples_manifest_sha256']!=metadata['samples_manifest_sha256']:
            parser.error('sample manifest changed; use a new run-id')
        if any(method in ('smart','high','extreme','lossless','smart-jpg','jpeg') for method in methods) and (previous['current_sha256']!=metadata['current_sha256'] or previous.get('engine_helper_sha256')!=metadata['engine_helper_sha256']):
            parser.error('engine changed; use a new run-id')
        metadata=previous
    else:meta.write_text(json.dumps(metadata,ensure_ascii=False,indent=2),encoding='utf-8')
    records=destination/'records.jsonl'
    rows=[json.loads(line) for line in records.read_text(encoding='utf-8').splitlines()] if records.exists() else []
    quality_cache=[]
    for identity in filter(None,args.reuse_quality_from.split(',')):
        if not re.fullmatch('[A-Za-z0-9_-]+',identity):parser.error('invalid quality-cache run-id')
        folder=CACHE/'runs'/identity
        if not (folder/'summary.json').is_file():parser.error('quality-cache run has not completed')
        prior=json.loads((folder/'environment.json').read_text(encoding='utf-8'))
        if prior.get('benchmark_script_sha256',{}).get('benchmark_metrics.py')!=sha(HERE/'benchmark_metrics.py'):
            parser.error('quality cache uses a different metric implementation')
        if prior.get('dependency_versions')!=metadata.get('dependency_versions'):
            parser.error('quality cache uses different Python metric dependencies')
        if any(prior.get('tools',{}).get(name,{}).get('sha256')!=metadata.get('tools',{}).get(name,{}).get('sha256') for name in ('ssimulacra2','butteraugli')):
            parser.error('quality cache uses different independent metric tools')
        sources={s['id']:s['sha256'] for s in samples}
        for line in (folder/'records.jsonl').read_text(encoding='utf-8').splitlines():
            cached=json.loads(line)
            if cached.get('source_sha256')==sources.get(cached['sample_id']) and cached.get('ssimulacra2_min') is not None:
                cached['quality_origin_run']=identity;quality_cache.append(cached)
    done={(r['sample_id'],r['method'],r['repeat']) for r in rows}
    for sample in samples:
        for method in methods:
            if method=='oxipng2' and Path(sample['path']).suffix.lower()!='.png':continue
            if method in ('pillow-jpeg90','mozjpeg90','pillow-png','pillow-webp80') and ('invalid' in sample['features'] or 'animated' in sample['features']):continue
            for repeat in range(args.repeat):
                if (sample['id'],method,repeat) in done:continue
                if method in ('smart','high','extreme','lossless','smart-jpg','jpeg') and {p.name:sha(p) for p in sorted(PLUGIN.glob('image_*.py'))}!=metadata['engine_helper_sha256']:
                    raise SystemExit('Engine changed during benchmark. Retain exploratory rows and use a new run-id after freezing.')
                output=destination/'outputs'/sample['id']/method/str(repeat)
                reference=next((r for r in rows if r['sample_id']==sample['id'] and r['method']==method and r.get('ssimulacra2_min') is not None),None)
                references={r.get('output_sha256'):r for r in quality_cache+rows if r['sample_id']==sample['id'] and r.get('ssimulacra2_min') is not None}
                payload={'sample':sample,'method':method,'repeat':repeat,'directory':str(output),'quality_reference':reference,
                         'quality_references':references,'tools':metadata['tools']}
                started=time.perf_counter()
                try:
                    output.mkdir(parents=True,exist_ok=True)
                    request=output/'benchmark-request.json';request.write_text(json.dumps(payload,ensure_ascii=True),encoding='utf-8')
                    run=subprocess.run([sys.executable,'-B',str(HERE/'run.py'),'--worker-file',str(request)],
                        capture_output=True,timeout=args.timeout,creationflags=getattr(subprocess,'CREATE_NO_WINDOW',0))
                    if run.returncode:raise RuntimeError(run.stderr.decode('utf-8','replace')[-1200:])
                    row=json.loads(run.stdout.decode('utf-8'))
                except (RuntimeError,ValueError,subprocess.TimeoutExpired) as exc:
                    row={'sample_id':sample['id'],'category':sample['category'],'features':sample['features'],
                         'method':method,'repeat':repeat,'status':'worker_error','error':str(exc)}
                row['cold_process_wall_s']=time.perf_counter()-started
                with records.open('a',encoding='utf-8') as stream:stream.write(json.dumps(row,ensure_ascii=False,allow_nan=False)+'\n')
                rows.append(row)
                print(f"{sample['id']} / {method} / {repeat}: {row['status']} {row.get('output_bytes','-')} bytes, {row.get('encode_total_s',0):.3f}s",flush=True)
    summary=aggregate(rows)
    (HERE/'results').mkdir(exist_ok=True)
    (destination/'summary.json').write_text(json.dumps(summary,ensure_ascii=False,indent=2),encoding='utf-8')
    (HERE/'results'/(args.run_id+'-summary.json')).write_text(json.dumps(summary,ensure_ascii=False,indent=2),encoding='utf-8')


if __name__=='__main__':main()
