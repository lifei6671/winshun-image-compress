# 发布流程

本仓库生成 Windows x64 的 Win顺社区原生插件。官方限制为压缩包不超过 64 MiB、解压后不超过 256 MiB、单文件不超过 64 MiB。安装包含 EXE/DLL，插件库条目使用 `review: "unreviewed-native"`。

## 本地验收

使用 CPython 3.14 x64，在仓库根目录按 README 安装锁定依赖，然后运行测试及构建。目标目录应不存在同名安装包，旧包不会被覆盖。

```powershell
python -B -X utf8 -m unittest discover -q
python -B -X utf8 tools/build_package.py dist
git clone https://github.com/LingCore/WinShun-plugins.git .release-tools
git -C .release-tools checkout d6d9d44d6bb0dbf3f510930a2b8b8f731529d325
python -B -X utf8 tools/verify_package.py dist/lifei.image-compress-2.1.2.wsplugin --registry .release-tools
python -B -X utf8 tools/fetch_sources.py --output dist/sources
```

`verify_package.py` 对实际压缩包运行官方检查，再从隔离目录启动界面和编码工作进程。图片、测试依赖、完整开发工具和历史基准缓存不进入运行包。

`sources` 中的对应源码和构建材料作为独立 Release 附件，与运行包同时分发，详见 THIRD-PARTY.md 及源清单。官方包格式检查不代替许可证与 HEVC 专利权判断。

## 首次发布

1. 在 GitHub 确认仓库公开且已启用 Issues。
2. 提交发布源码、依赖锁、原生文件和工作流，核对 `plugin.json` 的版本、最低宿主版本、主页和许可证。
3. 推送分支并检查 Actions 的 Build and release。普通分支、PR、手动运行只生成构建附件。
4. 准备正式发布时创建与清单版本一致的标签，再推送标签。

```powershell
git tag v2.1.2
git push origin v2.1.2
```

标签构建通过后，工作流发布正式 Release，附上运行包、精确插件源码归档、依赖源码、源码提交和 SHA256SUMS.txt，再用官方工具生成条目。已发布的同名附件会先比较 SHA-256，内容不同时停止，需升版本。

首次提交时 Fork [WinShun-plugins](https://github.com/LingCore/WinShun-plugins)，只添加 `plugins/lifei.image-compress.json`。条目可从发布任务摘要复制，也可从真实附件生成。

```powershell
python .release-tools/tools/entry.py https://github.com/lifei6671/winshun-image-compress/releases/download/v2.1.2/lifei.image-compress-2.1.2.wsplugin --category images --print
```

检查条目的 `repo`、`review`、`categories` 和 `autoUpdate` 后提交 PR。工具生成的版本、权限、大小和哈希保持原值。尚未上传真实 Release 时不能做联网收录验收。

## 更新与构建证据

更新时修改版本、提交并推送新标签。开启 `autoUpdate` 后由插件库定期检查，原生插件更新仍由用户确认，已公开同版本附件保持固定。

官方工具固定在提交 `d6d9d44d6bb0dbf3f510930a2b8b8f731529d325`，更新它时重新核对检查规则。工作流固定 action 提交与 Python 3.14.6，wheel 带版本和哈希，原生程序使用锁定文件。相同构建环境的 ZIP 使用固定时间戳。

本地构建结果、GitHub runner 执行、Release 上传与官方插件库收录是各自的验证步骤。源码/原生文件迁入后也须核对其 Git 跟踪状态，避免缺文件的源码标签。

参考 [官方贡献指南](https://github.com/LingCore/WinShun-plugins/blob/main/CONTRIBUTING.md)。
