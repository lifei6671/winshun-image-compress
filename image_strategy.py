"""Search over a bounded set of independent encodes, retaining verified winners."""
from dataclasses import asdict, dataclass
from io import BytesIO
import time
import os
import tempfile

from PIL import Image

import image_codecs as codec
from image_inputs import metadata, png_options, prepare, png_chunks, aspect, physical_dpi, heic_metadata, carries_srgb_nclx, srgb_profile
from image_quality import Evaluator, analyze
from image_safety import ImageError, check_cancel, verify_lossless


@dataclass(frozen=True)
class Policy:
    quality: int
    limits: tuple
    attempts: int
    seconds: int


def policy(options):
    if options.mode == "lossless":
        return Policy(95, (1, 1, 0, 0), 1, 18)
    if options.mode == "high":
        return Policy(90, (.985, .951, 22, 3), 6, 18)
    if options.mode == "extreme":
        return Policy(61, (.93, .84, 54, 18), 6, 12)
    if options.mode == "lossy":
        q = options.quality
        return Policy(q, (.92 + .00065*q, .81 + .0015*q, round(58 - .36*q), max(2, round(23-.2*q))), 5, 12)
    return Policy(80, (.967, .915, 34, 8), 6, 12)


class Search:
    def __init__(self, original, target, raw, options, cancel, checkpoint, deadline, heif_facts=None):
        self.heif_facts = heif_facts
        self.precision = None
        self.original = original
        self.target = target
        self.raw = raw
        self.settings = policy(options)
        self.options = options
        self.cancel = cancel
        self.checkpoint = checkpoint
        self.deadline = deadline
        self.tools = codec.capabilities()
        self.best = None
        self.note = ""
        self.evaluator = None
        self.metrics = {"attempts": 0, "encode_s": 0., "quality_s": 0., "score": None}
        self.failures = []
        self.chunks = png_chunks(raw) if original.format == "PNG" else {}
        if original.format == target:
            self.retain(raw, "保留原始内容", None)

    def retain(self, data, note, score):
        self.best, self.note = data, note
        self.metrics["score"] = score
        if self.checkpoint:
            self.checkpoint(data, note, dict(self.metrics))

    def available(self):
        check_cancel(self.cancel)
        return self.metrics["attempts"] < self.settings.attempts and time.monotonic() < self.deadline

    def try_one(self, encode, note, exact=False):
        if not self.available():
            return None
        self.metrics["attempts"] += 1
        start = time.monotonic()
        try:
            try:
                data = encode()
            finally:
                self.metrics["encode_s"] += time.monotonic() - start
            if self.best is not None and len(data) >= len(self.best):
                return None
            check_cancel(self.cancel)
            start = time.monotonic()
            try:
                if exact:
                    if not verify_lossless(self.original, data, self.raw):
                        return False
                    if self.heif_facts and self.target != "HEIF":
                        with Image.open(BytesIO(data)) as decoded:
                            if not self.check_metadata(decoded):
                                return False
                    if self.target == "HEIF":
                        from image_heif import verify_heif_candidate
                        with Image.open(BytesIO(data)) as decoded:
                            if (decoded.info.get("bit_depth") != 8 or not verify_heif_candidate(
                                    self.original, data, self.heif_facts, decoded=decoded)
                                    or not self.check_metadata(decoded)):
                                return False
                    score = None
                else:
                    with Image.open(BytesIO(data)) as dec:
                        dec.load()
                        if self.original.format == self.target == "PNG" and self.chunks != png_chunks(data):
                            return False
                        if self.target == "HEIF":
                            from image_heif import verify_heif_candidate
                            reference = self.original if self.heif_facts else self.work
                            if not verify_heif_candidate(reference, data, self.heif_facts, decoded=dec):
                                return False
                            if not self.precision and dec.info.get("bit_depth") != 8:
                                return False
                        if not self.check_metadata(dec):
                            return False
                        if self.evaluator is None:
                            gamma = (self.original.info.get("gamma") if self.target == "PNG" and
                                     not self.data.get("icc_profile") and "srgb" not in self.original.info else None)
                            self.evaluator = Evaluator(self.work, self.data.get("icc_profile"), self.features, gamma)
                        score = self.evaluator.evaluate(dec)
                    if not score.meets(self.settings.limits):
                        return False
                    report = asdict(score)
                    if self.precision:
                        native = self.precision.evaluate(data, self.options.mode, self.options.quality)
                        if native is None:
                            return False
                        report["native_precision"] = native
                    if not self.tools["ssimulacra2"]:
                        mode = self.options.mode
                        if mode == "lossy":
                            mode = "high" if self.options.quality >= 88 else ("extreme" if self.options.quality < 65 else "smart")
                        guarded = {"high":(.995,.951,5,3), "smart":(.99,.97,34,8),
                                   "extreme":(.98,.88,40,18)}[mode]
                        if not score.meets(guarded):
                            return False
                    if self.tools["ssimulacra2"] and min(self.work.size) * min(1,(4_000_000/(self.work.width*self.work.height))**.5) >= 8:
                        perceptual, detail = self.evaluator.perceptual(self.scratch, self.cancel, self.deadline)
                        report.update(ssimulacra2=perceptual, ssimulacra2_detail=detail)
                        floor = {"smart":65, "high":80, "extreme":48}.get(self.options.mode,
                                    35 + .45*self.options.quality)
                        if not perceptual >= floor or (detail is not None and not detail >= floor-8):
                            return False
            finally:
                if self.evaluator is not None:
                    self.evaluator.candidate_planes = ()
                self.metrics["quality_s"] += time.monotonic() - start
            self.retain(data, note, report if score else None)
            return True
        except (ImageError, OSError, RuntimeError, ValueError) as exc:
            self.failures.append(str(exc))
            return False

    def check_metadata(self, decoded):
        ref_aspect = aspect(self.original)
        if self.original.getexif().get(274) in (5, 6, 7, 8):
            ref_aspect = 1 / ref_aspect
        if abs(aspect(decoded) - ref_aspect) > .01 * ref_aspect:
            return False
        if self.target == "HEIF" or self.heif_facts:
            dpi = physical_dpi(self.original)
            if dpi:
                if self.options.mode != "lossless" and self.original.getexif().get(274) in (5, 6, 7, 8):
                    dpi = dpi[::-1]
                other = physical_dpi(decoded)
                if not other or any(abs(a-b) > .51 for a,b in zip(dpi, other)):
                    return False
        for key in ("icc_profile", "exif", "xmp"):
            expected = self.data.get(key)
            if expected:
                actual = decoded.info.get(key)
                if key == "xmp" and not actual:
                    actual = decoded.info.get("XML:com.adobe.xmp")
                if isinstance(actual, str):
                    actual = actual.encode()
                if isinstance(expected, str):
                    expected = expected.encode()
                if actual != expected:
                    return False
        return True

    def try_lossless(self):
        if not self.available():
            return
        self.data = metadata(self.original)
        if self.target == "HEIF":
            self.data = heic_metadata(self.original, self.data)
        elif carries_srgb_nclx(self.original):
            self.data["icc_profile"] = srgb_profile()
        args = (self.original, self.target, self.raw, self.data, self.chunks,
                self.tools, self.cancel, self.deadline, self.options.mode == "lossless")
        note = {"PNG":"PNG 无损优化", "JPEG":"JPEG 系数无损优化", "GIF":"GIF 帧无损优化", "HEIF":"HEIC 逐像素验证无损转换"}.get(self.target,"无损优化")
        self.try_one(lambda: codec.lossless(*args)[0], note, exact=True)

    def run(self):
        if self.original.format == self.target == "PNG" and (
                self.original.mode == "P" or self.chunks.keys() & {b"bKGD", b"sBIT", b"hIST"}):
            self.try_lossless()
            return self.best, self.note
        if self.heif_facts and self.heif_facts.depth > 8:
            from image_heif_precision import PrecisionHEIC
            self.precision = PrecisionHEIC.open(self.raw, self.heif_facts)
            if self.precision is None:
                raise ImageError("无法全精度验证此高位深 HEIC")
        self.work, self.data = prepare(self.original, self.target)
        if self.target == "HEIF":
            self.data = heic_metadata(self.original, self.data, transpose=True)
        self.features = analyze(self.work)
        self.metrics["kind"] = self.features.kind
        with tempfile.TemporaryDirectory() as self.scratch:
            {"PNG": self.png, "JPEG": self.jpeg, "WEBP": self.webp, "AVIF": self.avif, "HEIF": self.heic}[self.target]()
        if self.best is None:
            hint = next((s for s in self.failures if s), "")
            raise ImageError("没有满足显示语义及画质要求的候选结果" + ("：" + hint if hint else ""))
        return self.best, self.note

    def png(self):
        same = self.original.format == "PNG"
        if same:
            self.try_lossless()
        else:
            self.try_one(lambda: codec.save(self.work, "PNG", compress_level=6,
                         **png_options(self.data, {})), "PNG 保真转换")
        q = self.settings.quality
        feat = self.features
        small = feat.colors <= 128
        colors = max(2, min(256, feat.colors)) if small else (192 if q < 75 else 256)
        dither = 0 if small else (.68 if feat.gradient > .3 else .35)
        floor = max(1, q - (42 if feat.kind == "photo" else 32))
        rgba = self.work.convert("RGBA").tobytes()
        def quant(n, d, low):
            return codec.quantize_png(self.work, rgba, n, d, low, q, self.data, self.chunks if same else {})
        def attempt(n, d, low):
            return self.try_one(lambda: quant(n,d,low), f"PNG 调色板 {n} 色，抖动 {d:.2g}")
        first = attempt(colors, dither, floor)
        if not small and self.available():
            if first:
                attempt(max(16,colors//2), max(0,dither-.28), floor)
            elif first is False:
                if feat.kind == "photo" and feat.gradient > .3:
                    # Dithering can destroy local structure in smooth sky even
                    # when the full-image perceptual score improves.
                    retry_dither = .28
                elif feat.kind == "graphic" and feat.edges > .06:
                    retry_dither = max(0,dither-.2)
                else:
                    retry_dither = min(1,dither+.25)
                attempt(256, retry_dither, max(1,floor-8))
            else:
                attempt(max(32,colors//2), 0, floor)
        if self.tools["oxipng"] and self.best is not None and self.best is not self.raw and "调色板" in self.note:
            winner = self.best
            self.try_one(lambda: codec.optimize_png(winner, self.work.width*self.work.height,
                         self.cancel, self.deadline), self.note + "，Oxipng")

    def jpeg(self):
        q = self.settings.quality
        sampling = {"graphic":0, "mixed":1, "photo":2}[self.features.kind]
        moz = self.tools["mozjpeg"]
        seen = set()
        def attempt(quality, samp, use_moz, progressive=True):
            args = (max(1,min(95,quality)), samp, use_moz, progressive)
            if args in seen or not self.available():
                return None
            seen.add(args)
            name = "MozJPEG" if use_moz else "Pillow JPEG"
            label = ("4:4:4","4:2:2","4:2:0")[samp]
            return self.try_one(lambda: codec.jpeg(self.work, *args[:2], self.data, use_moz,
                self.cancel, self.deadline, progressive=progressive), f"{name}，质量 {args[0]}，{label}")
        # Custom quality is the explicit starting point; presets can search more widely.
        first = attempt(q, sampling, moz)
        old = len(self.best) if self.best is not None else None
        if moz:
            attempt(q, sampling, False)
        if self.options.mode == "lossy" and self.best is not None and self.best is not self.raw:
            return
        if first is True:
            smaller = attempt(q-8, sampling, moz)
            if smaller and old and len(self.best) < old*.98:
                attempt(q-14, sampling, moz)
            elif sampling < 2:
                attempt(q, sampling+1, moz)
        else:
            attempt(q+7, sampling, moz)
            attempt(q+6, max(0,sampling-1), False)
        if self.best is None:
            # High-entropy 4:4:4 can overflow Pillow's progressive staging
            # buffer. A baseline JPEG remains available without the native CLI.
            attempt(95, 0, moz, progressive=moz)

    def webp(self):
        q = self.settings.quality
        pixels = self.work.width*self.work.height
        method = 3 if pixels > 1_500_000 else 5
        if self.features.kind != "photo" or self.features.transparent:
            self.try_one(lambda: codec.webp(self.work, 80, method, True, self.data), "WebP 像素保真编码")
        alpha = 100 if self.features.kind != "photo" or self.options.mode != "extreme" else 92
        def attempt(n):
            return self.try_one(lambda: codec.webp(self.work, n, method, False, self.data, alpha),
                                f"WebP 有损压缩，质量 {n}")
        ok = attempt(q)
        attempt(max(4,q-10) if ok else min(95,q+9))
        if self.best is None:
            self.try_one(lambda: codec.webp(self.work, 80, method, True, self.data), "WebP 像素保真编码")

    def heic(self):
        pixels = self.work.width * self.work.height
        chroma = {"photo": 420, "mixed": 422, "graphic": 444}[self.features.kind]
        threads = min(os.cpu_count() or 1, 2 if pixels >= 1_000_000 else 1)
        preset = "ultrafast" if pixels > 4_000_000 else (
            "fast" if self.options.mode == "high" or self.features.kind == "graphic" and pixels < 1_000_000
            else "veryfast")
        quality = {"smart": 58, "high": 76, "extreme": 42}.get(self.options.mode, self.options.quality)
        data = self.data.copy()
        if self.heif_facts and self.heif_facts.nclx:
            keys = ("color_primaries", "transfer_characteristics", "matrix_coefficients", "full_range_flag")
            data.update(zip(keys, self.heif_facts.nclx))
            if self.heif_facts.nclx[2] == 0:
                chroma = 444
        def attempt(q, sampling):
            def encode():
                if self.precision:
                    return self.precision.encode(q, sampling, preset, threads)
                return codec.heic(self.work, q, sampling, preset, threads, data)
            return self.try_one(encode, f"HEIC x265，质量 {q}，{sampling}，{self.heif_facts.depth if self.heif_facts else 8} 位")

        accepted = attempt(quality, chroma)
        if self.options.mode == "lossy" and accepted:
            return
        if accepted is False:
            attempt(min(95, quality + 13), 444)
        else:
            # Oversize candidates also warrant a smaller trial against the original.
            attempt(max(1, quality - 10), chroma)
        if self.best is None and self.available():
            attempt(95, 444)

    def avif(self):
        q = max(32, self.settings.quality - 20)
        speed = 8 if self.work.width*self.work.height > 1_500_000 else 7
        samp = "4:2:0" if self.features.kind == "photo" else "4:4:4"
        def attempt(n, s):
            return self.try_one(lambda: codec.avif(self.work, n, s, speed, self.data),
                                f"AVIF 有损压缩，质量 {n}，{s}")
        ok = attempt(q, samp)
        attempt(max(20,q-8) if ok else min(95,q+12), samp if ok else "4:4:4")
        if self.best is None:
            attempt(94,"4:4:4")
