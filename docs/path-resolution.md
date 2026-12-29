# 路径解析

知意输入法的文件分在三处：

| 位置 | 默认 | 内容 |
|---|---|---|
| 程序目录 | `%ProgramFiles%\ZhiyiIME\` | 程序和出厂数据，只读 |
| 用户数据 | `%USERPROFILE%\zhiyi\` | 设置、词库、学习记录、皮肤等，更新和重装都保留 |
| 本机数据 | `%LOCALAPPDATA%\zhiyi\` | 可以重建的缓存、下载的模型和声音样本；只有声音样本进备份 |

后两处可以换位置，见 [数据位置](#数据位置设置--词库)。

## 目录布局

### 程序目录

每个版本装在自己的子目录里，更新不覆盖旧文件：

```text
%ProgramFiles%\ZhiyiIME\                  安装基目录，首次安装时可以改
├── <版本号>.<8 位十六进制>\                当前版本，见下
├── zhiyi-mcp.exe                         当前版本的副本，路径不变，给 AI 软件填
└── maintenance\
    └── install-state.json                哪个版本在用，哪些旧版本等着删除
```

安装过程中还会有暂存目录 `update\` 和一些 `.zhiyi-*` 标记文件，装完就没有了。更新和清理旧版本的做法见
[安装、更新与卸载](installation.md#安装程序的内部流程)。

版本目录：

```text
├── zhiyi_tsf_x64.dll、zhiyi_tsf_x86.dll        TSF 模块
├── zhiyi_ime_x64.ime、zhiyi_ime_x86.ime        IMM 兼容模块
├── zhiyi-server.exe                           后台服务
├── zhiyi-settings.exe、settings-web\           设置程序和它的页面
├── zhiyi-skin.exe、zhiyi-scheme.exe            皮肤和双拼方案的命令行工具
├── zhiyi-mcp.exe                              AI 软件用的 MCP 服务
├── zhiyi-resources.dll                        图标
├── onnxruntime*.dll、DirectML.dll             模型推理
├── msvcp140*.dll、vcruntime140*.dll           ONNX Runtime 要用的 VC++ 运行库
├── silero_vad.onnx                            语音断句
├── laya\                                      推荐模型
├── ngram\                                     zh.ngram（简体）、zh-Hant.ngram（繁体）、zh-yue.ngram（粤拼）
├── data\                                      出厂数据，见下
├── licenses\、license.txt、THIRD_PARTY_NOTICES.txt
├── collect_diagnostics.ps1                    收集诊断信息
└── uninstall.exe
```

出厂数据 `data\`：

| 文件 | 内容 |
|---|---|
| `default.json` | 默认配置 |
| `themes.json` | 内置的知意浅色、知意深色 |
| `settings_presets.json`、`settings_catalog.json` | 设置里的预设；AI 软件能改的设置名单 |
| `ui.zh-CN.json`、`ui.zh-TW.json`、`ui.en-US.json` | 界面文字 |
| `punctuation.json`、`symbols.json`、`uv_chars.tsv` | 标点、符号、U 模式的字 |
| `dictionary_manifest.json` | 词典清单：每个词典文件的角色、大小、SHA-256 |
| `pinyin.*` | 简体拼音词典、索引和七份拼写表 |
| `pinyin-hant.*` | 繁体拼音词典、索引和地区用词 |
| `zhuyin-tones.bin`、`zhuyin_layouts.json` | 注音的声调和键盘布局 |
| `jyutping.*`、`yue_colloquial.txt` | 粤拼词典和口语词 |
| `wubi86.*`、`wubi86-hant.*` | 五笔 86 和它的繁体版 |
| `tables\` | 内置码表：倉頡五代、倉頡三代、速成、行列 30 |
| `english.words.tsv` | 英文词表 |
| `mixed_english.tsv` | 混输的英文词频：中文里夹的英文词各出现多少次 |
| `words.zh-Hans.tsv`、`words.zh-Hant.tsv` | 混输分词用的词和次数，简体、繁体各一份 |
| `opencc\` | 简繁转换和台湾、香港字形 |
| `schemes\shuangpin\`、`auxcode\` | 双拼方案、辅助码 |
| `skins\` | 皮肤格式说明和模板 |
| `glossary\` | 中英、英中语言包 |

### 用户数据

文件和文件夹都在用到时才创建。

| 文件或文件夹 | 内容 |
|---|---|
| `default.json` | 改过的设置 |
| `input_state.json` | 上次用的语言和输入状态 |
| `user_<类>.tsv` | 用户词 |
| `learning_<类>.tsv` | 选词的学习记录 |
| `candidate_order_<类>.tsv` | 手动固定的候选顺序 |
| `disabled_<类>.tsv` | 隐藏的系统词 |
| `words_wubi.tsv`、`words_wubi_hant.tsv` | 五笔造的词 |
| `learning_english.json` | 英文的学习记录 |
| `learning_fuzzy.txt`、`learning_typo.txt` | 模糊音和纠错的学习记录，简繁共用 |
| `auxcode\aux_user*.tsv` | 自己改的辅助码 |
| `tables\` | 导入的码表原文件，以及除五笔外每张码表的用户词和学习记录 |
| `phrases\`、`wordlists\` | 快捷短语、自定义词表 |
| `schemes\`、`skins\`、`glossary\`、`plugins\` | 自己加的方案、皮肤、语言包、模型插件 |
| `profile_stats.json` | 个人主页的统计 |
| `notes.json` | 高级模型的记忆；读不出来的旧文件留作 `notes.broken.json`、`notes.broken.2.json` |
| `ai_changes.json` | AI 软件改过的设置，用来撤销 |
| `backup-state.json`、`update-state.json` | 备份和更新的状态 |
| `updates\` | 下载的安装包 |
| `logs\` | 日志，见 [日志与追踪](observability.md) |

`<类>` 是 `pinyin`、`wubi`、`pinyin_hant`、`wubi_hant`、`jyutping`。双拼和全拼共用 `pinyin`，注音和繁体拼音共用 `pinyin_hant`。
各文件的格式见 [用户词库与候选偏好](user-dictionary.md)。

### 本机数据

| 文件或文件夹 | 内容 |
|---|---|
| `laya-cache\` | 推荐模型的缓存，见下 |
| `tables\` | 导入的码表编译后的文件 |
| `voice\`、`voice-qwen3-asr\`、`voice-own\` | 下载的语音模型、说话人模型 |
| `own-voice-sample.wav` | 你的声音样本，见 [只输入我的声音](voice-input.md#只输入我的声音)。导出的备份里有 |
| `translator\` | 下载的离线翻译模型和 llama.cpp |
| `uni\`、`uni-1.7b\` | 下载的高级模型 0.5B、1.7B 和各自的 llama.cpp |
| `voice-gpu.json`、`translator-gpu.json` | 显卡的测试结果 |
| `plugin-data\`、`plugin_consent.json`、`plugin_status.json` | 插件自己的数据、同意运行的记录、运行状态 |
| `webview2\`、`settings-window.json` | 设置窗口的浏览器数据、位置和大小 |

除了下载的模型、声音样本和 `plugin-data\`、`plugin_consent.json`，删掉都会自动重建。先退出输入法服务再删。

#### 模型缓存

`laya-cache\<键>\` 里是推荐模型优化后的图、按本机 CPU 排好的权重，以及分词器的紧凑版本。
有了它，服务端启动时直接映射文件，加载更快，也少占内存。

键由模型和分词器的文件信息、ONNX Runtime 版本、CPU 型号和指令集算出。换了模型或 CPU 就重建，并删掉旧的。
缓存写不进去或损坏时，改为在内存里处理。`laya.cache` 设为 `false` 可以关掉它。

#### 编译后的码表

导入的码表第一次使用时编译。编译器版本、简码选项或原文件变了，会自动重新编译（`cxxime/table_files.h`）。

## 数据位置（设置 › 词库）

“词库”页可以把用户数据和本机数据一起移到别的文件夹：

| | 默认 | 选了文件夹后 |
|---|---|---|
| 用户数据 | `%USERPROFILE%\zhiyi\` | `<所选文件夹>\zhiyi\` |
| 本机数据 | `%LOCALAPPDATA%\zhiyi\` | `<所选文件夹>\zhiyi\local\` |

- 选择记在注册表 `HKCU\Software\ZhiyiIME` 的 `DataDirectory`。它不能放在数据文件夹里，否则启动时找不到。
- `<所选文件夹>\zhiyi\` 里可以有别的文件：卸载和更换位置只删除、搬走知意自己的文件，清单在 `shared/include/cxxime/data_files.h`。
- 所选文件夹不在（例如移动硬盘没接上）时，两处都用默认位置，设置里会提示。
- 移动数据时设置程序持有互斥量 `Local\ZhiyiIME.DataMove`，服务端启动时等它释放再读数据。

## 路径函数

声明在 `shared/include/cxxime/data_path.h`。所有代码都经它们取路径，不要自己拼。

| 函数 | 返回 |
|---|---|
| `data_dir()`、`data_path(名字)` | 出厂数据 |
| `user_data_dir()`、`user_data_path(名字)` | 用户数据；文件夹不存在时创建 |
| `local_data_dir()`、`local_data_path(名字)` | 本机数据 |

`data_dir()` 按顺序取第一个有的：

1. `set_data_dir()` 设的路径，即 `zhiyi-server.exe` 的 `--data` 参数。
2. 编译时的 `CXXIME_DATA_DIR`。只有 `CXXIME_PRODUCTION_BUILD=OFF` 的开发构建有，指向源码的 `data\`。
3. 程序旁边的 `data\`。TSF 模块装在别的程序里，所以用模块自己的位置，不用宿主程序的位置。

## 配置的加载顺序

1. 出厂的 `default.json`。
2. 用户的 `default.json`，覆盖同名的项。
3. 出厂的 `themes.json`，提供内置外观的颜色。

标点、符号等出厂文件不能用用户目录里的同名文件覆盖，自定义写在配置里，见 [标点](punctuation.md)。

## 拼写表

简体和繁体拼音各有一个主词典，全拼和各种双拼共用，只是拼写表不同。服务端按词典清单里的角色找拼写表：

| 方案 | 角色 | 文件 |
|---|---|---|
| 全拼 | `pinyin_spellings` | `pinyin.spellings.bin` |
| 内置双拼 | `pinyin_spellings_<方案>`，如 `pinyin_spellings_xiaohe_shuangpin` | `pinyin.<名字>-shuangpin.spellings.bin` |

所以换双拼方案只重新读一份拼写表。双拼表缺失时按全拼处理。自定义双拼方案见 [方案](schemes.md)。
