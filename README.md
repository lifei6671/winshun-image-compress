# winshun-image-compress

Win顺图片压缩插件。提供本地智能压缩、严格无损和常见格式转换，支持拖入图片、批量处理和资源管理器右键操作。

## 安装与使用

运行包支持 Windows x64，要求 CPython 3.14 x64 和 Win顺 0.23.0 或更高版本。图片库、Qt 界面与编码器随包提供。Win顺通过系统已安装的 Python 启动插件，缺少时按插件卡片提示安装 Python 3.14。

从本仓库的 [Releases](https://github.com/lifei6671/winshun-image-compress/releases) 下载 `lifei.image-compress-版本.wsplugin`，在 Win顺「设置 → 插件 → 从压缩包安装」选择文件，确认权限后启用。输入 `img`，按 Enter 打开窗口。

- 默认「智能压缩、原格式」，拖入图片后自动处理。输出位于原图旁并加 `-compressed`，主动转换格式时加 `-converted`，重名自动追加序号。
- 高清、极限模式使用不同的画质门槛。自定义质量可设置 1–95，切换回自定义后显示当前数字。
- 选择「高质量 JPEG」会明确转成 JPG，透明区域合成到白底。
- 文件夹仅读取当前层，每批最多 1000 张。停止会取消排队任务及当前工作进程，已完成文件保留。
- 默认保留分辨率。同格式没有更小的合格候选时另存原始内容，转换格式可能增大体积。

## 格式和限制

| 格式 | 处理范围 |
| --- | --- |
| PNG、JPEG、WebP | 智能压缩、严格无损与显式格式转换。JPEG 严格模式使用系数转码。 |
| AVIF | 常规 8 位 SDR 读取与有损输出，超出可验证范围时保留或拒绝转换。 |
| HEIC / HEIF | 可验证的单图支持同格式有损压缩。部分单主图、不透明、标准 sRGB 10/12 位 SDR 使用原位深编码和检查。 |
| GIF、APNG、动画 WebP | 同格式保留帧数和时序，动画跨格式转换会报错。 |
| TIFF、BMP、ICO | 依据位深、页面和元数据能力处理，复杂 TIFF、多尺寸 ICO 保留原结构。 |

HEIC 中的辅助图、深度图、HDR 增益图、缩略图、网格、方向变换或无法可靠解释的色彩信息，会触发整文件保留或明确拒绝转换。严格无损处理已有 HEIC 时保留完整原始码流，兼容的 8 位源图转入时须通过像素、透明度、位深和元数据验证。

所测 12 位 HEIC 可由插件读取，但本机 Windows 系统解码器拒绝读取，不能保证系统相册兼容。Apple Photos/iPhone 相册未实机验证。TinyPNG 未进行在线对比，测试分数不能解释为保留了多少百分比画质。

## 权限与本地处理

| 权限 | 用途 |
| --- | --- |
| `files:read` | 读取用户选取或拖入的图片和目录。 |
| `files:write` | 在目标目录创建结果、临时文件，并维护插件请求队列。 |
| `processes` | 启动图片工作进程、本地编码器与工具窗口，实现超时和取消。 |
| `ui` | 打开 Qt 工具窗口、文件选择框并接收拖放。 |
| `winshun:open` | 通过 Win顺打开相关文件或目录。 |

图片处理完全在本机执行，运行时不上传图片、不下载在线程序。开发构建时会从 PyPI、GitHub 和第三方官方来源获取已锁定的依赖。

包内含原生二进制，按 Win顺插件库的「未审核原生插件」类别发布，该类别由用户确认安装和更新。

## Windows 右键菜单

在插件目录用 Python 3.14 执行 `python -B shell_menu.py install` 安装当前用户的「图片压缩」子菜单。Windows 11 可能将它放在「显示更多选项」里。右键快捷处理输出到原图旁，卸载插件前执行 `python -B shell_menu.py uninstall` 移除菜单。

## 开发与构建

```powershell
python -m pip install --only-binary=:all: --require-hashes --no-deps --no-compile -r requirements-win-x64.lock -t vendor
python -B -X utf8 -m unittest discover -q
python -B -X utf8 tools/build_package.py dist
```

构建使用 Windows x64 / CPython 3.14，依赖由 `requirements-win-x64.lock` 和 `tools/native-lock.json` 固定。可加 `--wheelhouse 缓存目录` 离线构建，运行文件按 `tools/runtime-files.json` 筛选，官方体积门槛在构建时检查。

[发布流程](https://github.com/lifei6671/winshun-image-compress/blob/main/RELEASE.md) 说明官方校验、源码附件和 GitHub Actions。[引擎说明](ENGINE.md) 记录压缩策略及预算，[第三方组件](THIRD-PARTY.md) 记录许可、来源与再构建边界。[更新记录](https://github.com/lifei6671/winshun-image-compress/blob/main/CHANGELOG.md) 列出版本变化。

源码采用 GPL-3.0-or-later，第三方组件保留各自许可证。问题请提交到本仓库 [Issues](https://github.com/lifei6671/winshun-image-compress/issues)。
