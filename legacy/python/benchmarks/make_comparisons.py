"""Scientific pixel-crop contact sheets from public formal artifacts, never private images."""
import argparse
import json
from pathlib import Path
import tempfile
import run
from PIL import Image,ImageDraw,ImageFont
from benchmark_metrics import normalise,score_tool


def main():
    p=argparse.ArgumentParser();p.add_argument('--old',default='baseline-final');p.add_argument('--new',default='smart-final-v4');args=p.parse_args()
    samples={r['id']:r for r in json.loads((run.HERE/'samples.json').read_text(encoding='utf-8'))}
    records={}
    for label,identity in [('old',args.old),('new',args.new)]:
        rows=[json.loads(s) for s in (run.CACHE/'runs'/identity/'records.jsonl').read_text(encoding='utf-8').splitlines()]
        records[label]={r['sample_id']:r for r in rows if r['repeat']==0 and r['method']==('old-lossy' if label=='old' else 'smart')}
    output=run.HERE/'results';output.mkdir(exist_ok=True)
    font=ImageFont.truetype('C:/Windows/Fonts/msyh.ttc',20);small=ImageFont.truetype('C:/Windows/Fonts/msyh.ttc',17)
    evidence=[]
    for name,box in [('landscape',(600,240,1112,496)),('code-screenshot',(70,80,582,336))]:
        sample=samples[name]
        if 'private' in sample['features']:raise RuntimeError('Private sample is forbidden in contact sheets')
        source=Path(sample['path']);old=records['old'][name];new=records['new'][name]
        if old['source_sha256']!=sample['sha256'] or new['source_sha256']!=sample['sha256']:raise RuntimeError('Different source identity')
        paths=[source,Path(old['output']),Path(new['output'])]
        images=[]
        for path in paths:
            image,warnings=normalise(path)
            if warnings:raise RuntimeError(str(warnings))
            if image.size[0]<box[2] or image.size[1]<box[3]:raise RuntimeError('Invalid crop')
            images.append(image.convert('RGB'))
        canvas=Image.new('RGB',(1632,686),'white');d=ImageDraw.Draw(canvas)
        d.text((24,16),f'{name}  原尺寸局部 1:1（打开PNG查看原始像素）',font=font,fill='#202020')
        d.text((24,51),f'裁切坐标 x={box[0]}, y={box[1]}, w={box[2]-box[0]}, h={box[3]-box[1]}；下方局部未缩放',font=small,fill='#606060')
        overview=images[0].copy();overview.thumbnail((512,170));canvas.paste(overview,(24,89))
        scale=overview.width/images[0].width
        d.rectangle(tuple(v*scale+offset for v,offset in zip(box,(24,89,24,89))),outline='#e5484d',width=2)
        d.text((560,112),'红框标出原图中的局部位置。',font=font,fill='#202020')
        d.text((560,147),'对照来自正式输出；SSIMULACRA2评分不是百分比。',font=small,fill='#606060')
        data={'sample_id':name,'crop_box':box,'source_sha256':sample['sha256'],'old_run':args.old,'new_run':args.new,'columns':[]}
        with tempfile.TemporaryDirectory(dir=run.CACHE) as tmp:
            tmp=Path(tmp);crops=[]
            for index,image in enumerate(images):
                path=tmp/f'{index}.png';image.crop(box).save(path);crops.append(path)
            for index,(label,path,record) in enumerate(zip(['原图','旧版有损 auto/q80','新版智能 auto'],paths,[None,old,new])):
                score=100 if index==0 else score_tool(run.TOOLS['ssimulacra2'],crops[0],crops[index])
                x=24+index*536
                d.text((x,282),label,font=font,fill='#202020')
                d.text((x,316),f'整图 {path.stat().st_size:,} B   该局部评分 {score:.2f}',font=small,fill='#606060')
                canvas.paste(images[index].crop(box),(x,360))
                data['columns'].append({'label':label,'full_bytes':path.stat().st_size,'output_sha256':run.sha(path),'crop_ssimulacra2':score})
        attribution='Hannes Röst / Fronalpstock big, CC BY-SA 3.0；缩放、裁切与对照排版' if name=='landscape' else '代码截图为可复现生成样本，GPL-3.0-or-later'
        d.text((24,642),attribution,font=small,fill='#606060')
        destination=output/(name+'-comparison.png');canvas.save(destination)
        data['figure']=destination.name;data['figure_sha256']=run.sha(destination);evidence.append(data)
    (output/'comparisons.json').write_text(json.dumps(evidence,ensure_ascii=False,indent=2),encoding='utf-8')


if __name__=='__main__':main()
