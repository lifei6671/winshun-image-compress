# 本地独立图片基准

本目录属于开发验收工具，打包时排除整个 `benchmarks/`。不上传图片、不调用 TinyPNG、不安装到运行时依赖；大样本、工具和所有生成结果保存在 `WINSHUN_BENCH_CACHE`，默认 `%USERPROFILE%\.codex\tmp\winshun-smart-benchmark-cache`。

## 复测

在本目录 PowerShell 执行（Python 3.14 x64；Pillow 等编码依赖使用上级 `vendor/`）：

```powershell
$env:WINSHUN_BENCH_CACHE = "$env:USERPROFILE\.codex\tmp\winshun-smart-benchmark-cache"
python -m pip install --target "$env:WINSHUN_BENCH_CACHE\metrics_vendor" -r requirements-benchmark.txt
python -B prepare.py --sevenzip 'C:\Program Files\7-Zip\7z.exe'
$env:WINSHUN_BENCH_BUTTERAUGLI = "$env:WINSHUN_BENCH_CACHE\tools\jxl-0.13.0\x64-windows-static\bin\butteraugli_main.exe"
python -B generate_samples.py
python -B -m unittest test_benchmark -v
$env:WINSHUN_BENCH_MOZJPEG = "$env:WINSHUN_BENCH_CACHE\tools\mozjpeg-4.0.3\static\Release\cjpeg-static.exe"
python -B run.py --run-id baseline-new-machine --methods old-lossy,old-jpeg,old-lossless,pillow-png,pillow-jpeg90,pillow-webp80,mozjpeg90,oxipng2 --repeat 3
Remove-Item Env:\WINSHUN_BENCH_MOZJPEG
python -B run.py --run-id smart-new-machine --methods smart,high,extreme,lossless,smart-jpg,jpeg --repeat 3
python -B report.py --old baseline-new-machine --new smart-new-machine
python -B batch.py --run-id batch-new-machine --method smart --repeat 3
```

`prepare.py` 下载公开照片和官方 libjxl 0.13.0 评估工具，验证 ZIP 与 Butteraugli SHA256。ZIP 使用 Deflate64，需要支持它的 7-Zip。所有源、下载 URL 与哈希写在脚本；库以固定版本安装。SSIMULACRA2、MozJPEG、oxipng 默认使用发布包 `bin/`，可用 `WINSHUN_BENCH_SSIMULACRA2`、`WINSHUN_BENCH_MOZJPEG`、`WINSHUN_BENCH_OXIPNG` 显式替换，环境记录保留实际二进制哈希。缺失工具不会伪造分数。

本次固定q90的独立MozJPEG控制组是[官方4.0.3预编译包](https://github.com/mozilla/mozjpeg/releases/tag/v4.0.3)中的静态cjpeg（SHA256 `dac0b9d64f660a150ef03a6137836592528c30fc3fd5e39511c2cff7a8206ae1`），`prepare.py`可下载并校验它。产品策略使用4.1.5（`bd22c930fe596fa9d78eaa85a3e6d77c42bedd5a6d540d687ec52f87479f992a`），来源及重建脚本见上级`tools/build-mozjpeg.ps1`。上面的环境变量仅控制独立固定参数对照，产品引擎始终用自己的bin。两个外部质量工具前后版本/哈希一致，避免因评估器更换造成分数漂移。

旧引擎快照为 `baseline/image_engine.py`，SHA256 `adc8973a63f7400e0650d87519e9c9666efaa7a44d2bb4a8d63dfdef8386d2cd`。加载时仅把其资源根指向已安装插件，旧算法不变。测试期间新版所有 `image_*.py` 哈希固定，变化时停止，必须另用 run-id。恢复同 run-id 可跳过已完成样本。正式结果、源清单与输出 SHA 留在缓存 `runs/<run-id>/`。

## 样本与许可

`generate_samples.py` 固定种子 `20261209`，生成样本并输出 `samples.json`（包含每张原图 SHA、来源、改动及预先声明的 ROI）。分辨率、编码参数和构图以脚本为准；截图字体优先使用 Windows 微软雅黑/Consolas，跨机器字体差异会改变样本哈希。需要逐字节一致时保存并复用已生成样本与清单，不跨字体环境混比。

|类别|样本来源与限制|
|---|---|
|风景、高分辨率、JPEG源|[Fronalpstock big](https://commons.wikimedia.org/wiki/File:Fronalpstock_big.jpg)，Hannes Röst，[CC BY-SA 3.0](https://creativecommons.org/licenses/by-sa/3.0/)。缩放、裁剪与再次编码，衍生图片继续遵循该许可。|
|人像、网页混合内容|NASA Eileen Collins 人像，scikit-image [astronaut 数据说明](https://scikit-image.org/docs/stable/api/skimage.data.html#skimage.data.astronaut)标注 NASA 来源且无已知限制；从 imageio 官方数据仓库取相同 PNG。|
|手机照片特征|`phone-exif-proxy` 从上述风景裁切，增加合成 EXIF 方向。**不是实际手机拍摄，不能据此声称覆盖真实手机传感器/计算摄影。**|
|软件、代码、网页截图，透明图标，卡通，渐变，二维码，噪声|脚本生成。二维码数据为测试文本；比较已解码像素，不声称做过外部扫码器识别。合成素材遵循项目 GPL-3.0-or-later；所需字体仅本机渲染、不分发字体。|
|高位深、动画、多页|16位 PNG、混合8/16位多页 TIFF、3帧 GIF/WebP、多页 TIFF。逐帧像素和时序另行检查。|
|已压缩、ICC、小图、损坏|JPEG/WebP/索引 PNG、sRGB ICC、小图、PNG/JPEG损坏或截断，均由上述来源或脚本可重建。|
|授权私人照片|可额外传 `generate_samples.py --private '原图路径'`，只引用外部路径，不复制入本目录；不上传、不发布。相机类型未知，不计为真实手机照片。|

真实手机原片另做独立补测：[Apple IPhone 2024.jpg](https://commons.wikimedia.org/wiki/File:Apple_IPhone_2024.jpg)，OneTrueKingLives，CC0，文件页 EXIF 为 iPhone 13，原件 SHA1 `a8cdc7141476a587c30f271ac53c204cb018f39b`，实际包含二帧MPO；[Cheonmasan Station](https://commons.wikimedia.org/wiki/File:Cheonmasan_Station_20131130_111426.jpg)，CC0，EXIF iPhone5s单帧JPEG。补测由上级 `tools/mobile_benchmark.py` 可重做，源SHA256与结果见 `results/mobile-supplement.json`。两图与28样本主批分开报告，不外推所有手机照片表现。原图和生成数据留在本机缓存，公开分享报告时不附私人路径或私人图像。

## 指标口径

先统一 EXIF 方向，按 ICC 转 sRGB；无 ICC 且具有标准 RGB 原色的 PNG gAMA 按该 gamma 解码为线性光再应用 sRGB 传递函数。未知色域或 ICC 转换失败明确标记，不算质量门槛通过。透明图分别在黑白底合成，两者取较差评分，同时报告 alpha 误差；转换到不支持透明的 JPEG 不混入透明同质量比较。

独立评估使用全分辨率 Gaussian RGB SSIM、PSNR、p99/最大误差、最差128px SSIM块，以及官方 SSIMULACRA2 整图、预先声明 ROI 与最差 SSIM 区域的原尺寸裁切；局部取最差。Butteraugli 报告整图最大感知距离（越低越好）。这些独立局部区域选择与生产引擎的最大色差8×8块定位不同。**SSIMULACRA2 是评分，不是保真百分比。** 不把较低评分下体积变小称为同画质收益。

严格对照同时给出：整图分数相差≤1且双方局部达标的子集；逐帧像素完全相同的子集；仅共享整图≥65/局部≥57门槛但分数不同的子集。三种口径分别列样本数和旧新总字节。动画感知指标仅第一帧，所有帧的数量、像素精确度、duration/loop另行验证；不以第一帧分数推断整段动画观感。高位深以原始模式/字节比较保护精度。

`old-lossy` 是旧模式 auto/q80，`old-jpeg` 是旧显式 JPEG/q90，`old-lossless` 是旧无损。新版 `jpeg` 是窗口高质量 JPEG 对应的 lossy/jpg/q90，smart/high/extreme 是预设，smart-jpg 为智能显式转换。Pillow固定参数、MozJPEG q90/444与oxipng -o2作为直接编码对照，**不同编码器相同q值不代表相同画质**；直接编码控制组不带完整元数据保留策略，颜色和透明差异由独立评估显示。

每个方法/样本执行3次独立编码进程，统计 API总时间及引擎内部编码/质量耗时，独立评估耗时另列；输入、输出 SHA相同的重复复用质量测量，计时不复用。冷启动进程时间另记，不混入 API 时间。峰值在独立评估导入大库之前采集：父进程 PeakWorkingSetSize、最大直接子进程工作集、Windows Job 覆盖递归子进程的 PeakJobMemoryUsed（**提交内存，不是工作集**）分别保留；不能把父进程峰值当全树峰值。缺测为 null，不用0伪称已测。`batch.py` 另在同一进程顺序编码固定5张图、重复3批，计真实墙钟吞吐；逐图时间倒数仅为辅助数，不代替批量吞吐。

只改个别策略时可用 `--reuse-quality-from 已完成run-id` 借用外部评分；要求指标实现SHA、Python指标依赖版本、两个外部工具SHA一致，再按输入SHA与实际输出SHA精确匹配。编码和生产内部质量检查仍真实执行。原始记录的 `quality_origin_run` 明确引用来源，不把缓存指标时间混作新评估耗时。策略改动仍必须使用新的run-id及引擎冻结身份。

TinyPNG 未上传、未实测，无法宣称超过其体积或质量。单一硬件、本地小语料和合成样本只支持该语料结论。
