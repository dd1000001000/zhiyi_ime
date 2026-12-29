# 在 Intel NPU 上运行 Feather 编码器

知意默认在 CPU 上离线推理。Windows x64 的服务端可以把内置推荐模型的八层 Transformer 编码器交给 Intel NPU。选词、联想和组长句共用它，分词、词语 n-gram、输出层、逐步解码和候选搜索仍由 CPU 完成。插件、语音、翻译和高级模型各用自己的推理方式。

这是一项实验功能。不同设备的计算精度会影响相近分数的排序。短输入还要付出提交请求和搬运数据的时间，使用 NPU 未必更快。建议先在自己的机器上测一次。

## 准备可选推理包

需要使用这版代码构建的 64 位服务端、与驱动兼容的 Intel NPU，以及 [依赖清单](../scripts/deps.lock.json)中的 zhen-feather-1222。普通构建和安装包不带 OpenVINO。只在准备文件和执行 Python 测试时需要 Python。使用输入法时不运行 Python，也不联网下载模型。

在源码根目录的 PowerShell 中执行。下例使用 64 位 Python 3.12 和 [开发说明](development.md)中的 MSVC、Ninja 环境。

```powershell
py -3.12 -m venv out/npu-venv
$py = ".\out\npu-venv\Scripts\python.exe"
& $py -m pip install -r scripts/npu/requirements.txt
& $py scripts/fetch_deps.py --group runtime --group webview2 --group model
& $py scripts/npu/probe.py --inspect
.\build_laya.bat
& $py scripts/npu/prepare.py build/server
```

- `probe.py` 先测试 NPU 上的矩阵乘法，再把三档静态编码器的隐藏状态、键和值逐项与 ONNX Runtime CPU 比较。每项余弦相似度都应大于 0.995。`--inspect` 另外尝试导入和编译原始 ONNX。原图有条件分支、动态长度和空缓存，直接编译失败时脚本仍会继续测试拆出的编码器。
- `prepare.py` 校验原始 ONNX 的 SHA-256，生成 `npu/host.onnx`、三组 OpenVINO IR、运行库、许可文件和校验清单。它不修改 `laya/`。用其他构建目录时，将 `build/server` 换成同时包含 `zhiyi-server.exe` 和 `laya/` 的目录。
- 给同版的其他部署使用时，把整个 `npu/` 目录放在服务端程序旁边。这里包含能执行代码的 DLL，只用可信来源生成的包。更新文件前退出服务端。模型版本变化后请重新准备，切勿将旧包与新模型混用。

## 开启和回退

在 **设置 → 常规 → 上文推荐** 打开 **用 Intel NPU 运行内置模型的编码器**，或在配置文件的 `laya` 对象中设置 `"intel_npu": true`。选词、组句、联想仍可分别开关。关闭 NPU 开关即可恢复 CPU。切换设备时服务端在后台重新加载模型并清空相关缓存。

- 通过调试输出 `[ZhiyiIME][laya]` 查看加载结果。`OpenVINO NPU encoder` 后是实际设备名。`CPU fallback` 后是失败原因。包缺失、模型或文件校验失败、驱动或设备不可用时，原 CPU 会话仍可提供推理。
- 一次请求只占用一个推理请求对象。设备忙时并发请求走 CPU，超出支持长度的输入也完整交给原模型。硬件推理失败会让本次加载的模型停用加速，修复后关掉再打开开关即可重试。
- 服务端仅从可执行文件旁的 `npu/` 加载 OpenVINO C 接口。改变 `laya.model_dir` 只改变模型位置。加速关闭时无需推理包或 OpenVINO SDK。

## 复测 CPU、NPU 和显卡

在配置了 MSVC 的终端中构建单独的开发工具。普通构建不会自动构建它。测显卡时用 `--with-gpu` 加入 GPU 插件，并根据探测到的实际编号选择设备。输入法设置中只开放 Intel NPU。

```powershell
cmake --build build --target zhiyi-npu-bench
& $py scripts/npu/probe.py --with-gpu
& $py scripts/npu/prepare.py build/server --with-gpu
& $py scripts/npu/benchmark.py build/server --ngram models/ngram/zh.ngram --repeat 0
& $py scripts/npu/benchmark.py build/server --ngram models/ngram/zh.ngram --devices CPU CPU-original NPU GPU.0 GPU.1 --iterations 480 --paced 100 --repeat 5 --output build/feather-benchmark.json
```

只测 CPU 和 NPU 时可省去两行带 `--with-gpu` 的命令，并去掉显卡编号。也可以只选 `--devices CPU GPU.0`。每个设备都在独立进程运行，设备顺序逐轮轮换。每档编译结果必须报告指定执行设备。计时阶段检查每个场景实际完成的设备调用总数，遇到非预期 CPU 回退直接报错。

- `--repeat 0` 只做输出和回退检查。默认在计时前检查，可用 `--no-check` 跳过。程序比较候选概率和各项首选，检查超时、并发、长度边界，在临时目录验证缺少推理包、模型摘要不符和文件不全时的 CPU 结果。
- `CPU-original` 使用改造前的 ONNX Runtime 等待策略。当前 `CPU` 和所有加速配置都在最后一次 `Run` 返回后停止 CPU 工作线程空转。加速配置的辅助会话还会在等待设备时让空闲线程休眠。
- `--iterations` 是每种选词场景的请求数。联想是其四分之一，六音节组句是其八分之一。`--paced` 单独指定每秒 5 次请求的次数，设为 0 跳过。每个场景先执行 8 次预热。加载和第一次选词单独计时。
- 计时覆盖 [C++ 模型入口](../scripts/npu/benchmark.cpp)，包括组装输入、上文缓存、推理、联想或组句搜索。候选由固定样例提供，联想可用 `--ngram` 加载词语模型。测试不包含键盘事件、查词、服务端通信和窗口绘制。
- CPU 占用按 `GetProcessTimes` 取得整个测试进程的用户态与内核态时间之和，除以场景墙钟时间和逻辑处理器数，再乘 100%。模拟输入把两次请求之间的等待计入占用，单次延迟不含这段等待。JSON 另含单次 CPU 时间、吞吐量和每轮原始汇总。

## 一台机器上的实测

2026 年 12 月 29 日，Windows 11 x64（26300），Core Ultra 7 265K（20 个逻辑处理器），Intel AI Boost 3720（驱动 32.0.100.4778），Intel Graphics 核显（32.0.101.9033）和 GeForce RTX 5060 Ti（621.47）。MSVC Release 构建，ONNX Runtime 1.24.4，OpenVINO 2026.4.1。CPU 线程数设为 4，三种加速设备使用同一组编码器和 CPU 输出层。显卡数据只适用于这里的 OpenVINO 路径，不能据此推断 CUDA 或 DirectML 的性能。

每格为 **单次延迟 P50（毫秒） / 测试进程 CPU 占用**，均取五轮结果的中位数。每轮每种配置包含 4 组各 480 次选词、120 次联想、60 次组句和 100 次模拟输入。每次选词有 14 个候选。模拟打字复用上文，其他各行都连续请求。切换上文时轮换 8 段文本，超过 4 条上文缓存的容量。

| 场景 | CPU（原版） | CPU（当前） | Intel NPU | Intel 核显 | RTX 5060 Ti |
|---|---:|---:|---:|---:|---:|
| 模拟打字（5 次/秒） | 4.79 / 14.86% | 4.93 / 0.48% | 6.39 / 0.09% | 6.18 / 0.19% | 7.19 / 0.21% |
| 复用上文 | 4.24 / 19.97% | 4.29 / 19.24% | 3.36 / 4.39% | 5.08 / 6.10% | 6.51 / 5.72% |
| 切换短上文 | 6.45 / 19.83% | 6.52 / 18.44% | 6.07 / 3.80% | 9.68 / 5.55% | 12.43 / 5.52% |
| 切换中等上文 | 12.54 / 19.61% | 12.59 / 18.67% | 9.03 / 4.21% | 12.05 / 6.03% | 18.58 / 5.64% |
| 切换长上文 | 18.30 / 19.64% | 18.45 / 18.63% | 12.42 / 4.04% | 14.70 / 6.02% | 26.90 / 5.61% |
| 联想 | 13.98 / 19.33% | 13.68 / 13.60% | 16.34 / 9.46% | 16.85 / 10.18% | 17.51 / 9.76% |
| 六音节组句 | 42.08 / 19.88% | 40.87 / 14.00% | 46.05 / 10.60% | 46.46 / 11.51% | 47.89 / 11.16% |

- 日常输入间隔内，停止空转让 CPU 模式的占用从 14.86% 降到 0.48%。NPU 模式进一步降至 0.09%，但每次请求的中位延迟增加 1.46 毫秒。这三者的 P95 分别为 5.75、6.25 和 6.84 毫秒。
- 连续切换长上文时，NPU 相比当前 CPU 将中位延迟缩短 32.7%，P95 从 20.70 降至 13.68 毫秒。联想和组句仍以 CPU 解码为主，这台机器上纯 CPU 延迟更低。
- 驱动缓存已预热。仅加载 `Reranker` 的中位耗时约为 CPU 1.17 秒、NPU 1.93 秒、核显 4.49 秒、独显 3.39 秒。首次在本机编译会更久。这里从 JSON 创建分词器，实际服务端可使用缓存。
- 5 种配置共计时 55,000 次请求。每种加速设备完成 18,500 次编码，次数均与预期相符。独立校验中，三个设备的选词（140 组，含繁体和英文补全）、联想（32 组）和组句（32 组）首选均与 CPU 一致。NPU 的候选概率平均绝对差约 0.00079，最大约 0.02874。这组固定样例只检查与 CPU 的一致性，不代表输入法在真实语料上的准确率。

## 实现边界

[准备脚本](../scripts/npu/prepare.py)保留了动态的分词嵌入、旋转位置编码、注意力掩码和各输出层，在选词和组句两条路径中插入同一个 ONNX Runtime 自定义算子。在 [OpenVINO 的 NPU 插件](https://docs.openvino.ai/2026/openvino-workflow/running-inference/inference-devices-and-modes/npu-device.html)上编译固定形状的编码器，使用本机驱动，发布文件中不写入硬件专用的编译结果。

[运行时代码](../engine/src/laya/npu_encoder.cpp)按新输入长度选择能容纳它的最小档位（32、96 或 192 个 token），另给已有缓存留 144 个位置。新旧键分别补齐，两种掩码都屏蔽补齐部分。返回前裁掉多余位置，保持原有的 KV 布局。上下文只需编码一次，之后同一段上文的每个键都可复用缓存。逐步解码继续调用原始 ONNX 会话。
