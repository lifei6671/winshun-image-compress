"""Local HEIC baseline/new comparison. Private media and all encoded files stay in TEMP.

Example: python -B heic_benchmark.py --prepare
python -B heic_benchmark.py --engine-root PATH --run-id baseline --private PATH --wic
Each run pins the engine files. Use a new run-id after any runtime change.
"""
import argparse
import base64
import hashlib
import importlib
import json
import os
from pathlib import Path
import re
import struct
import subprocess
import sys
import time
import urllib.request

HERE=Path(__file__).resolve().parent
PLUGIN=HERE.parent
TEMP=Path(os.environ.get('WINSHUN_HEIC_BENCH_CACHE',Path(os.environ['TEMP'])/'winshun-heic-benchmark-20261209'))
PUBLIC={
 'iphone12-classic-car.heic':('https://heic.digital/download-sample/classic-car.heic','8e2a5725aa7639678a0c10d25e1211981d81c0d94062db51e99dc002ce6ff349','testing/development permission, Marc / HEIC Digital'),
 'iphone15-tmap.heic':('https://github.com/user-attachments/files/15864812/IMG_1159.zip','4b887e6bc345191cbb9836602373b3ec454558ccc62d3518041e085117238fe0','public libheif #1190 test attachment; no redistribution licence stated'),
 'basic-8bit-srgb.heic':('https://heic.fyi/samples/basic-8bit-srgb.heic','3fe7d32e5568f8bfd6b5d3290e61ac9b964d08464d388fa064f69cddddfee82c','CC0-1.0 generated chart'),
 'exif-gps-date.heic':('https://heic.fyi/samples/exif-gps-date.heic','01fd9fa28d09885d8482d01a5b36d88dc89fde3b7cfeaca50b70f8314d2c63d1','CC0-1.0 synthetic metadata'),
 'display-p3-10bit.heic':('https://heic.fyi/samples/display-p3-10bit.heic','ad1a2e753f04071074c2c7cac8ac0b28d1c31b4dcc40ab3cb8894aad47b7e3a1','CC0-1.0 generated chart'),
 'hdr-pq-10bit-bt2020.heic':('https://heic.fyi/samples/hdr-pq-10bit-bt2020.heic','eb3a889d4833996f087951b4f680546ea51e8af71dedf2f078a71224408e6154','CC0-1.0 generated chart')}


def sha(path):return hashlib.sha256(Path(path).read_bytes()).hexdigest()


def identity(root):
    return {p.name:sha(p) for p in sorted(root.glob('image_*.py'))}


def boxes(raw):
    """Independent bounded ISO-BMFF inventory; does not use the production HEIC gate."""
    result={'brands':[],'items':{},'properties':{},'pixi':[],'nclx':[]}
    def walk(start,end,level=0):
        if level>8:raise ValueError('box nesting exceeds benchmark limit')
        while start<end:
            if end-start<8:raise ValueError('short box header')
            length,kind=struct.unpack_from('>I4s',raw,start);head=8
            if length==1:length=struct.unpack_from('>Q',raw,start+8)[0];head=16
            stop=start+length if length else end
            if stop> end or stop<start+head:raise ValueError('invalid box bounds')
            data=raw[start+head:stop];name=kind.decode('latin1')
            if kind==b'ftyp':result['brands']=[data[:4].decode('latin1')]+[data[x:x+4].decode('latin1') for x in range(8,len(data),4)]
            if kind==b'infe' and data and data[0] in (2,3):
                at=8 if data[0]==2 else 10;item=data[at:at+4].decode('latin1');result['items'][item]=result['items'].get(item,0)+1
            if kind in (b'pixi',b'hvcC',b'colr',b'auxC',b'irot',b'imir',b'clap',b'pasp',b'clli',b'mdcv'):
                result['properties'][name]=result['properties'].get(name,0)+1
            if kind==b'pixi' and len(data)>=5:result['pixi'].append(list(data[5:5+data[4]]))
            if kind==b'colr' and data.startswith(b'nclx') and len(data)>=11:result['nclx'].append(list(struct.unpack_from('>HHH',data,4))+[data[10]>>7])
            if kind in (b'meta',b'iprp',b'ipco',b'iinf',b'iref'):
                skip=4 if kind in (b'meta',b'iref') else (6 if data[0]==0 else 8) if kind==b'iinf' else 0
                walk(start+head+skip,stop,level+1)
            start=stop
    walk(0,len(raw));return result


def describe(path,decode=True):
    import pillow_heif
    from PIL import Image
    with Image.open(path) as image:
        if image.format!='HEIF':
            info=image.info;exif=image.getexif()
            return {'frames':[{'size':image.size,'mode':image.mode,'bit_depth':8,'primary':True,'chroma':None,
                'metadata':{k:hashlib.sha256(info[k]).hexdigest() if info.get(k) else None for k in ('exif','xmp','icc_profile')},
                'metadata_bytes':{k:len(info.get(k) or b'') for k in ('exif','xmp','icc_profile')},
                'nclx':None,'content_light_level':None,'mastering_display':None,'aux_count':0,'depth_count':0,
                'thumbnails':[],'tiling':None,'entity_groups':None,'native_pixels_sha256':hashlib.sha256(image.tobytes()).hexdigest()}],
                'device':{'make':exif.get(271),'model':exif.get(272),'orientation':exif.get(274,1)},'container':{'format':image.format}}
    heif=pillow_heif.open_heif(path,convert_hdr_to_8bit=False)
    frames=[]
    for frame in heif:
        info=frame.info
        value={'size':frame.size,'mode':frame.mode,'bit_depth':info.get('bit_depth'),
               'primary':info.get('primary'),'chroma':info.get('chroma'),
               'metadata':{k:hashlib.sha256(info[k]).hexdigest() if info.get(k) else None for k in ('exif','xmp','icc_profile')},
               'metadata_bytes':{k:len(info.get(k) or b'') for k in ('exif','xmp','icc_profile')},
               'nclx':info.get('nclx_profile'),'content_light_level':info.get('content_light_level'),
               'mastering_display':info.get('mastering_display_colour_volume'),
               'aux_count':len(info.get('aux',{})),'depth_count':len(info.get('depth_images',[])),
               'thumbnails':info.get('thumbnails'),'tiling':info.get('tiling'),'entity_groups':info.get('entity_groups')}
        if decode:value['native_pixels_sha256']=hashlib.sha256(frame.data).hexdigest()
        frames.append(value)
    with Image.open(path) as image:
        exif=image.getexif();device={'make':exif.get(271),'model':exif.get(272),'orientation':exif.get(274,1)}
    return {'frames':frames,'device':device,'container':boxes(Path(path).read_bytes())}


def wic(path):
    escaped=str(Path(path).resolve()).replace("'","''")
    code="""$ErrorActionPreference='Stop'
[Console]::OutputEncoding=[Text.UTF8Encoding]::new($false)
$OutputEncoding=[Console]::OutputEncoding
Add-Type -AssemblyName PresentationCore
try {
 $d=[System.Windows.Media.Imaging.BitmapDecoder]::Create([Uri]'PATH',[System.Windows.Media.Imaging.BitmapCreateOptions]::PreservePixelFormat,[System.Windows.Media.Imaging.BitmapCacheOption]::OnLoad)
 $f=$d.Frames[0]
 $b=New-Object System.Windows.Media.Imaging.FormatConvertedBitmap($f,[System.Windows.Media.PixelFormats]::Bgra32,$null,0)
 $stride=$b.PixelWidth*4
 $pixels=New-Object byte[] ($stride*$b.PixelHeight)
 $b.CopyPixels($pixels,$stride,0)
 $digest=[Convert]::ToHexString([Security.Cryptography.SHA256]::HashData($pixels))
 [pscustomobject]@{status='ok';width=$b.PixelWidth;height=$b.PixelHeight;frames=$d.Frames.Count;decoded_bytes=$pixels.Length;bgra32_sha256=$digest}|ConvertTo-Json -Compress
} catch {[pscustomobject]@{status='error';message=$_.Exception.Message;hresult=$_.Exception.HResult}|ConvertTo-Json -Compress}
""".replace('PATH',escaped)
    result=subprocess.run(['pwsh','-NoProfile','-EncodedCommand',base64.b64encode(code.encode('utf-16le')).decode('ascii')],capture_output=True,timeout=90,creationflags=getattr(subprocess,'CREATE_NO_WINDOW',0))
    if result.returncode:return {'status':'harness_error','error':result.stderr.decode('utf-8','replace')[-500:]}
    return json.loads(result.stdout.decode('utf-8-sig'))


def prepare():
    import zipfile
    TEMP.mkdir(parents=True,exist_ok=True);folder=TEMP/'samples';folder.mkdir(exist_ok=True)
    for name,(url,digest,_) in PUBLIC.items():
        path=folder/name
        if not path.exists():
            req=urllib.request.Request(url,headers={'User-Agent':'WinShun-local-HEIC-benchmark/1.0'})
            with urllib.request.urlopen(req,timeout=90) as response:data=response.read()
            if name=='iphone15-tmap.heic':
                from io import BytesIO
                with zipfile.ZipFile(BytesIO(data)) as archive:data=archive.read(next(n for n in archive.namelist() if n.lower().endswith('.heic')))
            path.write_bytes(data)
        if sha(path)!=digest:raise ValueError('Public sample SHA256 mismatch: '+name)
    sys.path[:0]=[str(PLUGIN/'vendor'),str(Path.home()/'.codex/tmp/winshun-smart-benchmark-cache/metrics_vendor')]
    import numpy as np
    import pillow_heif
    y,x=np.mgrid[:128,:192];pixels=np.stack([x*65535//191,y*65535//127,(x+y)*65535//318],axis=2).astype('<u2')
    path=folder/'generated-sdr-native12.heic'
    if not path.exists():
        pillow_heif.encode('RGB;16',(192,128),pixels.tobytes(),path,quality=90,chroma=444,bit_depth=12,
                           color_primaries=1,transfer_characteristics=13,matrix_coefficients=0,
                           enc_params={'preset':'ultrafast','x265:pools':'2','x265:frame-threads':'1'})
    probe=pillow_heif.open_heif(path,convert_hdr_to_8bit=False)
    if probe.info.get('bit_depth')!=12:raise RuntimeError('Fixture is not native 12-bit HEIC')
    (TEMP/'encoder-probe.json').write_text(json.dumps({'libheif':pillow_heif.libheif_info(),'generated_12bit':{'mode':probe.mode,'bit_depth':probe.info.get('bit_depth'),'sha256':sha(path)}},indent=2),encoding='utf-8')
    sys.path.insert(0,str(PLUGIN))
    from test_heif_precision import fixture
    for depth in (10,12):
        target=folder/f'precision-landscape-{depth}.heic'
        if not target.exists():target.write_bytes(fixture(depth))
    print('Prepared and verified:',folder)


def worker(payload):
    root=Path(payload['root']);source=Path(payload['source']);directory=Path(payload['directory']);directory.mkdir(parents=True,exist_ok=True)
    import run
    sys.path[:0]=[str(root),str(root/'vendor')]
    engine=importlib.import_module('image_engine')
    row={'id':payload['id'],'private':payload.get('private',False),'mode':payload['mode'],'format':payload.get('format','auto'),
         'source_bytes':source.stat().st_size,'source_sha256':sha(source),'engine_helpers':identity(root),'root_version':json.loads((root/'plugin.json').read_text(encoding='utf-8'))['version']}
    job=run.MemoryJob();started=time.perf_counter()
    try:
        result=engine.process_file(source,engine.Options(row['mode'],row['format'],80,str(directory)))
        output=Path(result.output);row.update(status='ok',output=str(output),output_bytes=output.stat().st_size,output_sha256=sha(output),note=result.note,engine_metrics=result.metrics)
    except Exception as exc:row.update(status='error',error=type(exc).__name__+': '+str(exc))
    row.update(encode_total_s=time.perf_counter()-started,tree_peak_commit_mib=job.peak(),memory_job_error=job.error,parent_peak_workingset_mib=run.peak_memory())
    row['source_unchanged']=sha(source)==row['source_sha256']
    if row['status']=='ok':
        row['source_structure']=describe(source)
        row['output_structure']=describe(output)
        a,b=row['source_structure']['frames'],row['output_structure']['frames']
        row['native_pixels_equal']=len(a)==len(b) and all(x['mode']==y['mode'] and x['size']==y['size'] and x['native_pixels_sha256']==y['native_pixels_sha256'] for x,y in zip(a,b))
        row['raw_bytes_equal']=row['source_sha256']==row['output_sha256']
        row['metadata_bytes_equal']=len(a)==len(b) and all(x['metadata']==y['metadata'] for x,y in zip(a,b))
        if not row['raw_bytes_equal'] and all(x['bit_depth'] in (8,10,12) for x in a+b):
            from benchmark_metrics import evaluate
            row['independent']=evaluate(source,output,{'rois':[[.25,.25,.55,.55]]},run.TOOLS,directory)
            row['independent']['eight_bit_display_proxy']=any(x['bit_depth']>8 for x in a+b)
        if not row['raw_bytes_equal'] and len(a)==len(b)==1 and a[0]['bit_depth'] in (10,12):
            import numpy as np
            import pillow_heif
            first=pillow_heif.open_heif(source,convert_hdr_to_8bit=False,hdr_to_16bit=False)
            second=pillow_heif.open_heif(output,convert_hdr_to_8bit=False,hdr_to_16bit=False)
            row['native_depth_equal']=first.info['bit_depth']==second.info['bit_depth']
            if first.size==second.size and first.mode==second.mode and first.mode.startswith('RGB;'):
                def array(h):return np.ndarray((h.size[1],h.size[0],3),dtype='<u2',buffer=h.data,strides=(h.stride,6,2)).astype(np.float64)
                delta=array(first)-array(second);absolute=np.abs(delta)
                row['native_error']={'depth':first.info['bit_depth'],'rmse_codes':float(np.sqrt(np.square(delta).mean())),
                                     'peak_codes':float(absolute.max()),'p99_codes':float(np.quantile(absolute,.99))}
        if payload.get('wic'):row['wic']=wic(output)
    print(json.dumps(row,ensure_ascii=True,allow_nan=False))


def report():
    """Publish measurements and fingerprints only, never media or private source paths."""
    def load(name):return json.loads((TEMP/'runs'/name/'rows.json').read_text(encoding='utf-8'))
    baseline=[r for r in load('heic-baseline') if r['id']!='generated-sdr-12bit']
    baseline+=load('heic-baseline-native12-v2')+load('heic-baseline-precision')
    current=load('heic-final')+load('heic-final-precision')
    extras=load('heic-convert')+load('heic-rejections')
    frozen=identity(PLUGIN)
    if any(r['engine_helpers']!=frozen for r in current+extras):raise RuntimeError('Measured HEIC runtime is stale')
    if any(not r['source_unchanged'] for r in baseline+current+extras):raise RuntimeError('A source changed')
    for r in baseline+current+extras:r.pop('output',None)
    provenance={name:{'url':url,'sha256':digest,'licence':licence} for name,(url,digest,licence) in PUBLIC.items()}
    answer={'baseline_package_version':'2.0.0','baseline_package_sha256':'520ba633b00366c4c91e442947abd95932b7bac83dd4f6ff319b2330cbd789fa',
            'current_helpers':frozen,'benchmark_script_sha256':sha(__file__),'baseline':baseline,'current':current,'additional_cases':extras,
            'public_sources':provenance,'encoder_probe':json.loads((TEMP/'encoder-probe.json').read_text(encoding='utf-8')),
            'windows_codecs':{'HEIFImageExtension':'1.2.65.0','HEVCVideoExtension':'2.5.48.0'},
            'photos_ui':'not verified: only sparse Microsoft.OneDrive.Photos 26.213.1101.9 package found; actual executable produced no targetable window; HEIC Open With did not list Microsoft Photos',
            'privacy':'No private images, thumbnails or crops included. Original source and all outputs stay on local disks. No uploads.'}
    answer['run_environments']={name:json.loads((TEMP/'runs'/name/'environment.json').read_text(encoding='utf-8')) for name in
        ('heic-baseline','heic-baseline-native12-v2','heic-baseline-precision','heic-final','heic-final-precision','heic-convert','heic-rejections')}
    for environment in answer['run_environments'].values():environment.pop('root',None)
    destination=HERE/'results';destination.mkdir(exist_ok=True)
    (destination/'heic.json').write_text(json.dumps(answer,ensure_ascii=False,indent=2),encoding='utf-8')
    old={(r['id'],r['mode']):r for r in baseline}
    lines=['# HEIC 实测与兼容性','',
      '简单8位SDR HEIC与满足条件的10/12位SDR现可实际压缩。带辅助图、HDR或不确定色彩语义的原片保留全部原字节；这类结果体积不变。系统相册兼容性与插件自身解码分别验证。','',
      '主对照为10个源×4模式，每组合1次；2.0.0基线40项，新版40项，另有PNG→HEIC 4项和保护性拒绝6项。这里的时间是实际API端到端编码/内部评估时间，不含事后独立评估与WIC验证；峰值为Windows Job全进程树提交内存，不是仅父进程工作集。单次测量不代表稳定性能分布。','',
      '## 智能模式主对照','', '|源|原/2.0.0字节|新版字节|新版秒|全树峰值MiB|结果|WIC|','|---|---:|---:|---:|---:|---|---|']
    for r in current:
        if r['mode']!='smart':continue
        a=old[(r['id'],r['mode'])]
        result='逐字节保留' if r.get('raw_bytes_equal') else '实际重编码'
        lines.append(f"|{r['id']}|{a['output_bytes']}|{r['output_bytes']}|{r['encode_total_s']:.3f}|{r['tree_peak_commit_mib']:.1f}|{result}|{r['wic']['status']}|")
    lines+=['','用户本地图为3122×5550、8位4:2:0、5×8网格，带EXIF/XMP、clli 203/64及nclx 2/2/6，EXIF没有Make/Model，不能证实机型。2.0.0和新版四模式均逐字节保留1,093,897B；未把它强行降成普通SDR，不宣称该图已缩小。报告仅列测量，没有私人图或裁切。','',
      '真实iPhone12 Pro原片（EXIF Apple/iPhone12 Pro，P3 ICC及辅助图）与iPhone15 Pro/iOS18的tmap原片同样整文件保留，辅助结构、EXIF/XMP及ICC随原字节保留。没有找到可直接重编码且无辅助层的原始iPhone照片；实际压缩能力用明确标记的SDR测试图及生成夹具证明，不把它们称作原始手机拍摄。','',
      '## 所有实际压缩模式','', '|源|模式|输出字节|API秒|独立整图/局部SSIMULACRA2|元数据字节相等|','|---|---|---:|---:|---|---|']
    for r in current:
        if r['id'] not in ('basic-8bit-srgb','exif-gps-date','precision-landscape-10','precision-landscape-12'):continue
        score=r.get('independent',{});a,b=score.get('ssimulacra2_min'),score.get('ssimulacra2_roi_min')
        text=f'{a:.2f}/{b:.2f}' if a is not None and b is not None else '原字节保留'
        lines.append(f"|{r['id']}|{r['mode']}|{r['output_bytes']}|{r['encode_total_s']:.3f}|{text}|{r['metadata_bytes_equal']}|")
    lines+=['','SSIMULACRA2是评分，不是保真百分比。局部为预声明区域与最差SSIM块的原尺寸检查。10/12位的该分数来自8位显示代理，另以原生代码值测RMSE、p99与最大误差，不能仅凭8位代理证明高精度保留。','',
      '|高位深源|模式|原生位深保持|RMSE代码值|最大代码误差|','|---|---|---|---:|---:|']
    for r in current:
        if r.get('native_error'):
            e=r['native_error'];lines.append(f"|{r['id']}|{r['mode']}|{r['native_depth_equal']}|{e['rmse_codes']:.4f}|{e['peak_codes']:.0f}|")
    lines+=['','10/12位绝对代码误差的标尺不同；JSON保留原生位深与p99。原始高精度解码使用`convert_hdr_to_8bit=False, hdr_to_16bit=False`，没有先降8位再测差。当前各成功HEIC重编码均保持EXIF/XMP/ICC字节；严格模式保留源像素或源字节，不把普通有损编码称为无损。','',
      '## 转换与明确拒绝','', '|源|模式/目标|结果|输出字节|API秒|WIC|','|---|---|---|---:|---:|---|']
    for r in extras:
        lines.append(f"|{r['id']}|{r['mode']}/{r['format']}|{r['status']}|{r.get('output_bytes','-')}|{r['encode_total_s']:.3f}|{r.get('wic',{}).get('status','-')}|")
    lines+=['','PNG转换源是既有NASA公开人像样本；受保护的本地图、tmap原片与PQ HDR转JPEG均明确拒绝，没有输出伪成功或修改原图。JSON列出实际错误及每项源SHA、输出SHA、元数据/位深检查和内部耗时。','',
      '## Windows 原生兼容性','',
      '本机HEIF Image Extensions 1.2.65.0、HEVC Video Extensions 2.5.48.0。通过WPF/WIC BitmapDecoder加载后实际CopyPixels到BGRA32，并记录尺寸、字节数和像素SHA；不是仅识别扩展名或读取头部。公开8位源及其新版产物、10位源与产物均成功；所测12位原件及产物被WIC拒绝（0xC00D3E8C），同一文件能由libheif正常解码。这是所测系统编解码器边界，不能推断文件在所有Windows系统上都无效。','',
      'Photos实际UI未验收。本机只检索到Microsoft.OneDrive.Photos 26.213.1101.9稀疏迁移包，其实际exe没有提供可操作照片窗口，HEIC“打开方式”未列Microsoft Photos；未安装客户端、未更改默认应用、未登入微软/OneDrive，也未展示私人图。WIC通过不等于Photos客户端视觉通过。Apple Photos、真实iPhone相册、macOS/Linux客户端均未测。','',
      '## 编码器与来源','',
      '实际wheel：pillow-heif1.9.0 / libheif1.23.7 / libde2651.1.3 / x2654.3+1-e9b8812。8/10/12位均由该x265实际写入并回读确认；初次save_to_12bit关键字生成的试验文件实为10位，已从正式对照排除，正式12位使用显式bit_depth=12并验证。Kvazaar为BSD-3-Clause替代方案，但当前wheel未包含它，未虚构Kvazaar编码性能；其实际支持位深依编译配置，应由所用二进制的版本信息确认。未调用FFmpeg命令。','',
      'libheif/libde265为LGPLv3，pillow-heif源码为BSD、官方二进制wheel明确标GPLv2，x265另有GPL2或更新/商业许可。软件版权许可不自动包含HEVC专利权，Kvazaar的BSD许可也不能代替专利授权。详细固定来源与再分发边界见[THIRD-PARTY](../../THIRD-PARTY.md)。','',
      '- [HEIC Digital原始iPhone样本与测试许可](https://heic.digital/samples/)；本地测试，不随包分发原图。','- [libheif #1190 iPhone15 Pro/iOS18原附件](https://github.com/strukturag/libheif/issues/1190)；没有明确再分发许可声明，仅本地测试。','- [heic.fyi CC0测试图、生成器与SHA](https://heic.fyi/heic-sample-files)；简单SDR、合成EXIF/GPS、P3与PQ不是手机原片。','- [pillow-heif1.9.0许可证清单](https://github.com/bigcat88/pillow_heif/blob/v1.9.0/LICENSES_bundled.txt)、[Kvazaar](https://github.com/ultravideo/kvazaar)、[Microsoft WIC HEIF说明](https://learn.microsoft.com/en-us/windows/win32/wic/heif-codec)。','',
      '## 复测','', '基线使用既有2.0.0实际解包目录（原包SHA256 `520ba633b00366c4c91e442947abd95932b7bac83dd4f6ff319b2330cbd789fa`）；全部编码和独立评估产物在`%TEMP%/winshun-heic-benchmark-20261209`，不进入运行包。`heic_benchmark.py --prepare`取公开样本并验SHA，生成明确标记的12位与10/12位夹具；`--engine-root`选择基线或新版，`--private`仅在本地引用已授权原图，`--wic`执行系统解码，`--format`做明确转换。每次核心变化使用新run-id；脚本遇到运行中源码或原图变化会停止。','',
      '原始基线、正式新版和补测身份及全部测量见[heic.json](heic.json)，其中`run_environments`保留每批测量时的原始脚本SHA；顶层脚本SHA标识生成本汇总的版本，不替代历史运行身份。初次生成探针、失败的WIC输出编码试验与临时运行仅留TEMP，不混作正式结果。','',
      '可在全新`WINSHUN_HEIC_BENCH_CACHE`下按以下批次重建（`BASELINE`替换为2.0.0实际解包根，`PRIVATE`替换为已授权本地图；所有命令在benchmarks目录执行）：','',
      '```powershell',
      'python -B heic_benchmark.py --prepare',
      'python -B heic_benchmark.py --engine-root BASELINE --run-id heic-baseline --private PRIVATE --samples user-local,iphone12-classic-car,iphone15-tmap,basic-8bit-srgb,exif-gps-date,display-p3-10bit,hdr-pq-10bit-bt2020 --wic',
      'python -B heic_benchmark.py --engine-root BASELINE --run-id heic-baseline-native12-v2 --samples generated-sdr-native12 --wic',
      'python -B heic_benchmark.py --engine-root BASELINE --run-id heic-baseline-precision --samples precision-landscape-10,precision-landscape-12 --wic',
      'python -B heic_benchmark.py --run-id heic-final --private PRIVATE --samples user-local,iphone12-classic-car,iphone15-tmap,basic-8bit-srgb,exif-gps-date,display-p3-10bit,hdr-pq-10bit-bt2020,generated-sdr-native12 --wic',
      'python -B heic_benchmark.py --run-id heic-final-precision --samples precision-landscape-10,precision-landscape-12 --wic',
      'python -B heic_benchmark.py --run-id heic-convert --input PORTRAIT_PNG --input-id portrait-png --format heic --wic',
      'python -B heic_benchmark.py --run-id heic-rejections --private PRIVATE --samples user-local,iphone15-tmap,hdr-pq-10bit-bt2020 --format jpg --modes smart,lossless',
      'python -B heic_benchmark.py --report',
      '```','', 'PORTRAIT_PNG为既有NASA人像PNG，SHA256 `95ba1930f7e27eecd162cb53585fbc1f1eb3672d6dbc8c7cd9bebaa539979804`。私有原图不公开分发，无法仅用公开下载重建该单独本地案例。新环境的编码库/系统WIC版本仍须核验；不要将旧机器UI状态与WIC结果视为新机器实测。','']
    (destination/'HEIC.md').write_text('\n'.join(lines),encoding='utf-8')
    print(destination/'HEIC.md')


def main():
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('--prepare',action='store_true');p.add_argument('--report',action='store_true');p.add_argument('--worker-file',type=Path)
    p.add_argument('--engine-root',type=Path,default=PLUGIN);p.add_argument('--run-id',default='heic-explore');p.add_argument('--private',type=Path)
    p.add_argument('--samples',default='');p.add_argument('--modes',default='smart,high,extreme,lossless');p.add_argument('--repeat',type=int,default=1);p.add_argument('--wic',action='store_true')
    p.add_argument('--format',default='auto');p.add_argument('--input',type=Path);p.add_argument('--input-id',default='explicit-input')
    args=p.parse_args()
    os.environ['PYTHONDONTWRITEBYTECODE']='1'
    if args.worker_file:worker(json.loads(args.worker_file.read_text(encoding='utf-8')));return
    if args.prepare:prepare();return
    if args.report:report();return
    if not re.fullmatch('[A-Za-z0-9_-]+',args.run_id) or args.repeat<1:p.error('simple run-id and positive repeat required')
    if not re.fullmatch('[A-Za-z0-9_-]+',args.input_id):p.error('input-id must be a simple identifier')
    if any(mode not in ('smart','high','extreme','lossless','lossy') for mode in args.modes.split(',')):p.error('unknown compression mode')
    samples=[{'id':Path(name).stem,'source':str(TEMP/'samples'/name),'origin':url,'licence':licence} for name,(url,_,licence) in PUBLIC.items()]
    samples.append({'id':'generated-sdr-native12','source':str(TEMP/'samples/generated-sdr-native12.heic'),'origin':'heic_benchmark.py synthetic chart','licence':'project GPL-3.0-or-later'})
    samples.extend({'id':f'precision-landscape-{depth}','source':str(TEMP/'samples'/f'precision-landscape-{depth}.heic'),
                    'origin':f'test_heif_precision.fixture({depth}), synthetic landscape','licence':'project GPL-3.0-or-later'} for depth in (10,12))
    if args.private:samples.insert(0,{'id':'user-local','source':str(args.private),'private':True,'origin':'user-authorized local file; no device assumption'})
    if args.input:samples=[{'id':args.input_id,'source':str(args.input),'origin':'explicit local input path; identity retained in cache','licence':'caller-supplied source'}]
    if args.samples:
        wanted=set(args.samples.split(','));samples=[s for s in samples if s['id'] in wanted]
    destination=TEMP/'runs'/args.run_id;destination.mkdir(parents=True,exist_ok=True);frozen=identity(args.engine_root)
    context={'root':str(args.engine_root),'helpers':frozen,'samples':[{k:v for k,v in s.items() if k!='source'}|{'sha256':sha(s['source'])} for s in samples],'modes':args.modes.split(','),'format':args.format,'repeat':args.repeat,'script_sha256':sha(__file__)}
    meta=destination/'environment.json'
    if meta.exists() and json.loads(meta.read_text(encoding='utf-8'))['helpers']!=frozen:p.error('engine changed; choose a new run-id')
    meta.write_text(json.dumps(context,ensure_ascii=False,indent=2),encoding='utf-8')
    rows=[]
    for sample in samples:
        for mode in context['modes']:
            for repeat in range(args.repeat):
                if identity(args.engine_root)!=frozen:raise RuntimeError('engine changed during benchmark')
                output=destination/sample['id']/mode/str(repeat);output.mkdir(parents=True,exist_ok=True)
                expected=next(s['sha256'] for s in context['samples'] if s['id']==sample['id'])
                if sha(sample['source'])!=expected:raise RuntimeError('source changed during benchmark')
                request=output/'request.json';request.write_text(json.dumps({**sample,'root':str(args.engine_root),'directory':str(output),'mode':mode,'format':args.format,'wic':args.wic}),encoding='utf-8')
                call=subprocess.run([sys.executable,'-X','utf8','-B',str(Path(__file__).resolve()),'--worker-file',str(request)],capture_output=True,timeout=240)
                if call.returncode:raise RuntimeError(call.stderr.decode('utf-8','replace')[-1500:])
                row=json.loads(call.stdout.decode('utf-8'));row['repeat']=repeat;rows.append(row)
                (destination/'rows.json').write_text(json.dumps(rows,ensure_ascii=False,indent=2),encoding='utf-8')
                print(sample['id'],mode,repeat,row['status'],row.get('output_bytes'),flush=True)
    (destination/'completed.json').write_text(json.dumps({'rows':len(rows),'helpers':frozen}),encoding='utf-8')


if __name__=='__main__':main()
