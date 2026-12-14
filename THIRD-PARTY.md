# 第三方组件、许可证与对应源码

Windows x64 原生插件按根目录的 GPL-3.0-or-later 许可发布。界面动态加载 Win顺安装的 Qt 6.12 Core、Gui、QML 和 Quick。Qt SDK 仅用于构建和自动测试。已编译插件包只含插件自身、图像编码器和相应的分发材料。This software is based in part on the work of the Independent JPEG Group.

设置页的按钮、输入框和快捷键键帽样式依据 [Win顺官方 QML 组件](https://github.com/LingCore/WinShun/tree/93ac33bd622ede968489ae28e134b884baa45f0a/src/app/qml) 适配，采用 MIT 许可，原始通知见 `LICENSE-WinShun-SDK.txt`。插件不分发字体文件，运行时加载 Win顺安装目录中的字体。

## SVG 工具

两版均包含本项目构建的 `bin/svg-tool.exe`。[resvg](https://github.com/linebender/resvg) 用于解析和渲染静态 SVG（MIT 或 Apache-2.0），[OXVG Path](https://github.com/noahbald/oxvg) 用于解析和精简路径（MIT）。源码在 `native/svg`。运行包的 `third_party/svg/Cargo.lock` 记录依赖版本及校验和，`third_party/svg/NOTICES.txt` 汇总依赖许可。可用 `cargo fetch --locked --manifest-path native/svg/Cargo.toml` 下载锁定的 crates.io 源码。

## 对应源码与构建

同一版本的发行附件包含插件源码和 `lifei6671.image-compress-版本-third-party-sources.zip`。后者的 `sources/` 目录包含八件原始对应源码归档和 `sources-manifest.json`，`portable-sources/` 包含绿色版的 Qt 对应源码及清单，根目录 `SHA256SUMS.txt` 校验包内各文件。其中两件小归档也在安装包的 `third_party/sources/`。每件的大小、SHA-256、下载来源和构建配方列于 `tools/dependency-sources.json`。`tools/native-deps.lock.json` 记录 Qt 开发包、vcpkg 提交、HEIF 原生 DLL 和头文件的出处。构建脚本为 `tools/build-native.ps1` 与 `tools/prepare-native.py`。用户可以更换兼容的共享库或从相同源码重新编译和调试。[发行附件](https://github.com/lifei6671/winshun-image-compress/releases)

```powershell
python -B tools/fetch_sources.py --output dist/sources
python -B tools/fetch_sources.py --output dist/sources --verify-only
```

## HEIC 与 HEVC

`pillow-heif 1.9.0` 的 Python 源码采用 BSD-3-Clause。官方将编译后的 wheel 标为 GPLv2，构建时仅提取六个原生 DLL 和原始许可，许可位于 `third_party/heif/`。源码附件 `pillow_heif-1.9.0.tar.gz` 内的 `.github/workflows/wheels.yml`、`pyproject.toml` 和 `libheif/windows/mingw-w64-libheif/PKGBUILD` 记录了 Windows x64 编译、strip 和 delvewheel 修复过程。[发行标签与构建流程](https://github.com/bigcat88/pillow_heif/blob/v1.9.0/.github/workflows/wheels.yml)；[wheel 许可声明](https://github.com/bigcat88/pillow_heif/blob/v1.9.0/LICENSES_bundled.txt)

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
| imagequant 1.1.6 / libimagequant 2.15.1 | 工作进程静态链接归档中 GPL-3.0-or-later 的 C 实现。附件 `imagequant-1.1.6.tar.gz` 包括实际 C 源码、头文件和扩展构建脚本。见根目录 `COPYRIGHT-libimagequant`。 [上游](https://github.com/wanadev/imagequant-python) |
| Gifsicle 1.96 / gifsicle-bin 1.96.4 | 独立进程，GPLv2。`gifsicle_bin-1.96.4.tar.gz` 含封装 CMake 和 `vendor/gifsicle` 的 C 源码、configure.ac。GPLv2 正文见 `bin/gifsicle/LICENSE`。 [上游](https://github.com/kohler/gifsicle) |
| Oxipng 10.2.1 | 官方 Windows 程序，MIT。见 `bin/oxipng/LICENSE.txt`。 [上游](https://github.com/oxipng/oxipng/releases/tag/v10.2.1) |
| MozJPEG 4.1.5 | 从固定源码构建的独立 cjpeg，采用 IJG、BSD、zlib 等许可。见 `bin/mozjpeg/LICENSE.md`、`README.ijg`。`tools/build-mozjpeg.ps1` 固定源码、NASM、编译参数与产物哈希。 [上游](https://github.com/mozilla/mozjpeg/tree/v4.1.5) |
| libjpeg-turbo 3.2.1 | 用于系数无损优化的 jpegtran 和 jpeg62.dll，详见 `bin/LICENSE.md` 与 `bin/README.ijg`。 [上游](https://github.com/libjpeg-turbo/libjpeg-turbo/releases/tag/3.2.1) |
| SSIMULACRA2 / libjxl 0.13.0 | 使用官方 Windows 静态程序评估画质，BSD-3-Clause 及其链接组件许可均保存在 `bin/ssimulacra2/licenses/`。Butteraugli 仅用于开发基准。 [上游](https://github.com/libjxl/libjxl/releases/tag/v0.13.0) |



## 静态链接的图像库

MSVC x64 Release 使用 `tools/native-deps.lock.json` 固定的 vcpkg 端口编译 libavif、libaom、libyuv、WebP、libjpeg-turbo、libtiff、liblzma、zlib、giflib、Little CMS 和 ZXing-C++。安装包中的 `third_party/vcpkg/<port>/copyright`、`vcpkg.spdx.json` 分别提供端口的许可文本和版本、下载哈希、源码与构建来源。Little CMS 采用 MIT，ZXing-C++ 采用 Apache-2.0，其他组件各自的原始通知一并保留。[锁定的 vcpkg 端口](https://github.com/microsoft/vcpkg/tree/3687370b4936bd56df2dcb81a710b888ba507c6c/ports)
