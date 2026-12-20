# winshun-image-compress

本地图片压缩工具，提供独立绿色版和 Win顺插件版。两版共用 C++ 压缩引擎和 QML 界面，支持智能压缩、严格无损、格式转换、拖放和资源管理器右键处理。

## 独立绿色版

下载 `ImageCompress-3.2.0-windows-x64-portable.zip`，完整解压到可写文件夹，双击 `ImageCompress.exe` 即可使用。自带所需 Qt 和运行组件，**无需安装 Win顺、Python 或 VC++ 运行库**，不需要管理员权限。

主题、窗口请求及 QML 缓存保存在程序目录的 `data/` 中，图片默认输出到原图目录。移动时保留整个文件夹，不能只复制 EXE。右键菜单可选安装，并与 Win顺插件的菜单分别注册；移动或删除已注册菜单的绿色版前先卸载其菜单。详见 [绿色版说明](https://github.com/lifei6671/winshun-image-compress/blob/master/PORTABLE.md)。

## Win顺插件版

支持 Windows x64，要求提供 Qt 6.12 的 Win顺 0.23.0 或更高版本。安装包自带图片编码器，**无需安装 Python，也不另带 Qt/PySide**。宿主换用其他 Qt 次版本时，需要匹配版本的插件。

从 [Releases](https://github.com/lifei6671/winshun-image-compress/releases) 下载 `lifei6671.image-compress-3.2.0.wsplugin`，在 Win顺「设置 → 插件 → 从压缩包安装」中安装，确认权限并启用，输入 `img` 按 Enter 打开窗口。

3.1.2 起插件标识为 `lifei6671.image-compress`，作者显示名为 `Image Compress`。已安装旧标识版本时，请先在旧版工具中卸载右键菜单，再卸载旧插件并安装新包；不同标识不会通过插件自动更新互相替换。GitHub 账号、仓库地址及历史版本保持原样。

- 「图片压缩」保留原格式，默认智能压缩。「格式转换」选择目标格式和画质，默认输出 PNG。两页在当前窗口中分别保留文件列表、选择、输出目录和拖入设置。
- 默认拖入即处理。用「添加图片」或「添加文件夹」可先加入列表，再点击「开始压缩」或「开始转换」。切换标签不会中断排队任务，「停止」只影响当前页。
- 结果保存到原图目录，文件名加 `-compressed`；显式转换格式加 `-converted`，重名自动递增，原图和已有结果不覆盖。
- 保留分辨率。高清、极限使用不同画质约束；自定义质量可编辑 1–95。
- 在「格式转换」中选 JPG，默认使用「高质量 JPEG」（质量 90），透明区域合成白底。
- 同格式没有更小且合格的候选时，另存原始内容。格式转换可能增大体积。
- 文件夹仅读当前层，每批最多 1000 张。停止会结束当前任务及编码器子进程，已完成文件保留。

两版的功能和限制一致，图片处理完全在本地完成。

## GIF 与 WebP 动画互转

切到「格式转换」，在「输出格式」选 WebP，再拖入 GIF 动画。反向转换时选 GIF，再拖入 WebP 动画。要保留原格式，请使用「图片压缩」。转换后保留动画帧顺序和播放次数，文件名加 `-converted`。

GIF 转 WebP 默认无损。极限压缩和自定义质量会尝试有损编码，逐帧画质检查未通过时使用无损编码。

WebP 转 GIF 优先共用调色板并只写入变化区域，减少静止背景闪烁和重复存储。GIF 每帧最多 256 色，透明度低于 128 的像素转为全透明，其余转为不透明，帧时长按 10 毫秒取整并补偿累计误差。「严格无损」无法精确保留像素或时长时会报错。无法保留的色彩配置、元数据或特殊播放设置也会阻止转换。

## SVG 压缩与转换

「图片压缩」可压缩静态 SVG 并保留矢量图。严格无损仅清理图形容器间的排版空白。智能、高清和自定义质量还会精简路径、颜色和重复渐变。极限模式会尝试降低路径坐标精度。没有更小且通过检查的结果时保留原文件内容。

「格式转换」列表中有 SVG 时，才显示「SVG 转换尺寸」。需要指定尺寸时，用「添加图片」导入 SVG，或先关闭「拖入后自动转换」再拖入。选择目标格式和尺寸后，点击「开始转换」。

尺寸可选原尺寸、2 倍、3 倍或自定义。只填宽或高时按比例计算另一边。两边都填时按指定画布居中等比缩放，空白区域透明，JPG 使用白底。每边最多 32768 像素，总计最多 3600 万像素。批次中的位图维持原尺寸。

使用 UTF-8 SVG，文字按本机字体渲染。含脚本、动画、外部资源、嵌入图片或 foreignObject 的 SVG 原格式保留原始内容，不能转换或预览。工具不加载外部资源，不提供位图转 SVG。

## 格式与保护范围

| 格式 | 处理范围 |
| --- | --- |
| SVG | 静态矢量优化、预览、按指定尺寸转位图。 |
| PNG | libimagequant 量化、Oxipng 无损优化，保留索引图；动画 APNG 保留原结构。 |
| JPEG | MozJPEG、自适应色度采样；严格模式仅 jpegtran 系数转码或原字节保留。 |
| WebP | 有损与无损候选择优，核对透明像素，动画保留帧与时序。 |
| AVIF | libavif + AOM，常规 SDR 编码，限制速度和线程。 |
| HEIC / HEIF | libheif + x265，单图 8 位和可验证的 10/12 位 SDR；自动模式保持原格式。 |
| GIF、TIFF、ICO、BMP | 核对帧、多页、位深和显示信息；复杂结构保留或拒绝跨格式转换。 |

高位深、HDR、广色域、深度图、增益图、缩略图、辅助图像和复杂 HEIF 网格无法完整保留时，不静默丢弃，原格式输出原码流，显式转换报错。已有 HEIC 的严格模式保留完整原文件；跨格式严格转换必须通过像素、位深、透明度、色彩和元数据验证。

质量分数不是画质保留百分比。TinyPNG 未进行在线对比，Apple Photos/iPhone 相册未实机验证。测试用 12 位 HEIC 本机插件可解码，但不保证 Windows 系统相册支持。

## 右键菜单

右键图片可选「图片压缩」或「格式转换」。其中「图片压缩…」和「格式转换…」将选中的图片加入对应标签页，等待手动开始。无损压缩、智能压缩和转为高质量 JPEG 会直接处理。

SVG 与其他图片共用这两组右键操作。原位升级后，插件启动或绿色版首次打开时会自动拆分完整的旧菜单并补齐 SVG 入口，保留已有操作的勾选状态、组内顺序和层级。未安装菜单时不会自动启用。已有菜单不完整或注册位置冲突时，请先在设置中检查菜单状态。

在 Win顺 的插件卡片中点击「设置」，可录入或清除「打开图片工具」的全局快捷键，并安装、修复、移除资源管理器右键菜单。快捷键由 Win顺 注册，需宿主支持 `hostHotkeys`；Win顺 启动时会恢复已保存的快捷键，关闭设置窗口后仍有效，停用插件后释放。默认不占用任何快捷键。

设置窗口显示菜单的实际注册状态；从旧标识升级且旧目录已删除时，「安装菜单」可将残留菜单修复到当前路径。不会覆盖其他仍存在的安装目录所注册的菜单。

菜单区域按右键弹出菜单展示五个项目。点击项目勾选保留或取消，拖动左侧手柄调整顺序，再点击「应用更改」。拖动时按 Esc、拖出列表或切走窗口会取消本次调整；手柄获得焦点时也可用 Ctrl+↑ / ↓ 排序。取消的项目不会注册到实际菜单；全部取消会移除本插件的所有菜单入口。「恢复默认」会恢复五项及默认顺序，应用后生效。选择与顺序保存在插件数据目录，重启、修复和重新安装菜单时保留；「移除菜单」不会清除已保存的选择。

可以在「一级菜单」与操作所属的子菜单之间拖动项目，混合使用独立入口和二级入口；空区域仍可接收拖入。子菜单没有已勾选项目时，不会注册空的父菜单。手柄上的 Ctrl+← 将项目移到一级，Ctrl+→ 合并回子菜单。旧配置默认保留在二级，不会自动拆开。Windows 11 的一级项目仍可能位于「显示更多选项」，这里的层级不代表切换到 Windows 11 新式菜单；其他软件的菜单和默认打开方式不会被修改。

转换列表的表头有独立背景和固定高度。双击已完成的一行，或选中后按 Enter，会在工具内预览成品图片；尚未转换的行预览原图。「打开文件夹」按钮仍打开所在目录。预览支持适应窗口、100%、滚轮或按钮缩放、拖动查看，Esc 关闭；使用现有解码器读取图片，无需系统图片查看器。二级菜单项目向右缩进，复选框仍保持右对齐。

设置页按 Win顺 官方设置窗口的标题栏、设置行与按键胶囊组织，读取宿主 `appearance.nativeLook`、界面字体和字号配置，跟随主题与圆角变化。保留 Windows 的标题栏拖动、贴靠、双击最大化及边缘缩放。

在已解压的插件目录执行：

```powershell
.\WinShunImageCompress.exe --install-menu
.\WinShunImageCompress.exe --uninstall-menu
```

为当前用户添加「图片压缩」和「格式转换」子菜单，Windows 11 可能显示在「显示更多选项」中。卸载插件前移除菜单。右键处理复用工具窗口与同一压缩引擎，不需要 Python。

## 本地处理与权限

图片不上传、不依赖在线压缩服务，运行时不下载组件。`files:read` / `files:write` 用于读取和安全创建结果，`processes` 用于窗口、编码器与可取消工作进程，`ui` 提供文件选择和拖放，`winshun:open` 用于打开文件或目录。含原生二进制的安装包按 Win顺插件库「未审核原生插件」发布，由用户确认安装和更新。

## 开发与验证

开发需要 Windows x64、Visual Studio 2022 C++ 工作负载、Windows SDK、Git、Rust stable（x86_64-pc-windows-msvc，含 Cargo）和 Python 3.14。脚本下载带哈希锁的 Qt 6.12.0 SDK 和原生库。用户无需安装这些开发工具。

```powershell
./tools/build-native.ps1 -Dependencies C:/BuildCache/winshun-image
python -B tools/native-package.py --stage build/native/stage --output dist --dependencies C:/BuildCache/winshun-image
python -B tools/portable-package.py --stage build/native/stage --output dist --dependencies C:/BuildCache/winshun-image --qt-sdk C:/BuildCache/winshun-image/qt
python -B -m unittest test_release -q
```

构建同时生成 `WinShunImageCompress.exe` 和 `ImageCompress.exe`，共用 `ImageCompressApp.dll`，自动运行 CTest。另有实际安装包的官方校验与共享 Qt 集成测试，见 [RELEASE.md](RELEASE.md)。可重复基准工具为 [tools/benchmark-native.py](https://github.com/lifei6671/winshun-image-compress/blob/master/tools/benchmark-native.py)，引擎策略见 [ENGINE.md](ENGINE.md)，迁移测试与体积对比见 [NATIVE-MIGRATION.md](NATIVE-MIGRATION.md)。

C++ 源码位于 `native/`，界面位于 `ui/`。主分支不再保留旧 Python 版程序、测试和依赖；历史版本与校准资料仅保存在远端 `archive/python-2.1.2` 分支。当前 Python 脚本用于开发侧的构建、打包、校验、发布和基准测试，不进入运行包。

源码采用 GPL-3.0-or-later；第三方各自的许可、来源与再构建材料见 [THIRD-PARTY.md](THIRD-PARTY.md)。[问题反馈](https://github.com/lifei6671/winshun-image-compress/issues)。
