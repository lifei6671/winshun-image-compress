# C++ 与 Python 本地基准

计时是独立 CLI 的端到端耗时，包含进程启动，不含本工具事后解码；P50/P95 仅统计成功调用。
格式或尺寸不匹配另计。相同模式和格式不代表相同画质；metrics 是各版本自己的门槛，不能把评分当保真百分比。
pixels_equal 仅比较单帧解码 RGBA 码值，不能代替 ICC/方向/多页显示语义验证。
私有输入未复制到 samples；其编码产物仍属私有图片，请勿发布整个输出目录。

| 实现 | 模式 | 成功/总数 | 格式尺寸不匹配 | 原字节保留 | P50 秒 | P95 秒 |
|---|---|---:|---:|---:|---:|---:|
| native | jpeg | 21/24 | 0 | 3 | 0.389 | 3.342 |
| native | lossless | 24/24 | 0 | 9 | 0.236 | 2.358 |
| native | smart | 24/24 | 0 | 9 | 0.715 | 8.102 |
| python | jpeg | 21/24 | 0 | 3 | 0.651 | 2.370 |
| python | lossless | 24/24 | 0 | 9 | 0.498 | 2.593 |
| python | smart | 24/24 | 0 | 9 | 0.987 | 8.670 |

严格相同解码码值且同格式/尺寸/模式的配对：27 次；旧版总字节 41,636,769，原生版 41,637,924。重复运行单独计次。

逐图大小、尺寸、失败、编码说明、原字节回退、参数及工具哈希见 [results.json](results.json)。

首轮覆盖 8 输入 × 3 模式 × 3 轮 × 2 实现，共 144 次；138 次成功，6 次为双方对受保护 HEIC 显式 JPEG 转换各 3 次拒绝。输出格式与显示尺寸均无不匹配。qrcode 未安装，本轮没有二维码样本，不据此声明二维码全链路实测。

旧 installed 清单为 2.1.1，但全部 image_*.py 与 archive/python-2.1.2 字节完全相同。首轮原生版对普通 iPhone 5s JPEG 过度保护；修复后仅补跑该样本原生 9 次，替换表内对应行。原始 9 行仍在 JSON 的 superseded_native_iphone5s。各行 measurement_run/native_app_sha256 保留真实构建身份，没有把旧记录标成新构建。

| 样本/模式 | 旧版字节 | 原生字节 | 旧 P50 秒 | 原生 P50 秒 |
|---|---:|---:|---:|---:|
| private-png / smart | 3,003,050 | 3,003,050 | 8.724 | 8.116 |
| private-png / lossless | 7,999,475 | 7,999,475 | 2.608 | 2.365 |
| private-png / jpeg | 1,181,912 | 1,181,804 | 2.317 | 1.592 |
| public-iphone5s / smart | 400,701 | 475,433 | 5.332 | 2.547 |
| public-iphone5s / lossless | 3,436,936 | 3,436,936 | 0.815 | 1.093 |
| public-iphone5s / jpeg | 1,033,852 | 1,043,007 | 2.325 | 1.521 |

iPhone 5s 智能档的内部整图分数旧 77.06、新 80.88，局部旧 73.83、新 75.92；JPEG 档旧 89.14、新 89.86。体积与速度受搜索、质量和元数据策略共同影响，这些有损结果不能当严格等画质优势。

额外 [高/极限/自定义模式单次检查](mode-smoke.json) 3 次均成功；[匿名私有输出检查](privacy-smoke.json) 旧/新各 1 次成功。这 5 次不混入主表三轮统计。

复测先用旧版完整插件和首轮原生构建运行：`python -B tools/benchmark-native.py --native <INITIAL_EXE> --python-plugin <OLD_PLUGIN> --output <FRESH_INITIAL_DIR> --private <AUTHORIZED_PNG> --heic <AUTHORIZED_HEIC>`。再以修复后的构建运行：`python -B tools/benchmark-native.py --native <FIXED_EXE> --output <FRESH_FIXED_DIR> --inputs public-iphone5s`。公开手机原件须位于 `--public-cache` 的 originals 下并通过内置 SHA256 校验；原创样本由工具生成，无网络上传。
