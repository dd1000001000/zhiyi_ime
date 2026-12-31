# Zhiyi IME (知意输入法)

**English** | [中文](README.md) | [Website](https://dd1000001000.github.io/zhiyi_ime/)

[![C++](https://img.shields.io/badge/C%2B%2B-17-00599C?style=flat-square&logo=cplusplus&logoColor=white)](https://en.cppreference.com/w/cpp/17)
[![Windows](https://img.shields.io/badge/Windows-10%2F11-0078D6?style=flat-square&logo=windows&logoColor=white)](https://www.microsoft.com/windows)
[![macOS](https://img.shields.io/badge/macOS-Zhiyi_for_Mac-000000?style=flat-square&logo=apple&logoColor=white)](https://github.com/dd1000001000/zhiyi_ime_mac)
[![Linux](https://img.shields.io/badge/Linux-community_port-FCC624?style=flat-square&logo=linux&logoColor=black)](https://github.com/xinwf/zhiyi-ime-linux)
[![CMake](https://img.shields.io/badge/CMake-3.15%2B-064F8C?style=flat-square&logo=cmake&logoColor=white)](https://cmake.org)
[![Windows CI](https://img.shields.io/github/actions/workflow/status/dd1000001000/zhiyi_ime/windows-ci.yml?branch=main&label=Windows%20CI&style=flat-square)](https://github.com/dd1000001000/zhiyi_ime/actions/workflows/windows-ci.yml)
[![Release](https://img.shields.io/github/v/release/dd1000001000/zhiyi_ime?style=flat-square)](https://github.com/dd1000001000/zhiyi_ime/releases/latest)
[![License](https://img.shields.io/github/license/dd1000001000/zhiyi_ime?style=flat-square)](LICENSE)
[![Models](https://img.shields.io/badge/Models-Hugging_Face-6E40C9?style=flat-square&logo=huggingface)](https://huggingface.co/zhiyi-ime)

> Lightweight · Open source · Context-aware — a Windows Chinese/English input method that picks
> candidates by the text before the caret; for macOS see [zhiyi_ime_mac](https://github.com/dd1000001000/zhiyi_ime_mac),
> for Linux see [zhiyi-ime-linux](https://github.com/xinwf/zhiyi-ime-linux) (Fcitx 4 / 5), ported and maintained by [@xinwf](https://github.com/xinwf)
>
> **About the Linux version**: it is a third-party community port, developed, released and maintained independently by its author, and not an official Zhiyi release. We have not reviewed or tested its code or packages, give no warranty for its function or security, and accept no liability for its use. Use it at your own discretion and report problems in [its repository](https://github.com/xinwf/zhiyi-ime-linux/issues).

<a href="docs/media/zhiyi-intro.mp4"><img src="docs/media/zhiyi-intro-preview.webp" alt="Zhiyi IME intro video" width="100%"></a>

<p align="center"><a href="docs/media/zhiyi-intro.mp4">▶ Watch the intro video: four people, four stories (1:58 · Chinese voices · Chinese and English subtitles)</a></p>

## Features

Linked pages whose name does not end in `.en.md` are in Chinese.

**Knows the context**

- **Suggestions from context**: a small model on your computer reads the text before the caret, puts the best
  candidate first and marks it with a blue-purple star (权利 / 权力 / 全力). It also composes long sentences by
  context and, after each word, lists the words likely to come next ([next words](docs/next-words.md)). It runs on the CPU, offline.
- **Self-learning**: words you pick move up; Backspace right after a commit undoes what was learned.

**Languages and input methods**

- **Simplified Chinese**: full pinyin (with initials, `zgr` → 中国人, and mixed input, `wsyige` → 我是一个), Wubi 86, and
  shuangpin (Microsoft, Xiaohe, Ziranma, Sogou, Smart ABC, Shoudao, or [your own scheme](docs/schemes.md)).
- **Traditional Chinese**: a native Traditional dictionary with Taiwan, Hong Kong or general glyphs; pinyin, shuangpin,
  [Zhuyin](docs/zhuyin.md), [Jyutping](docs/jyutping.md), Wubi 86 (Traditional), Cangjie 5, Cangjie 3, Quick and Array 30.
- **English**: word completion with spelling correction, or a plain English keyboard. A complete English word typed in
  Chinese mode is offered among the candidates too. In shuangpin, Shift+U and Shift+V open U and V mode; to
  type `U`, `V` or a word such as `Video` there, press Enter to keep the letters exactly as typed. In Wubi 86, Shift+U and
  Shift+V type English: for U and V mode press the temporary-pinyin key (`` ` `` by default), then `u` or `v`.
- **[Shape-code tables](docs/shape-tables.md)**: import your own table (Rime `.dict.yaml`, `.cin`, plain text and more); new words are made automatically.
- A tap on Shift switches between the languages you tick, Ctrl + Space between input methods; the keys can be changed.
  Every input method has its own settings.

**Easier typing**

- **[Aux codes](docs/aux-code.en.md)**: add a code from a character's parts, Wubi or strokes after the pinyin to pick it, even in the middle of a sentence.
- **Fuzzy pinyin**: ten pairs, each with its own switch, and five regional presets; fuzzy matches show the correct pinyin.
- **[Voice input](docs/voice-input.en.md)**: press a key and speak; recognition runs on your computer, with a model downloaded in Settings.
- **[Phrases](docs/custom-phrases.md)**, **[U mode and V mode](docs/uv-mode.md)** (find characters by strokes or parts; Chinese
  numbers, dates, formulas), **[custom punctuation](docs/punctuation.md)**, emoji and symbols.
- **[Word lists](docs/settings-guide.md#自定义词表)**: import Sogou cell dictionaries, Rime dictionaries and text lists, or add your own words.

**Learn a language while typing**

- **[Learning mode](docs/learning-mode.md)**: each candidate shows its meaning in another language and its part of speech; Ctrl + a digit
  types the translation (`xianzai` then Ctrl+1 types `now`). Chinese candidates can be shown in English, Japanese, Korean, French,
  German, Spanish or Russian, English candidates in Chinese, Japanese, Korean, French, German, Spanish or Russian.
  Translations come from offline language packs: both Chinese-English directions are in the installer, the others are downloaded in Settings.
  A translation model on your computer can fill in the words the packs lack.

**Looks and settings**

- **Candidate window**: vertical or horizontal; in the horizontal layout, Down [opens more candidates](docs/candidate-window.md#横排展开更多候选issue-69).
  Light, dark or your own [skin](docs/skins.en.md).
- **Profile**: characters typed, a heat map and how often the models helped; numbers only, never what you typed.
- **[Model plugins](docs/model-plugins.en.md)**: use your own model, such as DeepSeek or Ollama, for word choice, sentences, next words, translation, voice and
  the functions of the advanced model.
- **[Advanced model](docs/settings-guide.md#实验室)**: turned on in the Playground page, downloaded when first needed and run on your computer. Type pinyin, English and numbers in one line and turn it
  into a sentence, correct text, and get better word choice and next words; off by default.
- **[Let AI change settings](docs/settings-mcp.en.md)**: once turned on in the Advanced page, AI apps that speak MCP can read and change settings; off by default.
- **Backup and transfer**: settings, dictionaries and learning records in one file for another computer; the data can live on another drive.
- The interface comes in Simplified Chinese, Traditional Chinese and English.

**Privacy**: the built-in models for word choice, sentences, learning mode, translation and voice and the advanced model all run on your computer; what you
type is not uploaded. Third-party model plugins you choose and the AI apps you connect decide for themselves whether they use the network.
The user experience program is off by default and keeps its records on your computer. See the [privacy notes](docs/privacy.en.md).

<img src="docs/media/learning-mode.png" alt="Learning mode: Chinese candidates in English and Japanese, English candidates in Chinese" width="100%">

## Installation

**Requirements**: Windows 10 / 11 (64-bit).

1. Download the latest `zhiyi-v<version>-setup.exe` from [Releases](https://github.com/dd1000001000/zhiyi_ime/releases/latest) and
   run it (administrator approval is needed). If GitHub is unreachable, get it from the
   [offline packages on ModelScope](https://www.modelscope.cn/models/dd1000001000/zhiyi_packages/files), in `installers/windows/`.
2. Press `Win + Space` to switch to Zhiyi IME.
3. Right-click 中/英 on the taskbar and choose Settings… to open Settings.

More, in Chinese: [first steps](docs/getting-started.md), [every setting](docs/settings-guide.md), and
[offline packages](docs/offline-packages.md) for computers without internet.

- **Updates**: when a new version is out, Settings tells you; click Update now. Programs already open use the new version after they are reopened.
- **Another computer or a reinstall**: Export… on the Dictionary page of Settings, then Import… on the new computer.
- **Uninstalling**: Windows Settings > Apps > Installed apps. You can keep your personal data (`%USERPROFILE%\zhiyi\`);
  see [installation](docs/installation.md#卸载) (in Chinese).

## User group

There is a QQ group (in Chinese), number **477643111**: scan the code or search for the number in QQ.

<img src="docs/media/qq-group.png" alt="QR code of the Zhiyi QQ group, number 477643111" width="240">

## Models

The model for word choice, sentences and next words, the word n-grams and the offline translation model are trained by Zhiyi. Their
structure, training and results are on the model cards on [Hugging Face](https://huggingface.co/zhiyi-ime).

- **In the installer**: [zhen-feather-1225](https://huggingface.co/zhiyi-ime/zhiyi-zhen-feather-E25M) (word choice, sentences, next words) and a word n-gram each for Simplified Chinese, Traditional Chinese and Cantonese.
- **Downloaded in Settings**: translation model V5 (about 360 MB, Learning page); the voice models SenseVoice-Small (about 240 MB) and
  Qwen3-ASR-0.6B (about 680 MB, Voice input page), which are not Zhiyi's; the advanced model, 0.5B (about 710 MB)
  or 1.7B (about 1.5 GB, for a discrete graphics card; Playground page), which Zhiyi fine-tuned from Qwen2.5-0.5B and Qwen3-1.7B-Base.

## Credits

Zhiyi IME is a modified version of [CxxIME](https://github.com/deanxyuan/cxx-ime). Thanks to:

- [CxxIME](https://github.com/deanxyuan/cxx-ime): the input method framework, pinyin engine,
  candidate window and settings app (Apache License 2.0)
- [rime-ice](https://github.com/iDvel/rime-ice): the Chinese pinyin dictionary and English word list (GPL-3.0)
- [Laya](https://huggingface.co/convaiinnovations/laya): the recommendation model's architecture and the teacher it was distilled from (Apache-2.0)
- [mmBERT](https://huggingface.co/jhu-clsp/mmBERT-small): the recommendation model's encoder, mmBERT-small (MIT)
- [LMT-60](https://huggingface.co/NiuTrans/LMT-60-0.6B) (NiuTrans): the base of the offline translation model (Apache-2.0)
- [Hy-MT2](https://huggingface.co/tencent/Hy-MT2-7B) (Tencent Hunyuan): the first offline translation model (1.8B) and the teachers it was distilled from (7B, and [30B-A3B](https://huggingface.co/tencent/Hy-MT2-30B-A3B) from v4) (Apache-2.0)
- [Qwen3.5-9B](https://huggingface.co/Qwen/Qwen3.5-9B) (Qwen): the teacher the word choice of every model since 1.4V2-Long-L18, and the composition of some of them, was distilled from, fine-tuned with LoRA (Apache-2.0)
- [Qwen3-1.7B-Base](https://huggingface.co/Qwen/Qwen3-1.7B-Base) and [Qwen3-4B-Base](https://huggingface.co/Qwen/Qwen3-4B-Base) (Qwen): the teachers the next words were distilled from (Apache-2.0)
- [Youmo IME](https://github.com/Sraw/youmo-ime): the base of the word n-gram (its pinyin language model) and the tool that mixed it (LGPL-2.1-or-later); that base comes from [libime](https://github.com/fcitx/libime) (LGPL-2.1-or-later) and pages of [FineWeb-2](https://huggingface.co/datasets/HuggingFaceFW/fineweb-2) (ODC-By) and [Common Crawl](https://commoncrawl.org)
- [CSL](https://github.com/ydli-ai/CSL) (Chinese Scientific Literature, Apache-2.0): the science text mixed into the word n-gram, and part of the training text of the zhen-feather models
- [rime-stroke](https://github.com/rime/rime-stroke) (LGPL-3.0), the [Chinese character splits](https://github.com/kfcd/chaizi) of kaifangcidian.com (CC BY 3.0) and [pinyin-data](https://github.com/mozillazg/pinyin-data) (MIT): the strokes, splits and readings of U mode
- [llama.cpp](https://github.com/ggml-org/llama.cpp): the runtime of the offline translation model and the advanced model (MIT, downloaded with the models)
- [Qwen2.5-0.5B](https://huggingface.co/Qwen/Qwen2.5-0.5B) and [Qwen3-1.7B-Base](https://huggingface.co/Qwen/Qwen3-1.7B-Base): the bases of the advanced model, 0.5B and 1.7B (Apache-2.0)
- [LCCC](https://github.com/thu-coai/CDial-GPT) (MIT) and the Chinese part of [C4](https://huggingface.co/datasets/allenai/c4) (ODC-BY): part of the distillation text
- [Tatoeba](https://tatoeba.org) (CC BY 2.0 FR) and the English, Japanese, Korean, French, German, Spanish, Russian and Vietnamese parts of [C4](https://huggingface.co/datasets/allenai/c4) (ODC-BY): the foreign-language source texts of offline translation model v3
- [SkyPile-150B](https://huggingface.co/datasets/Skywork/SkyPile-150B) (Skywork, Skywork Community License): part of the training text for long-pinyin composition, the Chinese sentences of offline translation model v3, and part of 1.4V2-Long-L18's and Long-L12's word-choice data and of Long-L12's composition data
- [SODA](https://huggingface.co/datasets/allenai/soda) (CC BY 4.0), Tatoeba and the English part of C4: the text of 1.4V2-Long-L18's and Long-L12's English word-choice data
- [FineWeb](https://huggingface.co/datasets/HuggingFaceFW/fineweb) and [FineWeb-2](https://huggingface.co/datasets/HuggingFaceFW/fineweb-2) (ODC-By 1.0): web pages in the word-choice data since 1.4V2-Long-L12, ML-pumpkin-1026's Traditional Chinese, Cantonese, Japanese, Korean and Vietnamese text, training text of the zhen-feather models, and the text of the Cantonese word n-gram
- [Cantonese Wikipedia](https://zh-yue.wikipedia.org) (CC BY-SA 4.0): part of the text of ML-pumpkin-1026's Jyutping composition
- [rime-wubi86-jidian](https://github.com/KyleBing/rime-wubi86-jidian) (Apache-2.0): the Wubi 86 table
- [OpenCC](https://github.com/BYVoid/OpenCC) (Apache-2.0), [rime-luna-pinyin](https://github.com/rime/rime-luna-pinyin) (LGPL-3.0) and [libchewing-data](https://github.com/chewing/libchewing-data) (LGPL-2.1-or-later): the conversion tables, readings, Taiwan words and Zhuyin of Traditional Chinese
- [rime-cantonese](https://github.com/rime/rime-cantonese) (CC BY 4.0, modified) and [words.hk](https://words.hk) (public domain): Jyutping readings and words, Hong Kong word frequencies, and the Cantonese words that split mixed typing
- [jieba](https://github.com/fxsjy/jieba) and [jieba-tw](https://github.com/APCLab/jieba-tw) ([MIT](data/licenses/jieba-MIT.txt)): the Simplified and Traditional word lists that split mixed typing into words
- [rime-cangjie](https://github.com/rime/rime-cangjie) (GPL), [ibus-table-chinese](https://github.com/mike-fabian/ibus-table-chinese) (freely redistributable) and [rime-array](https://github.com/rime/rime-array) (GPL-3.0; the Array input method also has its own [public license](data/licenses/Array-Input-Method-Public-License.txt)): the tables of Cangjie 5, of Cangjie 3 and Quick, and of Array 30
- [wordfreq](https://github.com/rspeer/wordfreq): English word frequencies (CC BY-SA 4.0)
- [Wanxiang Pinyin](https://github.com/amzxyz/rime-wanxiang), Shuishan and Qingjian input methods: reference for the rules of shuangpin aux codes and the gather key (none of their code is used)
- [ONNX Runtime](https://github.com/microsoft/onnxruntime): model inference (MIT)
- [SenseVoice](https://github.com/FunAudioLLM/SenseVoice) (FunASR model license), [Qwen3-ASR](https://huggingface.co/Qwen/Qwen3-ASR-0.6B) (Apache-2.0), [Silero VAD](https://github.com/snakers4/silero-vad) (MIT) and [Nemotron 3 Diarization](https://huggingface.co/nvidia/Nemotron-3-Diarization) (OpenMDW-1.1): the voice input models
- [DirectML](https://github.com/microsoft/DirectML): voice recognition on graphics cards (Microsoft DirectML
  license, redistributable)

The learning-mode language packs were generated offline by large language models (GLM, Gemma), then checked automatically and
corrected by hand; the word lists are open under GPL-3.0 at [zhiyi-glossary](https://github.com/dd1000001000/zhiyi-glossary),
and corrections are welcome.

## License

Zhiyi IME is licensed under [GPL-3.0-only](LICENSE). The other parts:

- The weights of the models Zhiyi trained (every recommendation model; offline translation models v2, v3, v4 and V5): [Apache-2.0](data/licenses/Apache-2.0.txt) (GPL-3.0-only until 2026-10-20).
- The word n-grams: Simplified under [LGPL-2.1-or-later](data/licenses/LGPL-2.1.txt), like its base; Traditional under Apache-2.0; Cantonese under [CC BY 4.0](data/licenses/CC-BY-4.0.txt).
- The voice models and the llama.cpp runtime are not Zhiyi's and keep their own licenses, which come with the download.

Full notices are in [NOTICE](NOTICE) and [THIRD_PARTY_NOTICES.txt](THIRD_PARTY_NOTICES.txt).

## Development

The installer is built by GitHub Actions. To build the program, see the [development notes](docs/development.md) (in Chinese); to
build or check the installer yourself, see [building the installer](docs/build-installer.en.md).

## Star History

[![Star History Chart](https://api.star-history.com/svg?repos=dd1000001000/zhiyi_ime&type=Date)](https://star-history.com/#dd1000001000/zhiyi_ime&Date)
