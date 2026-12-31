# 知意输入法（Zhiyi IME）

[English](README_EN.md) | **中文** | [官网](https://dd1000001000.github.io/zhiyi_ime/)

[![C++](https://img.shields.io/badge/C%2B%2B-17-00599C?style=flat-square&logo=cplusplus&logoColor=white)](https://en.cppreference.com/w/cpp/17)
[![Windows](https://img.shields.io/badge/Windows-10%2F11-0078D6?style=flat-square&logo=windows&logoColor=white)](https://www.microsoft.com/windows)
[![macOS](https://img.shields.io/badge/macOS-知意_Mac_版-000000?style=flat-square&logo=apple&logoColor=white)](https://github.com/dd1000001000/zhiyi_ime_mac)
[![Linux](https://img.shields.io/badge/Linux-社区移植版-FCC624?style=flat-square&logo=linux&logoColor=black)](https://github.com/xinwf/zhiyi-ime-linux)
[![CMake](https://img.shields.io/badge/CMake-3.15%2B-064F8C?style=flat-square&logo=cmake&logoColor=white)](https://cmake.org)
[![Windows CI](https://img.shields.io/github/actions/workflow/status/dd1000001000/zhiyi_ime/windows-ci.yml?branch=main&label=Windows%20CI&style=flat-square)](https://github.com/dd1000001000/zhiyi_ime/actions/workflows/windows-ci.yml)
[![Release](https://img.shields.io/github/v/release/dd1000001000/zhiyi_ime?style=flat-square)](https://github.com/dd1000001000/zhiyi_ime/releases/latest)
[![License](https://img.shields.io/github/license/dd1000001000/zhiyi_ime?style=flat-square)](LICENSE)
[![Models](https://img.shields.io/badge/Models-Hugging_Face-6E40C9?style=flat-square&logo=huggingface)](https://huggingface.co/zhiyi-ime)

> 轻量 · 开源 · 懂上文 —— 根据光标前的文字推荐候选的 Windows 中英文输入法；Mac 版见 [zhiyi_ime_mac](https://github.com/dd1000001000/zhiyi_ime_mac)，Linux 版见 [@xinwf](https://github.com/xinwf) 移植并维护的 [zhiyi-ime-linux](https://github.com/xinwf/zhiyi-ime-linux)（支持 Fcitx 4 / 5）
>
> **关于 Linux 版**：它是第三方的社区移植，由原作者独立开发、发布和维护，不是知意官方版本。我们没有审核或测试它的代码和安装包，不对其功能、安全性和使用后果作任何保证，也不承担责任；请自行判断后使用，问题请到[它的仓库](https://github.com/xinwf/zhiyi-ime-linux/issues)反馈。

<a href="docs/media/zhiyi-intro.mp4"><img src="docs/media/zhiyi-intro-preview.webp" alt="知意输入法宣传视频" width="100%"></a>

<p align="center"><a href="docs/media/zhiyi-intro.mp4">▶ 观看宣传视频：四个人，四段前文（1 分 58 秒 · 中文配音 · 中英字幕）</a></p>

## 功能简介

**懂上文**

- **按上文推荐**：一个在本机运行的小模型读取光标前的文字，把最合适的候选放到第一位，并标上蓝紫色星标（如“权利 / 权力 / 全力”）。
  它也按上文组长句，并在你打完一个词后列出接下来可能要打的词（[联想](docs/next-words.md)）。模型在 CPU 上运行，不联网
- **自学习**：选过的词往前排；选错了，刚上屏就按退格可以撤销这次学习

**多种语言和输入方式**

- **简体中文**：全拼（支持简拼 `zgr` → 中国人、混拼 `wsyige` → 我是一个）、五笔 86、双拼（微软、小鹤、自然码、搜狗、智能ABC、首道，也能导入[自己的方案](docs/schemes.md)）
- **繁体中文**：原生繁体词库，字形可选台湾、香港、通用；输入方式有拼音、双拼、[注音](docs/zhuyin.md)、[粤拼](docs/jyutping.md)、
  五笔 86（繁體）、倉頡五代、倉頡三代、速成、行列 30
- **英文**：单词联想和拼写纠错，或普通的英文键盘。中文模式下打出完整的英文单词也会出现在候选里
- **[形码码表](docs/shape-tables.md)**：导入自己的码表（Rime `.dict.yaml`、`.cin`、纯文本等），支持自动造词
- 轻按 Shift 在勾选的语言之间切换，Ctrl + 空格切换输入方式，按键都能改；每种输入方式各有一份设置

**打字更顺手**

- **[辅助码](docs/aux-code.md)**：拼音后面加部件、五笔或笔画的码来选字，句子中间的字也可以
- **模糊音**：十组，可以逐组开关，也有川渝、两湖、江浙沪、闽台、广东五个方案；模糊匹配的词会标出正确拼音
- **[语音输入](docs/voice-input.md)**：按快捷键说话，在本机识别，模型在设置里下载
- **[快捷短语](docs/custom-phrases.md)**、**[U 模式和 V 模式](docs/uv-mode.md)**（笔画和部件查字、中文数字、日期、算式）、**[自定义标点](docs/punctuation.md)**、表情和符号
- **[自定义词表](docs/settings-guide.md#自定义词表)**：导入搜狗细胞词库、Rime 词库和文本词表，或自己添加词

**边打字边学外语**

- **[学习模式](docs/learning-mode.md)**：在候选旁边显示它的外语意思和词性，也可以按 Ctrl + 数字直接打出译文（`xianzai` 按 Ctrl+1 打出 `now`）。
  中文候选可以翻成英、日、韩、法、德、西、俄语，英文候选可以翻成中、日、韩、法、德、西、俄语。
  翻译来自离线语言包，中英两个方向随安装包提供，其余在设置里下载；语言包里没有的词可以用本机翻译模型补上

**外观和设置**

- **候选框**：竖排或横排，横排时按 ↓ 可以[展开更多候选](docs/candidate-window.md#横排展开更多候选issue-69)；浅色、深色或自己的[皮肤](docs/skins.md)
- **个人主页**：打字数、热力图和模型帮了多少忙，只有数字，不记内容
- **[自定义模型插件](docs/model-plugins.md)**：选词、组句、联想、翻译、语音和高级模型的各项功能都可以换成你自己的模型，例如 DeepSeek、Ollama
- **[高级模型](docs/settings-guide.md#实验室)**：在“实验室”页打开，模型用到时才下载，在本机运行：拼音、英文、数字混着打再转成整句，改错别字，更准的选词和联想，默认关闭
- **[让 AI 调设置](docs/settings-mcp.md)**：在“高级”页打开后，支持 MCP 的 AI 软件可以查看和修改设置，默认关闭
- **备份和迁移**：设置、词库和学习记录导出成一个文件，换电脑时导入；数据可以放到别的盘
- 界面语言有简体中文、繁體中文和 English

**隐私**：选词、组句、学习模式、翻译、语音识别的内置模型和高级模型都在本机运行，输入内容不会上传。你选用的第三方模型插件和你连接的 AI 软件由它们自己决定是否联网。
用户体验改进计划默认关闭，记录只保存在本机。详见[隐私说明](docs/privacy.md)。

<img src="docs/media/learning-mode.png" alt="学习模式：中文候选翻成英语和日语，英文候选翻成中文" width="100%">

## 安装说明

**系统要求**：Windows 10 / 11（64 位）。

1. 从 [Releases](https://github.com/dd1000001000/zhiyi_ime/releases/latest) 下载最新的 `zhiyi-v<版本>-setup.exe`，双击运行并按提示安装（需要管理员权限）。
   GitHub 打不开时，可以到魔搭社区的[知意输入法离线包](https://www.modelscope.cn/models/dd1000001000/zhiyi_packages/files)下载，安装包在 `installers/windows/` 里。
2. 按 `Win + 空格` 切换到“知意输入法”。
3. 右键任务栏上的“中/英”，选“设置…”打开设置。

第一次用，看[新手入门](docs/getting-started.md)；每个选项的说明见[设置指南](docs/settings-guide.md)；没有互联网的电脑见[离线包](docs/offline-packages.md)。

- **更新**：有新版本时，打开设置会提醒你，点“立即更新”即可。已经打开的程序要重新打开才会用上新版本。
- **换电脑或重装**：在设置的“词库”页“导出…”，到新电脑上“导入…”。
- **卸载**：在 Windows“设置 > 应用 > 已安装的应用”中卸载，可以选择是否保留个人数据（`%USERPROFILE%\zhiyi\`），见[安装、更新与卸载](docs/installation.md#卸载)。

## 交流群

QQ 群“知意输入法交流群”，群号 **477643111**，扫码或搜索群号加入。

<img src="docs/media/qq-group.png" alt="知意输入法交流群的二维码，群号 477643111" width="240">

## 模型

选词、组句和联想的模型、词语 n-gram 和离线翻译模型都是知意自己训练的，结构、训练和评测见
[Hugging Face](https://huggingface.co/zhiyi-ime) 上的模型卡。

- **随安装包提供**：[zhen-feather-1225](https://huggingface.co/zhiyi-ime/zhiyi-zhen-feather-E25M)（选词、组句、联想），简体、繁体和粤语各一份词语 n-gram。
- **在设置里下载**：翻译模型 V5（约 360 MB，“学习”页）；语音模型 SenseVoice-Small（约 240 MB）或 Qwen3-ASR-0.6B（约 680 MB，“语音输入”页），这两个不是知意训练的；
  高级模型 0.5B（约 710 MB）或 1.7B（约 1.5 GB，适合独立显卡，“实验室”页），由知意在 Qwen2.5-0.5B 和 Qwen3-1.7B-Base 上微调。

## 致谢

知意输入法基于 [CxxIME](https://github.com/deanxyuan/cxx-ime) 修改而来，感谢以下项目：

- [CxxIME](https://github.com/deanxyuan/cxx-ime)：输入法框架、拼音引擎、候选窗与设置程序（Apache License 2.0）
- [rime-ice（雾凇拼音）](https://github.com/iDvel/rime-ice)：中文拼音词库与英文词表（GPL-3.0）
- [Laya](https://huggingface.co/convaiinnovations/laya)：上文推荐模型的结构与蒸馏用的老师模型（Apache-2.0）
- [mmBERT](https://huggingface.co/jhu-clsp/mmBERT-small)：上文推荐模型的编码器 mmBERT-small（MIT）
- [LMT-60](https://huggingface.co/NiuTrans/LMT-60-0.6B)（NiuTrans）：离线翻译模型的底座（Apache-2.0）
- [Hy-MT2](https://huggingface.co/tencent/Hy-MT2-7B)（腾讯混元）：离线翻译的第 1 版模型（1.8B）和蒸馏用的老师模型（7B，v4 起还有 [30B-A3B](https://huggingface.co/tencent/Hy-MT2-30B-A3B)）（Apache-2.0）
- [Qwen3.5-9B](https://huggingface.co/Qwen/Qwen3.5-9B)（通义千问）：1.4V2-Long-L18 起各版模型选词、部分版本组句蒸馏用的老师模型，经 LoRA 微调（Apache-2.0）
- [Qwen3-1.7B-Base](https://huggingface.co/Qwen/Qwen3-1.7B-Base) 与 [Qwen3-4B-Base](https://huggingface.co/Qwen/Qwen3-4B-Base)（通义千问）：联想蒸馏用的老师模型（Apache-2.0）
- [Qwen2.5-0.5B](https://huggingface.co/Qwen/Qwen2.5-0.5B) 与 [Qwen3-1.7B-Base](https://huggingface.co/Qwen/Qwen3-1.7B-Base)（通义千问）：高级模型 0.5B 和 1.7B 的底座（Apache-2.0）
- [幽默输入法](https://github.com/Sraw/youmo-ime)：词语 n-gram 的底座（它的拼音语言模型）和混合用的工具（LGPL-2.1-or-later）；其底座来自 [libime](https://github.com/fcitx/libime)（LGPL-2.1-or-later），混入的网页来自 [FineWeb-2](https://huggingface.co/datasets/HuggingFaceFW/fineweb-2)（ODC-By）和 [Common Crawl](https://commoncrawl.org)
- [CSL](https://github.com/ydli-ai/CSL)（中文科学文献数据集，Apache-2.0）：词语 n-gram 混入的科研文本，以及 zhen-feather 系列的部分训练文本
- [rime-stroke（五笔画）](https://github.com/rime/rime-stroke)（LGPL-3.0）、开放词典网的[汉语拆字字典](https://github.com/kfcd/chaizi)（CC BY 3.0）、[pinyin-data](https://github.com/mozillazg/pinyin-data)（MIT）：U 模式的笔画、拆字和读音
- [llama.cpp](https://github.com/ggml-org/llama.cpp)：离线翻译模型和高级模型的运行库（MIT，随模型下载）
- [LCCC](https://github.com/thu-coai/CDial-GPT)（MIT）与 [C4](https://huggingface.co/datasets/allenai/c4) 中文部分（ODC-BY）：模型蒸馏的部分语料
- [Tatoeba](https://tatoeba.org)（CC BY 2.0 FR）与 [C4](https://huggingface.co/datasets/allenai/c4) 的英、日、韩、法、德、西、俄、越文部分（ODC-BY）：离线翻译模型 v3 的外语原文
- [SkyPile-150B](https://huggingface.co/datasets/Skywork/SkyPile-150B)（昆仑万维天工 Skywork，Skywork Community License）：长拼音组句的部分训练文本，离线翻译模型 v3 的中文句子，以及 1.4V2-Long-L18 / Long-L12 选词数据和 Long-L12 组句数据的一部分
- [SODA](https://huggingface.co/datasets/allenai/soda)（CC BY 4.0）、Tatoeba 与 C4 英文部分：1.4V2-Long-L18 / Long-L12 英文选词数据的文本
- [FineWeb](https://huggingface.co/datasets/HuggingFaceFW/fineweb) 与 [FineWeb-2](https://huggingface.co/datasets/HuggingFaceFW/fineweb-2)（ODC-By 1.0）：1.4V2-Long-L12 起选词数据里的网页，ML-pumpkin-1026 的繁体中文、粤语、日文、韩文、越南文文本，zhen-feather 系列的训练文本，粤语词语 n-gram 的文本
- [粤语维基百科](https://zh-yue.wikipedia.org)（CC BY-SA 4.0）：ML-pumpkin-1026 粤拼组句的部分文本
- [rime-wubi86-jidian](https://github.com/KyleBing/rime-wubi86-jidian)（Apache-2.0）：五笔 86 码表
- [OpenCC](https://github.com/BYVoid/OpenCC)（Apache-2.0）、[rime-luna-pinyin](https://github.com/rime/rime-luna-pinyin)（LGPL-3.0）、[libchewing-data](https://github.com/chewing/libchewing-data)（LGPL-2.1-or-later）：繁体的转换表、读音、台湾词语和注音
- [rime-cantonese](https://github.com/rime/rime-cantonese)（CC BY 4.0，有修改）与 [words.hk（粵典）](https://words.hk)（公有领域）：粤拼的读音、词语和香港词频，混输分词用的粤语词
- [jieba](https://github.com/fxsjy/jieba) 与 [jieba-tw](https://github.com/APCLab/jieba-tw)（[MIT](data/licenses/jieba-MIT.txt)）：混输分词用的简体、繁体词表
- [rime-cangjie](https://github.com/rime/rime-cangjie)（GPL）、[ibus-table-chinese](https://github.com/mike-fabian/ibus-table-chinese)（可自由再分发）、[rime-array](https://github.com/rime/rime-array)（GPL-3.0，行列输入法另有[公众授权](data/licenses/Array-Input-Method-Public-License.txt)）：倉頡五代、倉頡三代和速成、行列 30 的码表
- [wordfreq](https://github.com/rspeer/wordfreq)：英文词频（CC BY-SA 4.0）
- [万象拼音](https://github.com/amzxyz/rime-wanxiang)、水杉输入法、青简输入法：双拼三码辅助码和聚拢键的规则参考（没有使用它们的代码）
- [ONNX Runtime](https://github.com/microsoft/onnxruntime)：模型推理（MIT）
- [SenseVoice](https://github.com/FunAudioLLM/SenseVoice)（FunASR 模型许可）、[Qwen3-ASR](https://huggingface.co/Qwen/Qwen3-ASR-0.6B)（Apache-2.0）、[Silero VAD](https://github.com/snakers4/silero-vad)（MIT）、[Nemotron 3 Diarization](https://huggingface.co/nvidia/Nemotron-3-Diarization)（OpenMDW-1.1）：语音输入的模型
- [DirectML](https://github.com/microsoft/DirectML)：语音识别的显卡推理（微软 DirectML 许可，可再分发）

学习模式的语言包由大语言模型（GLM、Gemma）离线生成后经自动检查和人工修订，词表按 GPL-3.0 公开在
[zhiyi-glossary](https://github.com/dd1000001000/zhiyi-glossary)，欢迎纠错。

## 许可

知意输入法按 [GPL-3.0-only](LICENSE) 发布。其他部分：

- 知意自己训练的模型（各版上文推荐模型，离线翻译模型 v2、v3、v4、V5）的权重：[Apache-2.0](data/licenses/Apache-2.0.txt)（2026-10-20 前为 GPL-3.0-only）。
- 词语 n-gram：简体随其底座按 [LGPL-2.1-or-later](data/licenses/LGPL-2.1.txt)，繁体按 Apache-2.0，粤语按 [CC BY 4.0](data/licenses/CC-BY-4.0.txt)。
- 语音模型和 llama.cpp 运行库不是知意的，保持各自的许可，许可证随下载附带。

完整声明见 [NOTICE](NOTICE) 和 [THIRD_PARTY_NOTICES.txt](THIRD_PARTY_NOTICES.txt)。

## 开发

安装包由 GitHub Actions 构建。编译和开发见[开发说明](docs/development.md)，自己构建或核对安装包见[构建安装包](docs/build-installer.md)。

## Star History

[![Star History Chart](https://api.star-history.com/svg?repos=dd1000001000/zhiyi_ime&type=Date)](https://star-history.com/#dd1000001000/zhiyi_ime&Date)
