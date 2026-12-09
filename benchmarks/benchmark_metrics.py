"""Independent decoded-image measurements, separate from the encoder's own gate."""
from io import BytesIO
from pathlib import Path
import math
import re
import subprocess
import tempfile
import time

import numpy as np
from PIL import Image, ImageOps, ImageCms
from skimage.metrics import structural_similarity


def normalise(path):
    with Image.open(path) as original:
        image = ImageOps.exif_transpose(original)
        alpha = image.convert("RGBA").getchannel("A")
        warnings = []
        if image.info.get("icc_profile"):
            try:
                rgb = ImageCms.profileToProfile(image.convert("RGB") if image.mode != "CMYK" else image,
                    BytesIO(image.info["icc_profile"]), ImageCms.createProfile("sRGB"), outputMode="RGB")
            except ImageCms.PyCMSError as exc:
                rgb = image.convert("RGB")
                warnings.append("ICC conversion failed: " + str(exc))
        else:
            rgb = image.convert("RGB")
            gamma = image.info.get("gamma")
            chromaticity = image.info.get("chromaticity")
            standard = (.3127,.329,.64,.33,.30,.60,.15,.06)
            if gamma and 0 < gamma < 10 and (not chromaticity or max(abs(a-b) for a,b in zip(chromaticity,standard)) < .001):
                # Independent PNG gAMA display normalisation, before applying sRGB transfer.
                linear = np.power(np.asarray(rgb,dtype=np.float64)/255.,1./gamma)
                encoded = np.where(linear <= .0031308,12.92*linear,1.055*np.power(linear,1/2.4)-.055)
                rgb = Image.fromarray(np.clip(np.rint(encoded*255),0,255).astype(np.uint8))
            elif gamma and chromaticity:
                warnings.append("PNG has non-sRGB chromaticities; independent colour comparison is not calibrated")
        rgb.putalpha(alpha)
        return rgb, warnings


def frame_integrity(source, output):
    with Image.open(source) as first, Image.open(output) as second:
        count = getattr(first, "n_frames", 1)
        frame_count_equal = count == getattr(second, "n_frames", 1)
        result = {"frame_count_equal": frame_count_equal, "source_frames": count,
                  "output_frames": getattr(second, "n_frames", 1), "pixels_exact": frame_count_equal,
                  "timing_equal": count == 1 or first.info.get("loop") == second.info.get("loop"), "precision_equal": True}
        if not frame_count_equal:
            return result
        for index in range(count):
            first.seek(index);second.seek(index)
            high = first.mode in ("I", "I;16", "I;16L", "I;16B", "F", "CMYK")
            if high:
                result["precision_equal"] &= first.mode == second.mode
            same = first.size == second.size and ((first.mode == second.mode and first.tobytes() == second.tobytes()) if high
                else first.convert("RGBA").tobytes() == second.convert("RGBA").tobytes())
            result["pixels_exact"] &= same
            if first.format == "TIFF":
                bits=first.tag_v2.get(258)
                result["precision_equal"] &= bits == getattr(second,'tag_v2',{}).get(258)
                if bits and max(bits if isinstance(bits,tuple) else (bits,)) > 8:
                    # Pillow decodes 16-bit RGB TIFF as RGB8. Use independent native-depth decoding.
                    import tifffile
                    if second.format != 'TIFF':
                        result['pixels_exact']=False
                    else:
                        with tifffile.TiffFile(source) as aa,tifffile.TiffFile(output) as bb:
                            result['pixels_exact'] &= np.array_equal(aa.pages[index].asarray(),bb.pages[index].asarray())
            if count > 1:
                result["timing_equal"] &= first.info.get("duration", 0) == second.info.get("duration", 0)
        return result


def score_tool(binary, first, second):
    run = subprocess.run([str(binary), str(first), str(second)], capture_output=True, timeout=90,
                         creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
    if run.returncode:
        raise RuntimeError(run.stderr.decode("utf-8", "replace")[-400:])
    values = re.findall(r"(?m)^\s*(-?(?:\d+(?:\.\d*)?|\.\d+)(?:[eE][-+]?\d+)?)", run.stdout.decode("utf-8", "replace"))
    if not values:
        raise RuntimeError("No numeric metric output: " + run.stdout.decode("utf-8", "replace")[-200:])
    return float(values[0])


def evaluate(source, output, sample, tools, cache):
    started = time.perf_counter()
    integrity = frame_integrity(source, output)
    first, warning1 = normalise(source)
    second, warning2 = normalise(output)
    answer = {**integrity, "warnings": warning1 + warning2, "visual_size_equal": first.size == second.size}
    if first.size != second.size:
        answer["external_quality_s"] = time.perf_counter() - started
        return answer
    a = np.asarray(first, dtype=np.uint8);b = np.asarray(second, dtype=np.uint8)
    answer["alpha_mae"] = float(np.abs(a[:,:,3].astype(np.float32)-b[:,:,3]).mean())
    backgrounds = ("white", "black") if a[:,:,3].min() < 255 else ("white",)
    ssim_scores, roi_scores, perceptual, local_perceptual, butter = [], [], [], [], []
    with tempfile.TemporaryDirectory(prefix="quality-", dir=cache) as temporary:
        temporary=Path(temporary)
        for background in backgrounds:
            aa=Image.new("RGBA",first.size,background);aa.alpha_composite(first);aa=aa.convert("RGB")
            bb=Image.new("RGBA",second.size,background);bb.alpha_composite(second);bb=bb.convert("RGB")
            x=np.asarray(aa);y=np.asarray(bb)
            delta=x.astype(np.float32)-y
            mse=float(np.square(delta).mean())
            answer.setdefault("psnr_db", []).append(None if mse == 0 else 10*math.log10(255*255/mse))
            answer.setdefault("max_abs_error", []).append(int(np.abs(delta).max()))
            answer.setdefault("p99_abs_error", []).append(float(np.quantile(np.abs(delta),.99)))
            if min(first.size) < 11:
                continue
            ssim, field=structural_similarity(x,y,data_range=255,channel_axis=2,gaussian_weights=True,
                sigma=1.5,use_sample_covariance=False,full=True)
            ssim_scores.append(float(ssim))
            # Fixed 128-pixel non-overlapping tiles prevent large flat regions hiding small bad areas.
            field=field.mean(axis=2);tiles=[]
            for top in range(5, first.height-16, 128):
                for left in range(5, first.width-16, 128):
                    right=min(left+128,first.width-5);bottom=min(top+128,first.height-5)
                    tile=field[top:bottom,left:right]
                    if tile.size:
                        tiles.append((float(tile.mean()),(left,top,right,bottom)))
            if tiles:
                roi_scores.append(min(tile[0] for tile in tiles))
            rois=[]
            for rect in sample.get("rois",[]):
                rois.append(tuple(int(v*dimension) for v,dimension in zip(rect,(first.width,first.height,first.width,first.height))))
            if tiles:
                rois.append(min(tiles,key=lambda tile:tile[0])[1])
            aa_path=temporary/(background+'-ref.png');bb_path=temporary/(background+'-out.png')
            aa.save(aa_path);bb.save(bb_path)
            if tools.get('ssimulacra2'):
                try:perceptual.append(score_tool(tools['ssimulacra2'],aa_path,bb_path))
                except (RuntimeError,subprocess.TimeoutExpired) as exc:answer['warnings'].append('SSIMULACRA2: '+str(exc))
            if tools.get('butteraugli'):
                try:butter.append(score_tool(tools['butteraugli'],aa_path,bb_path))
                except (RuntimeError,subprocess.TimeoutExpired) as exc:answer['warnings'].append('Butteraugli: '+str(exc))
            if rois and tools.get('ssimulacra2'):
                for index,box in enumerate(rois):
                    if min(box[2]-box[0],box[3]-box[1]) < 16:continue
                    ar=temporary/f'{background}-roi-{index}-ref.png';br=temporary/f'{background}-roi-{index}-out.png'
                    aa.crop(box).save(ar);bb.crop(box).save(br)
                    try:local_perceptual.append(score_tool(tools['ssimulacra2'],ar,br))
                    except (RuntimeError,subprocess.TimeoutExpired) as exc:answer['warnings'].append('local SSIMULACRA2: '+str(exc))
    answer['ssim_rgb_min']=min(ssim_scores) if ssim_scores else None
    answer['ssim_tile_min']=min(roi_scores) if roi_scores else None
    answer['ssimulacra2_min']=min(perceptual) if perceptual else None
    answer['ssimulacra2_roi_min']=min(local_perceptual) if local_perceptual else None
    answer['butteraugli_max']=max(butter) if butter else None
    answer['external_quality_s']=time.perf_counter()-started
    return answer
