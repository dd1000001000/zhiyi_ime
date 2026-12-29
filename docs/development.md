# 开发说明

给想从源码编译或改代码的人：环境、构建、推荐模型怎样工作、源码约定和全部文档的索引。

## 环境要求

- Windows 10/11 x64
- Visual Studio 2022 或更新版本，装“使用 C++ 的桌面开发”。构建脚本用 vswhere 找最新的一个，可用环境变量 `VS_PATH` 指定。
- CMake 3.15 以上（用 Visual Studio 自带的即可）
- Python 3.10 以上，做安装包用 3.13

## 公开范围

公开仓库有输入法的全部源码、构建和打包脚本、生成词典的工具和 [Feather 推理基准](intel-npu.md)。其他测试、调试和基准工具不公开，CMake 只在它们的目录存在时才构建。

## 构建

```cmd
git clone https://github.com/dd1000001000/zhiyi_ime
cd zhiyi_ime
python scripts\fetch_deps.py
build_laya.bat
```

- `fetch_deps.py` 按 `scripts\deps.lock.json` 下载依赖并核对 SHA-256：ONNX Runtime、WebView2 SDK、推荐模型、n-gram、语言包等。
  只要能编译，用 `--group runtime --group webview2` 就够。
- `build_laya.bat` 用 Ninja 做 Release 构建，产物在 `build\`。
- `build.bat` 用 Visual Studio 生成器，`build.bat debug` 是 Debug 构建，产物在各目录的 `Debug\` 或 `Release\` 里。
- 生成运行时词典见 [scripts/README.md](../scripts/README.md)，词典数据见 [data/README.md](../data/README.md)。
- 没有模型时输入法照常工作，只是没有上文推荐、模型组句和联想。

主要的 CMake 选项：

| 选项 | 默认 | 作用 |
|---|---|---|
| `CXXIME_PRODUCTION_BUILD` | `ON` | 开：数据从程序旁边的 `data\` 读取。关：直接读源码的 `data\`，上面两个脚本用的是关 |
| `CXXIME_ENABLE_HOST_DIAGNOSTICS` | `OFF` | 编入宿主程序诊断 |
| `CXXIME_BUILD_HOST_PROBE` | `OFF` | 编译宿主诊断用的探测程序 |

设置程序和服务端只有 64 位。32 位构建只生成 TSF 和 IMM 模块。

### 试用自己的版本

TSF 模块要注册才能用，最简单的办法是做一个安装包装上，见 [自己构建安装包](build-installer.md)。
模块在程序启动时加载，装好后要重新打开目标程序。查看哪些程序加载了哪个版本：

```powershell
Get-Process | ForEach-Object { $_.Modules } | Where-Object ModuleName -like 'zhiyi_tsf*' | Select-Object FileName
```

### 持续集成

推送到 `main` 和提交合并请求时，GitHub Actions 编译 x64 程序、生成词典（`windows-ci.yml`），
并编译正式版用的 x64 和 32 位文件（`release-binaries.yml`）。安装包只在推送版本标签时构建，见 [RELEASING.md](../RELEASING.md)。

版本号在根目录的 `VERSION`，更新说明在 `docs/release-notes/`。

## 推荐模型（Laya）

安装包带一个模型 [zhen-feather](https://huggingface.co/zhiyi-ime/zhiyi-zhen-feather-E25M)，做三件事，设置里各有一个开关：

| 功能 | 配置项 | 做法 |
|---|---|---|
| 按上文选词 | `laya.rank` | 读光标前的文字，从最前面、能对上全部输入的候选里挑一个，加星标 |
| 按上文组长句 | `laya.compose` | 由解码器按打出的音节写出整句 |
| 联想 | `laya.next_words` | 上屏后写出接下来可能的词，见 [联想](next-words.md) |

- 模型默认用 ONNX Runtime 在 CPU 上运行，默认 4 个线程。三个功能都关掉时不加载。
- [可选的 Intel NPU 支持](intel-npu.md)把三个功能共用的编码器交给 OpenVINO，解码器仍用 CPU。普通构建不依赖 OpenVINO。开发工具 `zhiyi-npu-bench` 也可以测试显卡。
- 模型文件在 `models\laya\`（安装后是程序目录的 `laya\`）。训练代码和训练数据不公开。
- 另有简体、繁体各一个词语 n-gram，在 `ngram\`。它们和模型一起给候选打分；繁体的只在用到繁体时加载。
- 代码在 `engine/src/laya_rerank.cc` 和 `engine/src/laya/`。`Reranker` 管理会话和推理，`DecoderComposer` 组句，`NextWords` 写联想，`Ngram` 读 n-gram。

**上文从哪里来。** 开始输入时，TSF 模块读取输入框里光标前的文字，经 `SET_CONTEXT` 发给服务端。程序不让读时，改用刚才上屏的文字。
密码框和标为私密的输入框不读取。详见 [隐私说明](privacy.md)。

**为什么打字不会等模型：**

- 同一段上文只算一次。它在每一层的键和值留在内存里，之后每个键只算新打的部分（`laya.context_cache`）。
- 长句在后台算（`server/src/continuation_worker.cc`）。按键时先给出词频组的句子，停顿 `laya.continuation_delay_ms` 后模型才开始算，
  算完再通知 TSF 模块来取。期间继续打字，旧的结果就作废。
- 后台加载 Feather 时在内存里准备权重。分词器首次加载后写入[本机缓存](path-resolution.md#模型缓存)，以后直接映射。

选词的规则和它与词频、学习记录的先后见 [候选排序](candidate-ordering.md)。全部 `laya.*` 配置项见 [设置指南](settings-guide.md#配置文件)。

语音识别和离线翻译用另外的模型，由用户在设置里下载，见 [语音输入](voice-input.md) 和 [学习模式](learning-mode.md)。
也可以用插件换掉内置的模型，见 [模型插件](model-plugins.md)。

## 源码约定

- 整个程序按 GPL-3.0-only 发布。来自 CxxIME 的文件保留 Apache License 2.0 声明，新文件的第一行写
  `// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.`
- 内部的命名空间、宏和 CMake 目标用 `cxxime` / `CXXIME_`，便于合并上游。对外的文件名、注册信息和数据目录用 `zhiyi` / `ZhiyiIME`。
- 对 CxxIME 的改动列在 [NOTICE](../NOTICE)，第三方组件列在 [THIRD_PARTY_NOTICES.txt](../THIRD_PARTY_NOTICES.txt)。加依赖时一并更新。
- 代码格式由 `.clang-format` 和 `.editorconfig` 规定，换行符由 `.gitattributes` 规定。`.bat` 文件只用 ASCII 和 CRLF。
- 改管道协议前先看 [改协议的规则](ipc-architecture.md#改协议的规则)。
- 界面文字有简体、繁体、英文三份（`data/ui.*.json`），要一起改。

## 文档索引

**使用**

| 文档 | 内容 |
|---|---|
| [新手入门](getting-started.md) | 安装后的第一步 |
| [设置指南](settings-guide.md) | 每个设置页面、任务栏菜单、配置文件的全部字段 |
| [安装、更新与卸载](installation.md) | 安装程序、多版本安装、卸载、诊断包、命令行参数 |
| [离线包](offline-packages.md) | 不能上网时安装翻译模型、语音模型和语言包 |
| [隐私说明](privacy.md)（[English](privacy.en.md)） | 会记录什么、存在哪里、什么时候联网 |

**输入方式**

| 文档 | 内容 |
|---|---|
| [输入方案包](schemes.md) | 自定义双拼和辅助码方案 |
| [辅助码](aux-code.md)（[English](aux-code.en.md)） | 用字形缩小同音候选 |
| [注音](zhuyin.md)、[粤拼](jyutping.md) | 繁体的两种拼音类输入方式 |
| [码表](shape-tables.md) | 导入形码码表，内置的繁体码表 |
| [U / V 模式](uv-mode.md) | 拆字、数字、日期、计算等 |
| [标点](punctuation.md) | 中英文标点和自定义标点 |

**功能**

| 文档 | 内容 |
|---|---|
| [联想](next-words.md) | 上屏后的下一个词 |
| [学习模式](learning-mode.md) | 候选翻译、语言包、离线翻译 |
| [语音输入](voice-input.md)（[English](voice-input.en.md)） | 用法、模型、实现 |
| [快捷短语](custom-phrases.md) | 自定义短语 |
| [皮肤](skins.md)（[English](skins.en.md)） | 使用和制作皮肤 |
| [模型插件](model-plugins.md)（[English](model-plugins.en.md)） | 用自己的模型 |
| [让 AI 调设置](settings-mcp.md)（[English](settings-mcp.en.md)） | MCP 服务 |

**实现**

| 文档 | 内容 |
|---|---|
| [架构总览](architecture.md) | 模块和数据流 |
| [IPC 架构](ipc-architecture.md) | 三个命名管道和协议规则 |
| [共享资源预加载](shared-resources.md) | 共享资源、全局状态、热重载 |
| [路径解析](path-resolution.md) | 程序和数据的目录、路径函数 |
| [候选框](candidate-window.md) | 位置、展开面板、毛玻璃、Source 2 游戏 |
| [候选排序](candidate-ordering.md) | 查词、排序、学习、推荐、分页 |
| [五笔默认排序](wubi-candidate-ranking.md) | 五笔候选的先后怎样算出 |
| [词典系统设计](dictionary.md) | 二进制格式和构建流程 |
| [用户词库与候选偏好](user-dictionary.md) | 用户词和学习记录的存储 |
| [查询预算与候选收集](query-control.md) | 限制一次查询的扫描量和时间 |
| [短输入快速路径](short-input-fast-path.md) | 短码索引和缓存 |
| [组合输入](ascii-composer.md) | 中英文切换键、输入中的英文和符号 |
| [快捷键的点按与长按](key-gestures.md) | 点按、长按、打断 |
| [日志与追踪](observability.md) | 诊断日志的内容和格式 |

**构建与发版**

| 文档 | 内容 |
|---|---|
| [自己构建安装包](build-installer.md)（[English](build-installer.en.md)） | 打包、和正式版对照、验证下载 |
| [RELEASING.md](../RELEASING.md)（英文） | 发版流程 |
