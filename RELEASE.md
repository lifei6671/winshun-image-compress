# 发布流程

3.x 是 Windows x64 C++ 原生插件，共享宿主 Qt 6.12。官方限制：压缩包不超过 64 MiB、解包不超过 256 MiB、单文件不超过 64 MiB。安装包不包含 Python、PySide 或 Qt DLL，插件库条目使用 `review: "unreviewed-native"`。

## 本地构建与验收

安装 VS 2022 C++ 桌面开发、Windows SDK、Git、Rust stable（x86_64-pc-windows-msvc，含 Cargo）和开发用 Python 3.14。CMake 使用 `native/svg/Cargo.lock` 编译静态链接 CRT 的 SVG 工具，打包时从本次构建的 Cargo 缓存离线收集许可证。

```powershell
./tools/build-native.ps1 -Dependencies C:/BuildCache/winshun-image
python -B -m unittest test_release -q
python -B tools/native-package.py --stage build/native/stage --output dist --dependencies C:/BuildCache/winshun-image

git clone https://github.com/LingCore/WinShun-plugins.git .release-tools
git -C .release-tools checkout d6d9d44d6bb0dbf3f510930a2b8b8f731529d325
python -B tools/verify_package.py dist/lifei6671.image-compress-3.1.3.wsplugin --registry .release-tools
python -B tools/fetch_sources.py --output dist/sources
```

构建下载哈希锁定的 Qt 开发 SDK、HEIF 文件和源码，并按固定 vcpkg 提交构建静态图像库。自动运行 native_tests、codec_tests 和 runtime_tests。可用 `-QtRoot` 指定 SDK、`-HostQt` 指定实际宿主 DLL 目录。共享运行模块要求 Qt 6.12，Qt SDK 只用于开发，不附入运行包。

`verify_package.py` 运行固定提交的官方检查器，逐文件核对安装包哈希，再在清除 Python/Qt PATH 的环境用真实宿主启动五格式编码及 QML 队列/截图。没有 Win顺的 CI 使用 `--qt-sdk SDK路径` 构造裁剪的同等共享运行环境。单纯检查 ZIP 不代表实际宿主验收。

输出目录不得已有同名包。运行包使用固定时间戳与顺序；相同工具链可复编对比。MSVC 编译器版本也影响结果，vcpkg/SDK/依赖哈希固定不代表任意 Windows 编译环境逐字节相同。

## 发布与插件库收录

1. 确认仓库公开、Issues 可用，核对清单的版本、主页、许可证及共享 Qt 约束。
2. 提交并推送分支，用 PR 或手动触发检查 Build and release。工作流仅 master、PR、标签或手动触发；普通功能分支 push 不自动构建。
3. 审核实际安装包、对应插件源码和第三方源码附件。HEVC 专利要求与开源版权许可分别核对。
4. 准备正式发布时，创建清单一致的版本标签并推送：

```powershell
git tag v3.1.3
git push origin v3.1.3
```

标签构建通过后，工作流先创建草稿，上传插件包、绿色版、精确 Git 源码归档、第三方源码合集、SOURCE-COMMIT.txt 和 SHA256SUMS.txt，共六件附件，然后转为正式 Release。已有同名附件必须与本地哈希相同，内容不同时停止并要求升版本。

官方条目可以从真实附件生成：

```powershell
python .release-tools/tools/entry.py https://github.com/lifei6671/winshun-image-compress/releases/download/v3.1.3/lifei6671.image-compress-3.1.3.wsplugin --category images --print
```

首次向 [WinShun-plugins](https://github.com/LingCore/WinShun-plugins) 提交 `plugins/lifei6671.image-compress.json`。保留工具计算的哈希、大小、权限，核对原生类别及更新设置。未发布真实附件之前不声称已完成联网收录。

第三方对应源码附件清单见 THIRD-PARTY.md 与 tools/dependency-sources.json。运行包哈希、独立构建、GitHub runner、Release 上传及插件库收录分别记录，不能互相替代。本次本地迁移不自动发布标签。

## 双版本产物

3.1.3 同时生成原有 `.wsplugin` 和 `ImageCompress-版本-windows-x64-portable.zip`。`build-native.ps1` 编译两个小启动器；绿色版打包单独使用 `tools/portable-package.py` 和 Qt SDK，插件包继续排除 Qt/Python。

```powershell
python -B tools/portable-package.py --stage build/native/stage --dependencies C:/BuildCache/winshun-image --qt-sdk C:/BuildCache/winshun-image/qt --output dist
python -B tools/verify_portable.py dist/ImageCompress-3.1.3-windows-x64-portable.zip
python -B tools/portable-sources.py --output dist/portable-sources
```

`portable-sources` 包含与实际 Qt SDK 提交匹配的 Qtbase/Qtdeclarative 源码及独立清单。发布工具同时验证两种运行包、核心依赖源码与 Qt 源码；缺一即在任何上传前停止。校验后将 `sources/`、`portable-sources/` 中的原始归档及清单合并为 `lifei6671.image-compress-版本-third-party-sources.zip`，不再逐个上传第三方源码附件。合集按固定顺序和时间戳流式生成，保留目录结构和包内 SHA256SUMS.txt；已压缩的源码归档使用 ZIP 存储模式。Release 外层的 SHA256SUMS.txt 只列实际独立附件。两种运行包、插件源码和第三方源码合集参与不可覆盖的哈希校验。CI 产物和正式 Release 均保留插件版。没有用户发布指令时只进行本地构建和验收。
