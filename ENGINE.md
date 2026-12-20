# 原生引擎与验证

生产运行入口是 `WinShunImageCompress.exe`。Win32 引导器先定位并检查 Win顺的 Qt 6.12，再加载 `ImageCompressApp.dll`。不依赖系统 Python，不复制宿主 Qt，也不调用 FFmpeg。

| 文件 | 职责 |
| --- | --- |
| native/bootstrap.cpp | 无 Qt 依赖的入口、宿主 Qt 版本与模块检查、共享库搜索路径 |
| native/main.cpp | Win顺 JSON-RPC、单窗口请求转发、CLI、工作进程入口 |
| native/desktop_ui.cpp、ui/Main.qml | 原有 QML 界面、队列、文件选择、拖放、主题与参数快照 |
| native/compression.cpp | 模式、候选策略、时间预算、实际解码验证、最优结果 |
| native/svg/src/main.rs | SVG 静态内容检查、矢量精简、渲染和结果比对 |
| native/quality.cpp | 特征、结构/局部误差、透明双底、二维码和 SSIMULACRA2 |
| native/codec_io.cpp、containers.cpp | 各格式编码、元数据、位深、动画与容器检查 |
| native/tasks.cpp | Job Object、取消/超时、已验证候选暂存、排他发布 |
| native/shell_menu.cpp | 当前用户资源管理器菜单，安装来源及冲突检查 |

## SVG

`bin/svg-tool.exe` 从标准输入读取 UTF-8 XML，限制节点数，拒绝自定义实体，禁用文件和数据资源解析。优化直接修改原 XML 的局部字节范围，保留文本与命名空间。严格模式仅清理容器中多余的排版空白。常规模式还处理普通注释、路径格式、十六进制颜色和同级重复渐变。带样式表时跳过属性改写。极限模式尝试把路径坐标舍入到两位小数。

候选按长边 256 和 1024 像素分别渲染比对。常规与严格模式要求两次像素相同。极限模式仅接受每通道最大误差不超过 12、平均绝对误差不超过 0.1 的候选，失败后尝试常规及严格策略。只保留更小的合格结果。有限尺寸比对不保证所有浏览器和缩放倍率下显示完全相同。

转位图直接按目标尺寸渲染，以预乘 RGBA 传给原有编码器。智能和高清 PNG 只采用逐像素验证的候选，避免渐变色带。严格无损转位图的比较基准是目标尺寸下的渲染像素，JPEG 等不支持严格无损转换的格式仍会报错。

命令行示例（绿色版可替换为 `ImageCompress.exe`）

```powershell
.\WinShunImageCompress.exe --process logo.svg --mode smart
.\WinShunImageCompress.exe --process logo.svg --format png --svg-scale 2
.\WinShunImageCompress.exe --process logo.svg --format webp --svg-width 1024
.\WinShunImageCompress.exe --process logo.svg --format jpg --svg-width 1200 --svg-height 630
.\WinShunImageCompress.exe --process animation.gif --format webp --mode lossless
.\WinShunImageCompress.exe --process animation.webp --format gif
```

## GIF 与 WebP 动画

两个方向都按合成后的完整画布逐帧验证。GIF 的循环扩展记录额外重复次数，WebP 记录总播放次数。GIF 无循环扩展对应 WebP 播放一次，两者的 0 均代表无限播放。

GIF 转 WebP 使用独立 ANMF 帧覆盖画布，保留重复帧。极限和自定义质量模式尝试有损编码，逐帧检查结构、细节、局部误差、透明度和二维码。

WebP 转 GIF 优先保留精确颜色。整段动画能共用一张色表时合并索引，只有逐帧建表才能无损保留颜色时保留局部色表。需要量化时，libimagequant 从所有帧采样生成固定色表。只重新映射变化区域，按颜色误差和画布坐标做有序抖动，避免误差扩散影响相邻的静止像素。

使用全局色表时，首帧写入完整画布，后续帧按差异矩形写入。透明索引可跳过未变化的像素。需要擦除已有图像时，把待擦除区域纳入前一帧的矩形并设置背景清除。相同画面保留单独的帧时长。非严格模式以量化后的画布和按 10 毫秒对齐的时间为验证基准，严格模式以原始画布和帧时长为准。写入后重新解码核对每帧及循环，gifsicle 优化结果也需通过检查。

文件扩展名与输出格式为 GIF 和 WebP 互转组合时，单个任务时限为 60 秒，实际格式仍按文件内容判断。GIF 和 WebP 先检查画布、帧数和源文件大小，再根据当前可用内存估算是否能处理。原格式和逐帧校验按每个累计像素 4 字节限制解码工作量，需要保留画布的转换按 8 字节预留源帧与候选帧空间。两种路径都计入单帧工作区和文件缓冲区。

## 候选选择

同格式先保留原字节，再尝试无损优化和有限的有损候选。所有候选来自同一份原图，只有小于当前最佳值才解码评估。跨格式必须取得经验证的目标格式结果。缺少可选编码器或质量工具时，不会把未验证结果当成成功。

PNG 调整 libimagequant 的最低质量、颜色数和抖动，比较 Oxipng 无损、量化及二次优化。已索引 PNG 避免重复量化。JPEG 从图形 4:4:4、混合 4:2:2、照片 4:2:0 开始，比较 MozJPEG 和 libjpeg-turbo 兼容编码。WebP 对图形比较无损与有损。AVIF/HEIC 限制速度与最多两个编码线程。

HEIC 使用 libheif 1.23.7 与 x265，智能/高清/极限起点为 58/76/42，最终仍须通过实际质量约束。10/12 位 SDR 保持原生精度，额外比较原位深 RMSE、最差块误差与最大通道误差。复杂 HEIF、HDR/PQ、P3 或无法重建的项目属性保留原容器，跨格式报错。严格 HEIC 原格式只保留原码流，不将视觉近似编码标记为严格无损。

参考和候选统一 EXIF 显示方向、ICC 和色彩语义。CMYK 有损转换经 Little CMS 或无 ICC 的明确转换路径，错配配置拒绝；严格模式不接受颜色模型变化。PNG gAMA/cHRM 必要时实际转换为 sRGB 并附匹配配置。

## 画质门槛

保留 Python 2.1.2 已校准的模式工作点：智能/高清/极限的整图 SSIMULACRA2 下限分别 65/80/48，局部下限再低 8 分。[校准方法与原结果](https://github.com/lifei6671/winshun-image-compress/blob/5420b4887c4e72c1c1836b066cc3ba1d2cfd699fe7e7546221714fb129dd0237/benchmarks/CALIBRATION.md)与原引擎快照保存在 `archive/python-2.1.2` 分支。C++ 的移植回归与实际图片结果见 NATIVE-MIGRATION.md，有限样本不能代表全部图片。

实际编码后重新解码，先比较预览分块亮度 SSIM、原尺寸细节区域、全图最差 8×8 RGB 块误差、最大 alpha 误差和源二维码内容，再做整图和最差区域附近 128×128 的 SSIMULACRA2。透明来源在黑/白两种背景都要通过。整图评分上限 400 万像素，局部不缩放。临时 PNG 使用无损低压缩编码，节省评估时间，参考显示图每任务缓存一次。评分不是视觉质量百分比，也不覆盖可靠性不足的 HDR。

## 严格验证

严格路径核对格式、尺寸、帧结构、透明像素（包括隐藏 RGB）、位深、ICC、EXIF/XMP、方向、密度及必要显示信息。JPEG 系数无损仅使用 jpegtran，另核对显示和标记；动画 GIF、WebP 与多页 TIFF 检查每帧像素、帧顺序、时长及循环。APNG、多尺寸 ICO、未知 GIF 应用扩展和复杂 TIFF 宁可保留原结构。不能验证的跨格式严格转换明确失败。

## 资源、超时与输出

队列一次处理一张。除上述 GIF 与 WebP 互转时限外，智能/极限最多 6 次编码、12 秒；高清 6 次、18 秒；自定义 5 次、12 秒；严格 1 次优化、18 秒。预算涵盖读图、编码和评估，另有父进程硬截止。Windows Job Object 限制工作进程及其子进程整组内存至可用物理内存一半、最高 1.5 GiB。输入不超过 128 MiB，单帧不超过 3600 万像素，最多 512 帧。GIF 与 WebP 的累计像素按上述内存预算检查，其他多帧或多页格式仍限制为累计 6400 万像素。

工作进程收到启动令牌后才开始，确保加入 Job 后启动编码器。取消终止整组且不发布；超时仅输出已验证的最佳完整候选，尚无候选则失败。异常和临时目录会清理。

父进程把结果写入目标目录的随机暂存文件，刷新并释放句柄，再通过不带覆盖标记的 MoveFileExW 原子发布。名称冲突递增，原文件和已有结果不会覆盖。同格式最终体积不超过原文件。当前运行与打包只承诺 Windows x64，不把局部可移植代码描述为跨平台验收。
