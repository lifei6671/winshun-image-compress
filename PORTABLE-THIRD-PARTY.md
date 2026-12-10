# 独立绿色版的第三方组件

独立绿色版保留根目录 GPL-3.0-or-later 项目许可和 THIRD-PARTY.md 列出的原生图片组件，另在 runtime 中动态附带 Qt 和 Microsoft Visual C++ 运行库。没有 Python、PySide、Win顺程序或在线压缩服务。

## Qt 6.12.0

仅分发当前 QML 界面依赖的 Core、Gui、Network、OpenGL、QML、Quick、Basic 控件、Layouts、Shapes、Templates 模块、Windows 平台及 QML 插件。具体文件和 SHA256 见 tools/portable-deps.lock.json；来源为 tools/native-deps.lock.json 固定的 Qt 官方 Windows x64 MSVC2022 SDK。

Qt 模块动态链接，采用 LGPL-3.0 或相应可用的 GPL 许可；本项目选择与 GPL-3.0-or-later 应用兼容的开源条款。可以替换兼容的动态库、重新编译和调试。Qt 的第三方代码仍适用各自许可。third_party/qt 内包含本次实际 SDK 的 SPDX SBOM、构建配置、精确源码中的 LICENSES、第三方归属 JSON 及其引用的许可文本，不以其他 Qt 版本的通知替代。

同一发行版本在 lifei6671.image-compress-版本-third-party-sources.zip 的 portable-sources/ 目录中提供两个精确源码归档及 portable-sources-manifest.json。QtBase 来自官方 6.12.0 源包，.tag 为 025bdad181de241e81bf853c8a2d7bf3d19261a9。SDK 的 QtDeclarative 实际 SBOM 源提交为 4332fbbb4c340463dc8cee36dda0c85d932122d8，因此使用该精确提交的源码归档；没有误用 .tag 不同的同版本发布日期源码。锁文件记录来源、大小、哈希和源码目录前缀。构建所需工具及配置见项目 CMake、tools/build-native.ps1 和附带的 SDK config 文件。

[Qt 分发说明](https://doc.qt.io/qt-6/windows-deployment.html)；[Qt 开源许可](https://doc.qt.io/qt-6/licensing.html)；[实际 QtDeclarative 提交](https://github.com/qt/qtdeclarative/tree/4332fbbb4c340463dc8cee36dda0c85d932122d8)。

## Microsoft Visual C++ 运行库

程序在 runtime 中随附 14.44.35211.0 的五个原始 Release CRT DLL，不需要用户执行安装程序。构建时从 Microsoft Visual Studio 2022 的官方可再分发组件取得，固定 VSIX 的地址和 SHA256，并逐个核对 DLL；不从 System32、调试目录或用户 Win顺安装取文件。

Microsoft Corporation 保留这些二进制的版权，Microsoft 的许可适用，根目录 GPL 不改变 Microsoft 文件的许可。分发须符合持有有效 Visual Studio 许可者的可再分发权利。官方 REDIST 清单允许按条款随程序分发 VC/redist 中未修改的文件，调试运行库不在本包内。构建和再分发者应遵守其 Visual Studio 许可；用户运行本程序无需安装 Visual Studio。

[Microsoft 可再分发清单](https://learn.microsoft.com/en-us/visualstudio/releases/2022/redistribution)；[应用本地部署说明](https://learn.microsoft.com/en-us/cpp/windows/redistributing-visual-cpp-files)。

## 阿里巴巴普惠体 3.0

独立版另附 Win顺同款 `AlibabaPuHuiTi-3-55-Regular.ttf` 完整原始字体，不做转换或子集化。字体和原始法律声明的下载来源及 SHA256 固定在 `tools/portable-font.lock.json`；完整声明保存在 `third_party/fonts/AlibabaPuHuiTi-3/LICENSE.txt`，不以本项目 GPL 或 Win顺 MIT 许可替代。插件包不包含该字体。[Win顺所用字体与声明](https://github.com/LingCore/WinShun/tree/93ac33bd622ede968489ae28e134b884baa45f0a/resources/fonts)。

## 精简范围

使用官方 windeployqt 和 qmlimportscanner 获取当前依赖，只排除未用插件类型、其他控件风格、翻译、开发类型信息及系统已有的图形编译器。保留 Windows 软件场景图渲染路径，不携带整个 Qt SDK。运行包与对应源码分别分发；源码归档不计入绿色运行包体积。
