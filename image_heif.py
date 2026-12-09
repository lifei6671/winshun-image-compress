"""Conservative HEIC still-image admission and decoded-candidate metadata checks."""
from dataclasses import dataclass
from hashlib import sha256
from io import BytesIO
from math import log
import struct

from PIL import Image, ImageCms


@dataclass(frozen=True)
class HeifFacts:
    safe_to_encode: bool
    reason: str
    depth: int | None = None
    nclx: tuple | None = None
    icc_sha256: str | None = None
    size: tuple | None = None
    has_alpha: bool = False
    metadata: frozenset = frozenset()


def require(condition, reason):
    if not condition:
        raise ValueError(reason)


def boxes(data):
    """Walk one bounded BMFF level, keeping the media payload as a zero-copy view."""
    pos = 0
    count = 0
    while pos < len(data):
        count += 1
        require(count <= 512 and len(data)-pos >= 8, "HEIC 容器结构超出支持范围")
        size, kind = struct.unpack_from(">I4s", data, pos)
        header = 8
        if size == 1:
            require(len(data)-pos >= 16, "HEIC 扩展长度缺失")
            size = struct.unpack_from(">Q", data, pos+8)[0]
            header = 16
        elif size == 0:
            size = len(data)-pos
        require(header <= size <= len(data)-pos, "HEIC 数据块长度无效")
        yield kind, data[pos+header:pos+size]
        pos += size


def one_box(entries, kind):
    matches = [value for key,value in entries if key == kind]
    require(len(matches) == 1, "HEIC 必需数据块缺失或重复：" + kind.decode("ascii"))
    return matches[0]


def uint(data, at, length):
    require(at+length <= len(data), "HEIC 字段不完整")
    return int.from_bytes(data[at:at+length], "big")


def _sdr_curve(data):
    """Recognize SDR matrix-shaper TRCs; unclassified curves stay in their source file."""
    if data[:4]==b"curv":
        count=uint(data,8,4)
        require(count<=65536 and len(data)>=12+2*count, "ICC 采样曲线表不完整")
        if count<=1:
            gamma=1 if not count else uint(data,12,2)/256
            return gamma==1 or 1.6<=gamma<=2.8
        values=[v[0]/65535 for v in struct.iter_unpack(">H",data[12:12+2*count])]
    elif data[:4]==b"para":
        kind=uint(data,8,2)
        lengths=(1,3,4,5,7)
        require(kind<len(lengths) and len(data)>=12+lengths[kind]*4,"ICC 参数曲线无效")
        g,a,b,c,d,e,f=(*[v[0]/65536 for v in struct.iter_unpack(">i",data[12:12+lengths[kind]*4])],
                         *([0.]*(7-lengths[kind])))
        if kind==0:
            return g==1 or 1.6<=g<=2.8
        require(g>0 and a>0,"ICC 曲线斜率无效")
        values=[]
        for i in range(129):
            x=i/128
            if kind in (1,2):
                y=(max(0,a*x+b)**g if x>=-b/a else 0)+(c if kind==2 else 0)
            else:
                y=max(0,a*x+b)**g+e if x>=d else c*x+f
            values.append(y)
    else:
        return False
    n=len(values)-1
    midway=values[n//2]
    if not 0<midway<1 or n<2 or any(b<a for a,b in zip(values,values[1:])):
        return False
    gamma=log(midway)/log((n//2)/n)
    def srgb(x):
        return x/12.92 if x<=.04045 else ((x+.055)/1.055)**2.4
    def bt709(x):
        return x/4.5 if x<.081 else ((x+.099)/1.099)**(1/.45)
    curves=[srgb,bt709]
    if abs(gamma-1)<.015 or 1.6<=gamma<=2.8:
        curves.append(lambda x:x**gamma)
    return any(all(abs(y-curve(i/n))<=.008 for i,y in enumerate(values)) for curve in curves)


def icc_sdr_issue(profile: bytes) -> str:
    """Classify ordinary RGB/gray SDR matrix profiles before converting to HEVC."""
    if not profile:
        return ""
    try:
        data=memoryview(profile)
        require(132<=len(data)<=4*1024**2 and uint(data,0,4)==len(data) and data[36:40]==b"acsp",
                "ICC 长度或标识无效")
        require(data[12:16] in (b"mntr",b"scnr",b"spac") and data[16:20] in (b"RGB ",b"GRAY"),
                "此 ICC 类型无法验证为标准 SDR")
        count=uint(data,128,4)
        table_end=132+12*count
        require(1<=count<=512 and table_end<=len(data), "ICC 标签目录无效")
        tags={}
        for i in range(count):
            key,at,size=struct.unpack_from(">4sII",data,132+12*i)
            require(key not in tags and at>=table_end and size>=8 and at+size<=len(data),
                    "ICC 标签重复或超出范围")
            tags[key]=(at,size)
        if b"cicp" in tags:
            at,size=tags[b"cicp"]
            require(size>=12 and data[at:at+4]==b"cicp" and
                    data[at+9] in (1,2,4,5,6,7,8,13,14,15), "ICC 的 HDR 或未知传递函数需保留")
        if b"lumi" in tags:
            at,size=tags[b"lumi"]
            require(size>=20 and data[at:at+4]==b"XYZ " and 0<uint(data,at+12,4)/65536<=203,
                    "ICC 的绝对显示亮度需保留")
        require(not any(k[:3] in (b"A2B",b"B2A",b"D2B",b"B2D") for k in tags),
                "ICC 查找表的动态范围无法可靠评估")
        channels=(b"kTRC",) if data[16:20]==b"GRAY" else (b"rTRC",b"gTRC",b"bTRC")
        require(all(k in tags for k in channels), "ICC 缺少可验证的色调曲线")
        for at,size in {tags[k] for k in channels}:
            require(_sdr_curve(data[at:at+size]), "ICC 含 HDR 或无法可靠验证的色调曲线")
        parsed=ImageCms.ImageCmsProfile(BytesIO(data)).profile
        require(parsed.is_matrix_shaper or data[16:20]==b"GRAY", "ICC 色彩变换无法可靠验证")
        return ""
    except (ValueError,OverflowError,struct.error,OSError,ImageCms.PyCMSError) as exc:
        return str(exc) or "无法验证 ICC 显示配置"


def inspect_items(data, item_type):
    version = uint(data,0,1)
    require(version in (0,1), "未知 HEIC 项目目录版本")
    width = 2 if version == 0 else 4
    count = uint(data,4,width)
    require(1 <= count <= 4, "多图、网格或复合 HEIC 保留原容器")
    items = {}
    for kind, entry in boxes(data[4+width:]):
        require(kind == b"infe" and 12 <= len(entry) <= 4096 and entry[0] in (2,3), "不支持此 HEIC 项目类型")
        length = 2 if entry[0] == 2 else 4
        identifier = uint(entry,4,length)
        require(identifier and identifier not in items and uint(entry,4+length,2)==0,
                "重复的项目编号或受保护的 HEIC 项目")
        category = bytes(entry[6+length:10+length])
        require(category in (item_type, b"Exif", b"mime"), "网格、派生图像或未知 HEIC 项目")
        if category == b"mime":
            # A MIME item carries a name, MIME type and optional content encoding.
            fields = bytes(entry[10+length:]).split(b"\0")
            require(len(fields)>=3 and fields[1]==b"application/rdf+xml" and not any(fields[2:]),
                    "未知或压缩的 HEIC 元数据")
        items[identifier] = category
    require(count == len(items), "HEIC 项目计数不一致")
    return items


def associations(data, props, items):
    version,flags = uint(data,0,1), uint(data,1,3)
    require(version in (0,1) and flags in (0,1), "未知 HEIC 属性关联版本")
    width, index_width = 2+2*version, 1+flags
    count = uint(data,4,4)
    require(count <= len(items), "HEIC 属性关联数无效")
    at, result = 8, {}
    for _ in range(count):
        item = uint(data,at,width)
        total = uint(data,at+width,1)
        at += width+1
        require(item in items and item not in result, "HEIC 属性关联指向未知项目")
        selected = []
        for _ in range(total):
            index = uint(data,at,index_width) & (0x7fff if flags else 0x7f)
            at += index_width
            require(0 < index <= len(props), "HEIC 属性索引无效")
            selected.append(props[index-1])
        result[item] = selected
    require(at == len(data), "HEIC 属性关联尾部异常")
    return result


def item_references(data):
    version = uint(data,0,1)
    require(version in (0,1), "未知 HEIC 引用版本")
    width = 2+2*version
    result = []
    for relation, record in boxes(data[4:]):
        require(relation in (b"cdsc",b"auxl") and uint(record,width,2)==1
                and len(record)==2+width*2, "缩略图、网格、辅助或多目标 HEIC 引用")
        result.append((relation, uint(record,0,width), uint(record,width+2,width)))
    return result


def visible_size(props, coded):
    if b"clap" not in props:
        return coded
    require(len(props[b"clap"])==32, "HEIC 裁切信息无效")
    w, wd, h, hd, x, xd, y, yd = struct.unpack(">IIIIiIiI",props[b"clap"])
    require(wd and hd and xd and yd and w % wd == h % hd == 0, "非整数 HEIC 裁切")
    w,h = w//wd,h//hd
    # libheif pads small or odd-sized HEVC inputs to codec block boundaries.
    # Only remove right/bottom padding. Other crops retain their container.
    require(min(w,h)>0 and 0<=coded[0]-w<64 and 0<=coded[1]-h<64 and
            2*x==(w-coded[0])*xd and 2*y==(h-coded[1])*yd, "HEIC 自定义裁切")
    return w,h


def image_properties(entries, alpha, item_type):
    config_type = b"hvcC" if item_type == b"hvc1" else b"av1C"
    allowed = {config_type,b"ispe",b"pixi",b"colr",b"clap",b"pasp"}
    if alpha:
        allowed.add(b"auxC")
    require(all(k in allowed for k,v in entries), "HEIC 有旋转、镜像、HDR 或未支持的显示属性")
    props = {k:v for k,v in entries if k!=b"colr"}
    require(len(props)==sum(k!=b"colr" for k,v in entries), "HEIC 显示属性重复")
    config = one_box(entries, config_type)
    if item_type == b"hvc1":
        require(len(config)>=23 and config[0]==1, "缺少有效的 HEVC 位深声明")
        depth = 8+(config[17]&7)
        require(depth in (8,10,12) and depth==8+(config[18]&7), "无法可靠读取 HEIC 位深")
        chroma = config[16] & 3
    else:
        require(len(config)>=4 and config[0]==0x81, "缺少有效的 AV1 配置")
        require(not config[2]&0x60, "高位深 AVIF 需要保留原始文件")
        depth = 8
        mono, x, y = (bool(config[2]&bit) for bit in (0x10,0x08,0x04))
        require(x or not y, "AV1 采样声明无效")
        chroma = 0 if mono else (1 if y else (2 if x else 3))
    if alpha:
        require(chroma == 0, "HEIC 透明平面不是单通道")
    if b"pixi" in props:
        p = props[b"pixi"]
        require(len(p)>=6 and uint(p,0,4)==0 and p[4]==(1 if chroma==0 else 3) and len(p)==5+p[4] and all(n==depth for n in p[5:]),
                "HEIC 像素位深声明不一致")
    dimensions = one_box(entries,b"ispe")
    require(len(dimensions)==12 and uint(dimensions,0,4)==0, "HEIC 尺寸声明无效")
    size = visible_size(props,struct.unpack_from(">II",dimensions,4))
    require(min(size)>0, "HEIC 像素尺寸无效")
    if b"pasp" in props:
        h,v = struct.unpack(">II",props[b"pasp"])
        require(h and h==v, "非方形 HEIC 像素")
    nclx = icc = None
    for k,col in entries:
        if k!=b"colr":
            continue
        if col[:4]==b"nclx":
            require(nclx is None and len(col)==11, "HEIC 色彩配置冲突")
            primaries,transfer,matrix,full = struct.unpack_from(">HHHB",col,4)
            require(transfer not in (16,18), "HDR HEIC 需要保留原始容器")
            require(matrix in (0,1,5,6,9) and (matrix!=0 or chroma==3) and (full & 0x7f)==0,
                    "HEIC 色彩矩阵或采样方式无法可靠解释")
            nclx = primaries,transfer,matrix,bool(full&128)
        else:
            require(icc is None and col[:4] in (b"prof",b"rICC") and 132<=len(col)-4<=4*1024**2,
                    "未知或无效的 HEIC ICC")
            profile = col[4:]
            issue = icc_sdr_issue(profile)
            require(not issue, issue)
            icc = sha256(profile).hexdigest()
    if alpha:
        aux = one_box(entries,b"auxC")
        require(len(aux)<=128 and uint(aux,0,4)==0 and bytes(aux[4:]) in (b"urn:mpeg:hevc:2015:auxid:1\x00",
                b"urn:mpeg:mpegB:cicp:systems:auxiliary:alpha\x00"),
                "HEIC 辅助图像不是标准透明平面")
    else:
        require(icc is not None or nclx is not None and nclx[:2]==(1,13),
                "未知 HEIC 色域或传递函数")
    return depth, nclx, icc, size


def _inspect_still(raw, item_type):
    try:
        top = list(boxes(memoryview(raw)))
        require(all(k in (b"ftyp",b"meta",b"mdat",b"free",b"skip",b"wide") for k,v in top),
                "序列、附加媒体或未知 HEIC 顶层结构")
        ftyp = one_box(top,b"ftyp")
        brands = (b"heic",b"heix") if item_type==b"hvc1" else (b"avif",)
        require(8 <= len(ftyp) <= 4096 and len(ftyp)%4==0 and
                any(bytes(ftyp[i:i+4]) in brands for i in range(0,len(ftyp),4) if i!=4),
                "不是支持的 HEVC 静态 HEIC")
        meta_box = one_box(top,b"meta")
        require(uint(meta_box,0,4)==0, "未知 HEIC meta 版本")
        meta = list(boxes(meta_box[4:]))
        require(any(k==b"mdat" and len(v) for k,v in top) and one_box(meta,b"hdlr")[8:12]==b"pict"
                and len(one_box(meta,b"iloc"))>=8, "HEIC 图像数据或位置声明不完整")
        require(all(k in (b"hdlr",b"iloc",b"iinf",b"pitm",b"iprp",b"iref",b"idat",b"free")
                    for k,v in meta), "未知 HEIC 元数据结构")
        primary = one_box(meta,b"pitm")
        require(primary[0] in (0,1) and len(primary)==6+2*primary[0], "HEIC 主图编号无效")
        pid = uint(primary,4,len(primary)-4)
        items = inspect_items(one_box(meta,b"iinf"),item_type)
        require(items.get(pid)==item_type, "HEIC 主图不是独立 HEVC 图像")
        iprp = list(boxes(one_box(meta,b"iprp")))
        require(all(k in (b"ipco",b"ipma") for k,v in iprp), "未知 HEIC 属性结构")
        props = list(boxes(one_box(iprp,b"ipco")))
        assoc = associations(one_box(iprp,b"ipma"),props,items)
        require(pid in assoc, "HEIC 主图缺少属性关联")
        depth,nclx,icc,size = image_properties(assoc[pid],False,item_type)
        refs_boxes=[v for k,v in meta if k==b"iref"]
        require(len(refs_boxes)<=1, "重复 HEIC 引用目录")
        refs = item_references(refs_boxes[0]) if refs_boxes else []
        has_alpha = False
        metadata = set()
        expected = set()
        for item,kind in items.items():
            if item==pid:
                continue
            if kind==item_type:
                require(not has_alpha and item in assoc, "HEIC 包含多个图像")
                ad,_,_,az = image_properties(assoc[item],True,item_type)
                require(ad==depth and az==size,"HEIC 透明平面位深或尺寸不一致")
                has_alpha = True
                expected.add((b"auxl",item,pid))
            else:
                require(kind not in metadata and not assoc.get(item), "重复或复合 HEIC 元数据")
                metadata.add(kind)
                expected.add((b"cdsc",item,pid))
        require(set(refs)==expected and len(refs)==len(expected), "HEIC 项目引用不完整或含附加图层")
        return HeifFacts(True,"",depth,nclx,icc,size,has_alpha,frozenset(metadata))
    except (IndexError,struct.error,ValueError) as exc:
        return HeifFacts(False,str(exc) or "无法确认 HEIC 容器结构")


def inspect_heif(raw: bytes) -> HeifFacts:
    """Admit one HEVC primary with at most standard alpha, EXIF and plain XMP."""
    return _inspect_still(raw,b"hvc1")


def avif_to_heic_issue(raw, image):
    """Restrict conversions to a single explicitly identified SDR AV1 still."""
    facts = _inspect_still(raw,b"av01")
    if not facts.safe_to_encode:
        return facts.reason.replace("HEIC","AVIF").replace("HEVC","AV1")
    if (image.format!="AVIF" or getattr(image,"n_frames",1)!=1 or image.size!=facts.size or
            ("A" in image.getbands())!=facts.has_alpha or image.getexif().get(274,1)!=1):
        return "AVIF 方向、图层或尺寸无法验证"
    profile = image.info.get("icc_profile")
    if (sha256(profile).hexdigest() if profile else None)!=facts.icc_sha256:
        return "AVIF 的 ICC 配置与解码结果不一致"
    if bool(image.info.get("exif")) != (b"Exif" in facts.metadata) or bool(image.info.get("xmp")) != (b"mime" in facts.metadata):
        return "AVIF 解码器未能保留 EXIF 或 XMP"
    xmp = image.info.get("xmp") or b""
    if _gain_map(xmp):
        return "AVIF 包含增益图元数据"
    return ""


def _gain_map(xmp):
    xmp = xmp.encode() if isinstance(xmp,str) else xmp
    return any(tag in xmp.lower() for tag in (b"hdrgm:",b"hdr-gain-map",b"hdrgainmap",b"gainmap:"))


def heif_source_issue(image, facts: HeifFacts) -> str:
    """Cross-check the item graph against the primary surface reported by libheif."""
    info = image.info
    protected = []
    if tiling := info.get("tiling"):
        protected.append(f"{tiling['num_columns']}×{tiling['num_rows']} 网格")
    if getattr(image, "n_frames", 1) > 1:
        protected.append("多张图像")
    if info.get("original_orientation") not in (None, 1) or image.getexif().get(274, 1) != 1:
        protected.append("原始方向")
    for name, label in (("aux","辅助图层"), ("depth_images","深度图"), ("thumbnails","缩略图"),
                        ("metadata","附加元数据")):
        if info.get(name):
            protected.append(label)
    for key, label in (("content_light_level","亮度元数据（CLLI）"),
                       ("mastering_display_colour_volume","母版显示元数据（MDCV）"),
                       ("ambient_viewing_environment","环境光元数据"),
                       ("nominal_diffuse_white_luminance","白点亮度元数据")):
        if info.get(key) is not None:
            protected.append(label)
    if protected:
        return "HEIC 含" + "、".join(protected)
    if not facts.safe_to_encode:
        return facts.reason
    if (image.format!="HEIF" or image.size!=facts.size or info.get("bit_depth")!=facts.depth or
            ("A" in image.getbands())!=facts.has_alpha):
        return "HEIC 解码尺寸、位深、图层与容器不一致"
    data=info.get("icc_profile")
    if (sha256(data).hexdigest() if data else None)!=facts.icc_sha256:
        return "HEIC 的 ICC 配置与解码结果不一致"
    if not data and facts.nclx:
        profile=info.get("nclx_profile") or {}
        if tuple(profile.get(k) for k in ("color_primaries","transfer_characteristics",
                    "matrix_coefficients","full_range_flag"))!=facts.nclx:
            return "HEIC 的 NCLX 配置与解码结果不一致"
    if bool(info.get("exif")) != (b"Exif" in facts.metadata) or bool(info.get("xmp")) != (b"mime" in facts.metadata):
        return "HEIC 解码器未能保留 EXIF 或 XMP"
    xmp=info.get("xmp") or b""
    if _gain_map(xmp):
        return "HEIC 包含增益图元数据"
    return ""


def verify_heif_candidate(source_image, encoded_bytes, source_facts=None, *, decoded=None):
    """Confirm the encoded container and its decoded metadata before the pixel quality gate."""
    target = inspect_heif(encoded_bytes)
    if not target.safe_to_encode:
        return False
    if decoded is None:
        try:
            with Image.open(BytesIO(encoded_bytes)) as check:
                check.load()
                return _matches(source_image,source_facts,check,target)
        except (OSError, ValueError, EOFError):
            return False
    return _matches(source_image,source_facts,decoded,target)


def _matches(source, facts, check, target):
    if heif_source_issue(check,target):
        return False
    if source.format!="HEIF":
        # Search compares the prepared source against actual orientation, ICC, alpha and pixels.
        return True
    if facts is None or heif_source_issue(source,facts):
        return False
    if facts!=target:
        return False
    return all(source.info.get(key)==check.info.get(key) for key in ("exif","xmp","icc_profile"))

