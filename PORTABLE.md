# 图片压缩绿色版

面向 Windows x64。完整解压 `ImageCompress-3.1.4-windows-x64-portable.zip`，双击 `ImageCompress.exe` 使用，不需要 Win顺、Python、单独安装 Qt 或 VC++ 运行库。

## 使用

- 「图片压缩」保留原格式，默认智能压缩。「格式转换」选择输出格式和画质，默认输出 PNG。两页分别保留文件列表、输出目录和拖入设置，拖入后默认自动处理。
- 在「图片压缩」中处理静态 SVG 会保留矢量图。「格式转换」列表中有 SVG 时，才显示「SVG 转换尺寸」。需要指定尺寸时，用「添加图片」导入，或先关闭「拖入后自动转换」。可选原尺寸、2 倍、3 倍或自定义。单填宽或高时按比例计算另一边，指定宽高时等比居中。此选项不改变普通位图尺寸。
- SVG 仅支持 UTF-8。含动画、脚本、外部引用、嵌入图片或 foreignObject 的 SVG 仅保留原始内容，不转换或预览。文字渲染依赖本机字体。
- 也可点击「添加图片」「添加文件夹」。智能、高清、极限、严格无损、自定义质量及高质量 JPEG 与插件版相同。
- 默认保留原格式和分辨率，输出到原图目录，文件名追加 `-compressed`；主动转换格式追加 `-converted`。已有文件不覆盖，原图不修改。
- 图片、配置和压缩数据不上传，不使用在线服务。
- 主题、窗口请求和 QML 缓存在程序目录的 `data` 中。压缩临时文件使用系统临时目录，完成或取消后清理。Windows 自身可能创建系统级缓存；程序不会安装系统服务、全局环境变量或自动注册右键菜单。

请将整个文件夹解压到可写位置，保留 `runtime`、`bin`、`ui`、`assets`、`fonts` 和 DLL。单独复制 EXE 无法运行。可以移动整个目录或放在移动磁盘，移动前退出窗口。

独立版随包附带 Win顺同款阿里巴巴普惠体 3.0，直接从 `fonts` 目录加载，无需安装到系统；插件版继续使用 Win顺自带字体。

## 可选右键菜单

已经安装绿色版右键菜单时，原位升级并打开新版后会自动拆分完整的旧菜单并补齐 SVG 入口，保留原有操作的勾选状态、组内顺序和层级。未安装过菜单时不会自动启用。

在绿色版目录执行：

```powershell
.\ImageCompress.exe --install-menu
.\ImageCompress.exe --uninstall-menu
```

右键显示「图片压缩（绿色版）」和「格式转换（绿色版）」，与插件菜单互不覆盖。选择带省略号的操作会打开对应标签页，其他操作会直接处理。Windows 11 可能放在「显示更多选项」中。注册后程序目录须保持原位；移动或删除前先卸载绿色版的菜单，移动后可重新安装。关闭和删除绿色版不会移除 Win顺插件。

## 压缩范围

PNG、JPEG、WebP、AVIF、HEIC/HEIF、TIFF、GIF、BMP、ICO 的能力和保护策略与插件版共用，详见 ENGINE.md。复杂 HEIC/HDR/辅助图层或不能完整验证的结构会保留原格式字节或拒绝转换，严格无损不会悄悄降位深或丢帧。

## 构建与验证

开发工具不进入绿色版运行包：

```powershell
./tools/build-native.ps1 -Dependencies C:/BuildCache/winshun-image
python -B tools/portable-package.py --stage build/native/stage --dependencies C:/BuildCache/winshun-image --qt-sdk C:/BuildCache/winshun-image/qt --output dist
python -B tools/verify_portable.py dist/ImageCompress-3.1.4-windows-x64-portable.zip
python -B tools/portable-sources.py --output dist/portable-sources
```

两个启动器共用同一应用 DLL：插件版仍使用 Win顺共享 Qt 和原协议，绿色版只加载包内 `runtime`，无外部 Qt 回退。Qt/QML 组件来自锁定 SDK，微软运行库来自 Visual Studio 可再分发目录。压缩引擎与 QML 界面未另写一套。

源码 GPL-3.0-or-later，Qt、微软运行库及第三方通知和对应源码要求见 PORTABLE-THIRD-PARTY.md 与 THIRD-PARTY.md。独立版的对应 Qt 源码作为单独附件，不增加运行 ZIP 的体积。实际大小和验证结果见 PORTABLE-VALIDATION.md。
