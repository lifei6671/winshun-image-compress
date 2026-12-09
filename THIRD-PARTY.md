# 第三方组件、许可证与对应源码

插件运行于 Windows x64 / CPython 3.14。根目录 `LICENSE` 适用于插件自身代码。Win顺 SDK 使用 `LICENSE-WinShun-SDK.txt` 中的 MIT 许可。运行包内的 wheel、DLL 和独立程序保留各自的版权与许可。This software is based in part on the work of the Independent JPEG Group.

## 同一版本的发行材料

在插件安装包所在的 GitHub Release 可同时下载插件源码、`sources-manifest.json` 及其中 `archives` 列出的全部十件源码附件。清单把八个锁定 wheel 和五项原生工具对应到来源、版本及 SHA-256。两个较小的源包也位于仓库 `third_party/sources/` 和安装包中。下载者可以保存并独立使用这些归档。[项目发行页](https://github.com/lifei6671/winshun-image-compress/releases)

在仓库根目录执行以下命令可获取并校验材料。离线校验会核对源码目录的完整文件集合、实际大小、内容哈希，以及清单和两份运行依赖锁的一致性。

```powershell
python -B tools/fetch_sources.py --output dist/sources
python -B tools/fetch_sources.py --output dist/sources --verify-only
```

`--cache 路径` 可复用按清单命名的本地下载。构建插件本身使用 `tools/build_package.py`、`tools/runtime-files.json`、`tools/native-lock.json` 和 `requirements-win-x64.lock`。更换依赖后，发布者应更新对应源码、构建材料和通知，在同一下载位置持续提供这些附件。[GNU GPLv3 第 6 节](https://www.gnu.org/licenses/gpl-3.0.html#section6)

## Qt 和 Python 界面绑定

程序使用 Qt 6.12.1、PySide6-Essentials 6.12.1 和 shiboken6 6.12.1。后两者 wheel 声明 `LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only`。本包采用开源许可，动态加载 `vendor/PySide6`、`vendor/shiboken6` 中的共享库和插件。用户可修改、替换兼容的库，为调试这些修改进行逆向工程，并使用本仓库重新打包。许可正文位于 `third_party/licenses/LGPL-3.0.txt` 和根目录 `LICENSE`。[Qt 开源许可义务](https://www.qt.io/development/open-source-lgpl-obligations)

- **Qt** 对应 `qt-everywhere-src-6.12.1.tar.xz`，包含各模块、嵌入组件、CMake 构建脚本和配置工具。运行包使用 Qt Core、Gui、Network、OpenGL、Widgets、QML、Quick 和 Basic 控件。相关模块的上游第三方归属及许可另随 `third_party/licenses/Qt-third-party-notices.txt` 提供。[Qt 官方源码](https://download.qt.io/official_releases/qt/6.12/6.12.1/single/)；[Windows 构建说明](https://doc.qt.io/qt-6.12/windows-building.html)
- **PySide6 与 shiboken6** 共用 `pyside-setup-everywhere-src-6.12.1.tar.xz`，其中含绑定、生成器、`setup.py` 和项目构建文件。两份 Qt 归档均经 Qt 官方发布的 SHA-256 复核。Windows wheel 的原始库由 Qt 发布，本项目仅选取运行所需的文件。安装包提供其原始元数据与所分发子集的文件清单。[Qt for Python 官方源码](https://download.qt.io/official_releases/QtForPython/pyside6/PySide6-6.12.1-src/)
- **Windows 软件 OpenGL** 来自 Qt wheel 的 `opengl32sw.dll`。其程序段与 Qt 提供的 Mesa 11.2.2 x64 签名归档一致，二进制报告 LLVM 3.6.2。Mesa、llvmpipe 和 LLVM 通知在 `third_party/licenses/`。随 wheel 分发的 Microsoft Visual C++ 运行库适用 Microsoft 可再发行组件条款。[Qt 软件光栅器上游](https://download.qt.io/development_releases/prebuilt/llvmpipe/windows/)；[构建说明](https://wiki.qt.io/MesaLlvmpipe)；[Microsoft 再发行说明](https://learn.microsoft.com/en-us/cpp/windows/redistributing-visual-cpp-files)

## HEIC 与 HEVC

`pillow-heif 1.9.0` 的 Python 源码采用 BSD-3-Clause。官方将编译后的 wheel 标为 GPLv2，保留其 `dist-info/licenses` 中的原始声明。源码附件 `pillow_heif-1.9.0.tar.gz` 内的 `.github/workflows/wheels.yml`、`pyproject.toml` 和 `libheif/windows/mingw-w64-libheif/PKGBUILD` 记录了 Windows x64 编译、strip 和 delvewheel 修复过程。[发行标签与构建流程](https://github.com/bigcat88/pillow_heif/blob/v1.9.0/.github/workflows/wheels.yml)；[wheel 许可声明](https://github.com/bigcat88/pillow_heif/blob/v1.9.0/LICENSES_bundled.txt)

| 实际运行器件 | 本版对应源码和构建记录 |
| --- | --- |
| libheif 1.23.7，LGPLv3 | `libheif-1.23.7.tar.gz` 的 SHA-256 与 pillow-heif 的 Windows PKGBUILD 相同。配方启用 x265 和 libde265，关闭动态编码插件。 |
| libde265 1.1.3，LGPLv3 | `mingw-w64-libde265-1.1.3-1.src.tar.zst` 含原始发行源码、MSYS2 PKGBUILD 及版本记录。 |
| x265 4.3+1-e9b8812 | `mingw-w64-x265-4.3-1.src.tar.zst` 内含上游实际使用的源码归档、Windows 补丁及 8/10/12 位构建配方。归档的 `x265Version.txt` 记录距 4.3 标签 1 次提交，对应完整提交 `e9b88125dc21393b3fd8d68e98083bdfb89778a8`。wheel 列为 GPLv2，上游 x265 头文件另载 GPL 第 2 版或更新版本，也可向权利方取得商业许可。 |
| libgcc / libstdc++ 16.2.0-7 | `mingw-w64-gcc-16.2.0-7.src.tar.zst` 包含 GCC 源码、MSYS2 构建脚本和补丁。随附 `GCC-exception-3.1.txt` 为 GCC 的 GPLv3 运行库例外。 |
| libwinpthread 14.0.0.r598.ge3d18511f-1 | `mingw-w64-winpthreads-14.0.0.r598.ge3d18511f-1.src.tar.zst` 包含构建配方与其指定 Git 源码对象。原始 MIT/BSD 通知在 `winpthreads-COPYING.txt`。 |

来源核对使用锁定 wheel 内的 DLL、MSYS2 对应二进制包及其 `.BUILDINFO`。x265、libde265、libgcc、libstdc++、libwinpthread 五个 DLL 的 PE `.text` 程序段分别逐字节一致。各源码归档中的 PKGBUILD 哈希均与对应二进制构建记录相符。清单 `msys2_provenance` 保留下载地址、二进制包哈希、程序段哈希和配方哈希。上游打包流程会调整 DLL 名称与导入表，本项目尚未逐字节复编上游 wheel。[MSYS2 源码发行档案](https://repo.msys2.org/mingw/sources/)；[x265 对应提交](https://github.com/Multicorewareinc/x265/commit/e9b88125dc21393b3fd8d68e98083bdfb89778a8)

本包实际使用 x265 写入 HEIC，未集成 Kvazaar。HEVC 专利授权独立于软件版权许可，运行包与源码附件均不授予第三方专利权。[x265 许可说明](https://www.x265.org/)；[libheif](https://github.com/strukturag/libheif/tree/v1.23.7)

## 其他图像、校验和运行依赖

| 组件 | 集成方式及许可 |
| --- | --- |
| imagequant 1.1.6 / libimagequant 2.15.1 | 工作进程使用 BSD-3-Clause Python 绑定和 GPL-3.0-or-later C 库。附件 `imagequant-1.1.6.tar.gz` 包括实际 C 源码、头文件和扩展构建脚本。见根目录 `COPYRIGHT-libimagequant`。 [上游](https://github.com/wanadev/imagequant-python) |
| Gifsicle 1.96 / gifsicle-bin 1.96.4 | 独立进程，GPLv2。`gifsicle_bin-1.96.4.tar.gz` 含封装 CMake 和 `vendor/gifsicle` 的 C 源码、configure.ac。GPLv2 正文见 `bin/gifsicle/LICENSE`。 [上游](https://github.com/kohler/gifsicle) |
| Pillow 13.0.0 | MIT-CMU，wheel 提供通用读写以及 JPEG、WebP、AVIF 等。包含的 FreeType、HarfBuzz、LCMS、压缩库等通知随 `pillow-13.0.0.dist-info/licenses` 原样保留。 [上游](https://github.com/python-pillow/Pillow) |
| CFFI 2.1.1 / pycparser 3.12 | 为 C 扩展提供绑定。CFFI 为 MIT，pycparser 为 BSD-3-Clause，见各 wheel 的许可。 [CFFI](https://github.com/python-cffi/cffi)；[pycparser](https://github.com/eliben/pycparser) |
| ZXing-C++ 3.2.1 | Python 扩展验证二维码内容，主项目 Apache-2.0，原始通知、元数据随 wheel 分发。 [上游](https://github.com/zxing-cpp/zxing-cpp) |
| Oxipng 10.2.1 | 官方 Windows 程序，MIT。见 `bin/oxipng/LICENSE.txt`。 [上游](https://github.com/oxipng/oxipng/releases/tag/v10.2.1) |
| MozJPEG 4.1.5 | 从固定源码构建的独立 cjpeg，采用 IJG、BSD、zlib 等许可。见 `bin/mozjpeg/LICENSE.md`、`README.ijg`。`tools/build-mozjpeg.ps1` 固定源码、NASM、编译参数与产物哈希。 [上游](https://github.com/mozilla/mozjpeg/tree/v4.1.5) |
| libjpeg-turbo 3.2.1 | 用于系数无损优化的 jpegtran 和 jpeg62.dll，详见 `bin/LICENSE.md` 与 `bin/README.ijg`。 [上游](https://github.com/libjpeg-turbo/libjpeg-turbo/releases/tag/3.2.1) |
| SSIMULACRA2 / libjxl 0.13.0 | 使用官方 Windows 静态程序评估画质，BSD-3-Clause 及其链接组件许可均保存在 `bin/ssimulacra2/licenses/`。Butteraugli 仅用于开发基准。 [上游](https://github.com/libjxl/libjxl/releases/tag/v0.13.0) |

本机 libheif 成功编解码准入的 8、10 和 12 位样本。Windows WIC 成功解码所测 8、10 位样本，所测 12 位被该系统解码器拒绝。本次未在 Microsoft Photos、Apple Photos 或 iPhone 相册中进行客户端验收。当前格式与使用限制见仓库根目录 README。[Windows HEIF 编解码器](https://learn.microsoft.com/en-us/windows/win32/wic/heif-codec)
