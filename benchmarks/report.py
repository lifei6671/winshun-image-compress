"""Build transparent matched-quality tables from retained raw independent measurements."""
import argparse
import json
from pathlib import Path
import run


def output_format(row):
    aliases={'JPG':'JPEG','JPE':'JPEG','JFIF':'JPEG','TIF':'TIFF','HEIC':'HEIF'}
    value=row.get('output_format')
    if not value and row.get('output'):
        try:
            from PIL import Image
            import pillow_heif
            pillow_heif.register_heif_opener()
            with Image.open(row['output']) as image:value=image.format
        except (OSError,ImportError):
            value=Path(row['output']).suffix.removeprefix('.')
    value=str(value or '').upper()
    return aliases.get(value,value)


def valid(row):
    return row.get('status')=='ok' and row.get('source_unchanged') and not row.get('warnings') and not row.get('metric_error') and all(
        row.get(k) for k in ('frame_count_equal','visual_size_equal','precision_equal')) and (
        row.get('source_frames')==1 or row.get('timing_equal')) and row.get('alpha_mae')==0


def failure_kind(row):
    if row.get('status')=='ok':return None
    if row.get('status')=='worker_error':return 'worker_failure'
    features=row.get('features',[])
    if 'invalid' in features:return 'invalid_input_rejection'
    if ('animated' in features or 'high_depth' in features) and row['method'] in ('old-lossy','old-jpeg','smart-jpg','jpeg'):
        return 'expected_policy_rejection'
    return 'valid_input_encoding_failure'


def passing(row,global_floor=65,local_floor=57):
    return valid(row) and ((row.get('ssimulacra2_min') is not None and row['ssimulacra2_min']>=global_floor and
                            row.get('ssimulacra2_roi_min') is not None and row['ssimulacra2_roi_min']>=local_floor) or exact_display(row))


def exact_display(row):
    return row.get('pixels_exact') and bool(row.get('max_abs_error')) and all(v==0 for v in row['max_abs_error'])


def paired(old,new,strict=False,exact=False):
    result=[]
    for name in sorted(old.keys()&new.keys()):
        a,b=old[name],new[name]
        if a.get('source_sha256')!=b.get('source_sha256'):continue
        if not output_format(a) or output_format(a)!=output_format(b):continue
        if not valid(a) or not valid(b):continue
        if exact:
            if not exact_display(a) or not exact_display(b):continue
        else:
            if not passing(a) or not passing(b):continue
            if strict and (a.get('ssimulacra2_min') is None or b.get('ssimulacra2_min') is None or
                           abs(a['ssimulacra2_min']-b['ssimulacra2_min'])>1):continue
        result.append({'sample_id':name,'old_bytes':a['output_bytes'],'new_bytes':b['output_bytes'],
            'old_score':a.get('ssimulacra2_min'),'new_score':b.get('ssimulacra2_min'),
            'old_local':a.get('ssimulacra2_roi_min'),'new_local':b.get('ssimulacra2_roi_min')})
    return {'count':len(result),'old_total_bytes':sum(r['old_bytes'] for r in result),'new_total_bytes':sum(r['new_bytes'] for r in result),'rows':result}


def main():
    p=argparse.ArgumentParser();p.add_argument('--old',default='baseline-final');p.add_argument('--new',default='smart-final-v4');args=p.parse_args()
    runs={};environments={};complete=True
    for label,identity in [('old',args.old),('new',args.new)]:
        path=run.CACHE/'runs'/identity/'records.jsonl'
        rows=[json.loads(s) for s in path.read_text(encoding='utf-8').splitlines()]
        runs[label]=rows
        environments[label]=json.loads((path.parent/'environment.json').read_text(encoding='utf-8'))
        complete &= (path.parent/'summary.json').is_file()
    unique={}
    for rows in runs.values():
        for row in rows:
            if row.get('status')=='ok':row['output_format']=output_format(row)
            # Earlier rows lacked explicit high-depth mode checks; never label downgraded high-depth output comparable.
            if row['sample_id'] in ('high-depth-gray','mixed-depth') and not row.get('pixels_exact'):
                row['precision_equal']=False
            unique.setdefault(row['method'],{}).setdefault(row['sample_id'],row)
    comparisons={}
    for old,new in [('old-lossy','smart'),('old-jpeg','smart-jpg'),('old-jpeg','jpeg'),('old-lossless','lossless')]:
        if old not in unique or new not in unique:continue
        key=old+'__'+new
        comparisons[key]={'strict_score_within_1':paired(unique[old],unique[new],strict=True),
                          'shared_floor_65_local57':paired(unique[old],unique[new]),
                          'exact_decoded_pixels_all_frames':paired(unique[old],unique[new],exact=True)}
    summaries={}
    for method,items in unique.items():
        rows=list(items.values());timings=[r for rr in runs.values() for r in rr if r['method']==method]
        ok=[r for r in rows if r.get('status')=='ok'];metric=[r for r in timings if r.get('status')=='ok' and r.get('external_quality_s',0)>0]
        summaries[method]={**run.aggregate(timings)[method],'unique_samples':len(rows),'exact':sum(bool(exact_display(r)) for r in ok),
            'quality_floor_passed':sum(passing(r) for r in rows),'quality_floor_failed':[r['sample_id'] for r in ok if not passing(r)],
            'errors':[{'sample_id':r['sample_id'],'error':r.get('error')} for r in rows if r.get('status')!='ok'],
            'independent_eval_uncached_p50_s':run.percentile([r['external_quality_s'] for r in metric],.5),
            'api_total_p95_s':run.percentile([r['encode_total_s'] for r in timings if r.get('status')=='ok' and 'encode_total_s' in r],.95),
            'engine_encode_p50_s':run.percentile([r['engine_metrics']['encode_s'] for r in timings if isinstance(r.get('engine_metrics'),dict) and 'encode_s' in r['engine_metrics']],.5),
            'engine_quality_p50_s':run.percentile([r['engine_metrics']['quality_s'] for r in timings if isinstance(r.get('engine_metrics'),dict) and 'quality_s' in r['engine_metrics']],.5),
            'tree_peak_commit_mib':max([r.get('peak_encoder_tree_commit_mib') or 0 for r in timings],default=0)}
        summaries[method]['memory_job_measured_runs']=sum(r.get('peak_encoder_tree_commit_mib') is not None for r in timings)
        for kind in ('invalid_input_rejection','expected_policy_rejection','valid_input_encoding_failure','worker_failure'):
            summaries[method][kind]=[r['sample_id'] for r in rows if failure_kind(r)==kind]
        denominator=len(rows)-len(summaries[method]['invalid_input_rejection'])-len(summaries[method]['expected_policy_rejection'])
        summaries[method]['valid_input_failure_rate']=(len(summaries[method]['valid_input_encoding_failure'])+len(summaries[method]['worker_failure']))/denominator if denominator else None
        summaries[method]['independent_eval_uncached_p95_s']=run.percentile([r['external_quality_s'] for r in metric],.95)
        summaries[method]['cold_process_wall_p50_s']=run.percentile([r['cold_process_wall_s'] for r in timings if r.get('status')=='ok'],.5)
        summaries[method]['cold_process_wall_p95_s']=run.percentile([r['cold_process_wall_s'] for r in timings if r.get('status')=='ok'],.95)
        for phase in ('encode_s','quality_s'):
            values=[r['engine_metrics'][phase] for r in timings if isinstance(r.get('engine_metrics'),dict) and phase in r['engine_metrics']]
            summaries[method]['engine_'+phase+'_p95']=run.percentile(values,.95)
    per_sample={}
    for method,items in unique.items():
        per_sample[method]={name:run.aggregate([r for rr in runs.values() for r in rr if r['method']==method and r['sample_id']==name])[method]
                            for name in items}
    mobile_path=run.HERE/'results/mobile-supplement.json'
    mobile=json.loads(mobile_path.read_text(encoding='utf-8')) if mobile_path.is_file() else []
    answer={'complete':complete,'run_identities':{'old':args.old,'new':args.new},'environments':environments,'mobile_supplement':mobile,
            'summaries':summaries,'comparisons':comparisons,'unique_records':unique,'per_sample_timings':per_sample}
    previous_folder=run.CACHE/'runs/smart-final-v3'
    if (previous_folder/'summary.json').is_file():
        previous_rows=[json.loads(s) for s in (previous_folder/'records.jsonl').read_text(encoding='utf-8').splitlines()]
        unaffected=[r for r in previous_rows if r['sample_id'] not in ('multi-page','noise')]
        answer['v3_unaffected_three_repeat']={'excluded_sources':['multi-page','noise'],
            'environment':json.loads((previous_folder/'environment.json').read_text(encoding='utf-8')),'summary':run.aggregate(unaffected)}
    repetition_folder=run.CACHE/'runs/smart-v4-repeats'
    if (repetition_folder/'summary.json').is_file():
        answer['affected_two_additional_repeats']=[json.loads(s) for s in (repetition_folder/'records.jsonl').read_text(encoding='utf-8').splitlines()]
        combined=runs['new']+answer['affected_two_additional_repeats']
        answer['affected_three_repeat_timings']={name:run.aggregate([r for r in combined if r['sample_id']==name]) for name in ('multi-page','noise')}
    batch_folder=run.CACHE/'runs/batch-v4'
    if batch_folder.is_dir():
        answer['batches']={p.stem:json.loads(p.read_text(encoding='utf-8')) for p in batch_folder.glob('*-batch.json')}
    destination=run.HERE/'results';destination.mkdir(exist_ok=True)
    (destination/'formal-data.json').write_text(json.dumps(answer,ensure_ascii=False,indent=2),encoding='utf-8')
    lines=['# 独立基准实测','',('状态：完整批次均已结束。' if complete else '状态：运行中，仅为部分结果，不作为最终结论。'),'',
           f"数据批次：`{args.old}` / `{args.new}`；系统 `{environments['new']['platform']}`；CPU `{environments['new']['processor']}`。本次实测母机为i9-13900KF、24核32线程、约64GiB内存。", '',
           f"主表旧版每项{environments['old']['repeats']}次、新版每项{environments['new']['repeats']}次真实编码。最终TIFF/noise另补2次，非受影响v3三轮时间单列；不混用版本来扩大最终重复次数。",'',
           'SSIMULACRA2 为评分，不是保真百分比。以下门槛比较要求整图≥65、局部≥57，透明双底色、尺寸、帧数、精度及动画时序均有效。','',
           '|方法|样本|成功|损坏拒绝|策略拒绝|有效输入失败|像素完全相等|门槛通过|API p50秒|API p95秒|进程树峰值提交MiB|','|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|']
    lead=[]
    for key,kind,title in [('old-lossy__smart','strict_score_within_1','智能：整图分差≤1且双方局部达标'),
                           ('old-lossless__lossless','exact_decoded_pixels_all_frames','严格无损：逐帧像素及显示空间相等')]:
        value=comparisons.get(key,{}).get(kind,{})
        if value.get('count') and value['old_total_bytes']:
            saving=100*(1-value['new_total_bytes']/value['old_total_bytes'])
            lead.append(f"- {title}的{value['count']}张：{value['old_total_bytes']:,}→{value['new_total_bytes']:,}B，减少{saving:.2f}%。")
    if lead:lines[4:4]=lead+['']
    for method,data in summaries.items():
        ok=data['unique_samples']-len(data['errors'])
        failures=len(data['valid_input_encoding_failure'])+len(data['worker_failure'])
        lines.append(f"|{method}|{data['unique_samples']}|{ok}|{len(data['invalid_input_rejection'])}|{len(data['expected_policy_rejection'])}|{failures}|{data['exact']}|{data['quality_floor_passed']}|{data.get('encode_p50_s',0):.3f}|{data.get('api_total_p95_s',0):.3f}|{data['tree_peak_commit_mib']:.1f}|")
    lines+=['','成功数量按独立样本计，含保持原图；错误含损坏输入和不支持的跨格式/动画策略拒绝。时间分位只汇总成功编码；各方法输入适用范围不同，不能把此表不同语料的中位数直接相除当加速比。早期旧版首批内存缺少Job项，JSON逐项保留null与已测数量；不推断缺测值。',
            '','像素相等列还要求显示空间相等（统一方向/ICC/gamma后误差为0）。全部逐帧相等的子集与仅达到共同门槛的有损子集分开。','']
    lines+=['旧/直接基准的固定q90 MozJPEG控制组使用4.0.3（SHA256 `dac0b9d64f660a150ef03a6137836592528c30fc3fd5e39511c2cff7a8206ae1`）；最终产品使用4.1.5（`bd22c930fe596fa9d78eaa85a3e6d77c42bedd5a6d540d687ec52f87479f992a`）。二者是不同版本/配置对照，不把固定q值等同画质。前后SSIMULACRA2/Butteraugli二进制哈希一致。','']
    for name,data in comparisons.items():
        lines+=['',f'## {name}','', '|比较口径|样本数|旧版总字节|新版总字节|','|---|---:|---:|---:|']
        labels={'strict_score_within_1':'整图分差≤1且局部达标','shared_floor_65_local57':'共享65/57门槛（非同评分）','exact_decoded_pixels_all_frames':'逐帧像素及显示相等'}
        for kind,value in data.items():lines.append(f"|{labels[kind]}|{value['count']}|{value['old_total_bytes']}|{value['new_total_bytes']}|")
        lines+=['','严格评分差≤1的样本（两者均达局部门槛）：','', '|样本|旧字节|新字节|旧整图/局部|新整图/局部|','|---|---:|---:|---|---|']
        for r in data['strict_score_within_1']['rows']:
            lines.append(f"|{r['sample_id']}|{r['old_bytes']}|{r['new_bytes']}|{r['old_score']:.2f}/{r['old_local']:.2f}|{r['new_score']:.2f}/{r['new_local']:.2f}|")
    if answer.get('v3_unaffected_three_repeat'):
        lines+=['','## 非受影响场景的三轮时间','', '历史冻结版本v3的26个源（排除本次修正的普通多页TIFF与noise）每方法3次。该版本身份与全部helper哈希见JSON，不能当作最终v4全量三轮。仅成功编码纳入分位，含2个损坏输入但其拒绝时间不进入API分位。','',
                '|方法|成功编码次数|v3 API p50秒|v3 API p95秒|','|---|---:|---:|---:|']
        for method,value in answer['v3_unaffected_three_repeat']['summary'].items():
            lines.append(f"|{method}|{value['successful']}|{value['encode_p50_s']:.3f}|{value['encode_p95_s']:.3f}|")
    if answer.get('batches'):
        lines+=['','## 真实顺序批吞吐','', '同一进程顺序处理5张固定图片（JPEG风景、人像、代码、透明图标、渐变），重复3批。生产内部质量检查在计时内，独立外部指标不在计时内；包含输出/源哈希核验开销。','',
                '|方法|每批秒数 p50|每批秒数 p95|中位图/秒|全树峰值提交MiB|','|---|---:|---:|---:|---:|']
        for _,value in answer['batches'].items():
            speed=run.percentile([r['files_per_s'] for r in value['rows']],.5)
            lines.append(f"|{value['method']}|{value['batch_wall_p50_s']:.3f}|{value['batch_wall_p95_s']:.3f}|{speed:.2f}|{value['tree_peak_commit_mib']:.1f}|")
    if answer.get('affected_three_repeat_timings'):
        lines+=['','## 最终受影响场景的三轮','', 'v4主批1次与同版本补测2次合计3次，全部重新执行编码与生产质量检查，仅复用哈希相同的外部评分。TIFF转JPEG按策略拒绝，未作为有效输入失败。','',
                '|样本|方法|成功/总次数|API p50秒|API p95秒|','|---|---|---:|---:|---:|']
        for name,values in answer['affected_three_repeat_timings'].items():
            for method,value in values.items():
                a,b=value['encode_p50_s'],value['encode_p95_s']
                times=f'{a:.3f}|{b:.3f}' if a is not None and b is not None else '-|-'
                lines.append(f"|{name}|{method}|{value['successful']}/{value['runs']}|{times}|")
    lines+=['','## 同格式智能逐样本','', '|样本|旧有损字节|智能字节|旧整图/局部|智能整图/局部|','|---|---:|---:|---|---|']
    if 'old-lossy' in unique and 'smart' in unique:
        def score(row):
            a,b=row.get('ssimulacra2_min'),row.get('ssimulacra2_roi_min')
            return f'{a:.2f}/{b:.2f}' if a is not None and b is not None else row.get('status','-')
        for name in sorted(unique['old-lossy'].keys()&unique['smart'].keys()):
            a,b=unique['old-lossy'][name],unique['smart'][name]
            lines.append(f"|{name}|{a.get('output_bytes','-')}|{b.get('output_bytes','-')}|{score(a)}|{score(b)}|")
    if mobile:
        lines+=['','## 真实手机原片补测','', '该组独立于28样本主批，每方法仅1次，不参与主批时间分位和等评分子集。两张原件均CC0，来源与SHA见补测JSON，EXIF分别为iPhone13与iPhone5s。补测时核心JPEG策略与最终版一致，后续PNG抖动重试修正不影响这些JPEG输入。','',
                '|样本|方法|输入字节|输出字节|独立整图/局部|全帧相等|','|---|---|---:|---:|---|---|']
        for r in mobile:
            a,b=r.get('ssimulacra2_min'),r.get('ssimulacra2_roi_min');q=f'{a:.2f}/{b:.2f}' if a is not None and b is not None else r.get('status','-')
            lines.append(f"|{r['sample_id']}|{r['method']}|{r['input_bytes']}|{r.get('output_bytes','-')}|{q}|{bool(exact_display(r))}|")
        lines+=['','iPhone13实际为二帧MPO，智能/严格均保留全部原字节，体积不变；旧有损拒绝。iPhone5s智能体积更小但分数低于旧版（约67.73对81.66），属于质量取舍，不能宣称同画质收益。','']
    if (destination/'format-supplement.json').is_file():
        lines+=['','显式WebP/AVIF的相同输入、相同输出格式另见[格式转换补测](format-supplement.json)（12行，逐项alpha误差0）。WebP代码截图旧34,384B/66.998→新16,838B/100，透明图标旧5,938B/81.30→新1,650B/100；AVIF人像旧44,727B/85.30→新20,543B/70.49，后者包含质量取舍。补测复现脚本为上级`tools/format_benchmark.py`，不混入28样本主批统计。','']
    if (destination/'comparisons.json').is_file():
        lines+=['','## 原尺寸局部对照','', '以下仅为公开风景和生成代码截图，三列依次为原图、旧有损、新智能。实际裁切坐标、字节和该区域独立分写在图中；点击图片以1:1检查像素。图像与指标均直接取正式产物。','',
                '![公开风景原尺寸局部](landscape-comparison.png)','', '![代码截图原尺寸局部](code-screenshot-comparison.png)','', '裁切数据与SHA见[comparisons.json](comparisons.json)。','']
        lines+=['代码样本原图的docstring中文因等宽字体缺字显示为方框，这组局部仅验证拉丁字母、标点和语法着色，不能证明中文笔画清晰度；中文显示请看软件/网页样本。','']
    lines+=['','完整逐样本数据、异常、各样本时间分位及全部对照见 [formal-data.json](formal-data.json)。实际整批吞吐另见 batch JSON；上表 API 时间不含独立指标运行和冷启动。测试范围、许可、指标限制见 [README](../README.md)，探索调参过程见 [CALIBRATION](../CALIBRATION.md)。','']
    (destination/'REPORT.md').write_text('\n'.join(lines),encoding='utf-8')


if __name__=='__main__':main()
