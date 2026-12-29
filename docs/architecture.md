# 知意输入法架构总览

给维护者和贡献者看：程序由哪些部分组成、一次按键怎样走完、数据从哪里来。每个专题只写一两句，细节在链接的文档里。

知意输入法由 [CxxIME](https://github.com/deanxyuan/cxx-ime) 修改而来，内部命名空间和 CMake 目标沿用 `cxxime`。

## 1. 总体结构

Windows 10/11 x64 上的 TSF 输入法，C++17。输入法模块运行在每个程序里，只负责按键和上屏；词典、模型和候选框都在一个后台进程里。

```text
各个程序（64 位 / 32 位）                         zhiyi-server.exe（每个用户一个）
┌─────────────────────────┐   按键、会话          ┌───────────────────────────────┐
│ zhiyi_tsf_x64/x86.dll   │ ◄──────────────────► │ SessionManager                │
│   按键、输入文字、上屏     │                      │   └ 每个会话一个 Engine          │
│   任务栏“中/英”          │   界面快照、界面命令    │ SharedResources（词典、模型…）   │
│                         │ ◄──────────────────► │ 候选框、语音条                   │
└─────────────────────────┘                      │ 语音、离线翻译、插件、备份         │
┌─────────────────────────┐   设置、词库、备份     │                               │
│ zhiyi-settings.exe      │ ◄──────────────────► │ ConfigWriteCoordinator        │
│ zhiyi-mcp.exe           │                      │ McpService                    │
└─────────────────────────┘                      └───────────────────────────────┘
```

三条线是三个命名管道，见 [IPC 架构](ipc-architecture.md)。

**一次按键：**

1. 程序把按键交给 TSF 模块，模块经输入管道发给服务端。
2. `SessionManager` 找到这个会话的 `Engine`。引擎处理按键，查词、组句、排序，返回要上屏的文字、输入中的文字和这一页候选。
3. TSF 模块在编辑会话里改写程序中的文字，量好光标位置，再把界面快照发给服务端。
4. 服务端画出候选框。点候选、翻页等操作作为界面命令发回 TSF 模块。
5. 较慢的计算（长句、联想、翻译）在后台线程做，算好后服务端通知 TSF 模块刷新这一页，按键不等它。

**设计原则：**

- TSF 模块装在别人的进程里，所以保持小：不加载词典和模型。
- 词典、配置和模型在服务端只加载一份，所有会话共用。
- 引擎不依赖界面。
- 运行时没有数据库。SQLite 只在构建词典时使用。

## 2. 输入方式

| 语言 | 输入方式 | 说明 |
|---|---|---|
| 简体中文 | 全拼、双拼、五笔 86，以及导入的码表 | 双拼有微软、小鹤、自然码、搜狗、智能ABC、首道六种方案，也可以自己做 |
| 英文 | 打单词、只打字母 | 打单词时有补全和纠错 |
| 繁体中文 | 拼音、双拼、注音、粤拼、五笔 86（繁體）、倉頡五代、倉頡三代、速成、行列 30，以及导入的码表 | 有自己的词库和 n-gram |

每种输入方式打开或关闭哪些功能（英文单词、日期、U/V 模式、模型怎样读按键等）集中在 `engine/src/method_traits.cc`。
专题文档：[方案](schemes.md)、[注音](zhuyin.md)、[粤拼](jyutping.md)、[码表](shape-tables.md)、[辅助码](aux-code.md)、[U / V 模式](uv-mode.md)。

## 3. 模块

### 3.1 引擎（`engine/`）

| 部分 | 主要类或文件 | 作用 |
|---|---|---|
| 按键处理 | `PinyinProcessor`、`WubiProcessor`、`ZhuyinProcessor`、`SymbolProcessor`、`UvModeProcessor` | 把按键变成编码，处理选词、翻页、删除 |
| 音节切分 | `Syllabifier`、`SpellingsIndex`、`PinyinSegmentor` | 简拼、模糊音、双拼的各种读法 |
| 查词 | `PinyinTranslator`、`WubiTranslator`、`Dict`、`ShortCodeCache` | 查主词典和短码索引，见[词典系统设计](dictionary.md) |
| 组句 | `PinyinComposer`、`engine/src/laya/decoder_composer.*` | 词频组句和模型组句 |
| 用户词 | `UserLexicon` | 用户词、学习记录、手动顺序，见[用户词库与候选偏好](user-dictionary.md) |
| 模型 | `LayaRerank`、`engine/src/laya/` | 按上文选词、组长句、联想，见[开发说明](development.md#推荐模型laya) |
| 英文 | `EnglishLexicon` | 单词补全、拼写纠错 |
| 码表 | `engine/src/table_*` | 导入和编译形码码表 |
| 简繁 | `script_convert.h`、`hant_forms` | 简繁转换和台湾、香港字形 |
| 翻译 | `glossary`、`machine_translation` | 语言包查词和离线翻译的提示词，见[学习模式](learning-mode.md) |
| 语音识别 | `voice_recognizer`、`qwen_asr` | 语音模型的推理，见[语音输入](voice-input.md) |
| 状态与输出 | `AsciiComposer`、`OutputComposer` | 中英文切换、全半角、大小写 |
| 配置 | `Config` | 读取、检查、合并 JSON 配置 |
| 记录 | `ExperienceLog`、`ProfileStats` | 用户体验改进计划（默认关闭）和个人主页统计，见[隐私说明](privacy.md) |

候选怎样排序见 [候选排序](candidate-ordering.md)。

### 3.2 服务端（`server/`）

| 部分 | 作用 |
|---|---|
| `SharedResources` | 词典、拼写表、标点、模型等共享资源的快照，换配置时整体替换，见 [共享资源预加载](shared-resources.md) |
| `SessionManager` | 会话和全局状态（中英文、全半角、标点、输入方式） |
| `ConfigStore`、`ConfigWriteCoordinator` | 读取配置；所有写入排队后由它一处完成，再发布给各方 |
| `UiPresentationRouter`、`UiPresentationController` | 收各程序的界面快照，决定显示谁的候选框 |
| `ContinuationWorker`、`NextWordsWorker` | 后台算长句和联想 |
| `VoiceService` | 录音、识别、语音条 |
| `MachineTranslator` | 启动和调用离线翻译模型 |
| `plugin::Host` | 模型插件，见 [模型插件](model-plugins.md) |
| `McpService` | 让 AI 软件查看和修改设置，见 [让 AI 调设置](settings-mcp.md) |
| `PhraseService`、`WordListService`、`AuxCodeService`、`UserBackupService` | 快捷短语、自定义词表、辅助码、备份 |
| `SkinLoader` | 读取皮肤，见 [皮肤](skins.md) |
| `DictionaryMonitor` | 词典清单变化时重新加载词典 |
| `DiagnosticLogMaintenanceWorker` | 清理旧日志，见 [日志与追踪](observability.md) |

### 3.3 输入法模块（`tsf/`、`legacy_ime/`）

`zhiyi_tsf_x64.dll` 和 `zhiyi_tsf_x86.dll` 是同一份源码的两种位数，用 `regsvr32` 注册。主类是 `TextService`，
按职责分在 `tsf/src/text_service_*.cpp` 里：

- 接收按键和焦点变化，改写程序里的输入文字。
- 读取光标前的文字作为模型的上文；密码框和标为私密的输入框不读（`text_before_caret.cpp`）。
- 量光标位置，见 [候选框](candidate-window.md#打字时候选框的位置)。
- 显示任务栏“中/英”和它的右键菜单。图标跟着任务栏的深浅色变。
- 处理个别宿主的特殊情况（`host_compatibility/`）。

`legacy_ime/` 生成 `zhiyi_ime_<x64|x86>.ime`，给只支持 IMM 的老程序用。

### 3.4 候选框（`ui/`）

默认用 Direct2D 和 DirectWrite 画，可以改成 GDI（`style.render_backend`）。支持竖排（默认）、横排和横排展开。
`cxxime-ui` 是候选框本身；`cxxime-ui-skin`（`ui/skin/`）画皮肤的图片，只链接进需要它的程序，不进 TSF 模块。
见 [候选框](candidate-window.md) 和 [皮肤](skins.md)。

### 3.5 设置程序（`settings/`）

`zhiyi-settings.exe` 是一个 WebView2 窗口，页面在 `settings/web/`。页面经 `web_bridge.cc` 和 `web_api*.cc` 调用本机代码，
配置和用户数据的修改经控制管道交给服务端写入。界面文字在 `data/ui.<语言>.json`。各页面见 [设置指南](settings-guide.md)。

### 3.6 其他程序和目录

| 目录 | 内容 |
|---|---|
| `shared/` | 各模块共用的类型、管道协议、路径函数、日志、皮肤包格式 |
| `ipc/` | 三个命名管道的客户端和服务端 |
| `update/` | 检查更新、下载、验证签名 |
| `installer/` | 安装辅助程序：版本目录、占用检查、写入安装时的选择 |
| `resource/` | 图标和资源 DLL |
| `tools/zhiyi_skin`、`tools/zhiyi_scheme` | 命令行工具：新建、检查和安装皮肤；检查和编译双拼方案 |
| `tools/zhiyi_mcp` | AI 软件启动的 MCP 服务程序 |
| `tools/topn_index` | 生成拼音短码索引 |
| `diagnostics/` | 排查宿主程序问题的诊断模块，默认不编译 |
| `data/` | 词典源数据、默认配置、界面文字、词典工具，见 [data/README.md](../data/README.md) |
| `scripts/` | 下载依赖、准备词典、打包、发版，见 [scripts/README.md](../scripts/README.md) |
| `third_party/` | 第三方源码；ONNX Runtime 和 WebView2 SDK 下载到这里 |

## 4. 数据

- **程序数据**随安装包放在版本目录的 `data\`，只读。
- **用户数据**默认在 `%USERPROFILE%\zhiyi\`，**本机缓存和下载的模型**默认在 `%LOCALAPPDATA%\zhiyi\`。两处都可以在设置里换位置。

完整的文件列表见 [路径解析](path-resolution.md)。

中文词典在构建时由 SQLite 源数据编成二进制文件，运行时只读映射，不占服务端的私有内存。简体拼音词库来自雾凇拼音（rime-ice），
五笔来自极点五笔 86；繁体拼音、粤拼、注音声调和内置码表的来源见 [data/README.md](../data/README.md)。文件格式见 [词典系统设计](dictionary.md)。

配置是两层 JSON：安装目录的 `default.json` 给出默认值，用户目录的 `default.json` 覆盖它。服务端写入后立即生效，不用重启；写入前先读一遍文件，手改的内容会保留并一起生效。

## 5. 主要依赖

| 依赖 | 用途 |
|---|---|
| ONNX Runtime 1.24.4（DirectML 版） | 推荐模型默认使用 CPU，语音模型也可以用显卡 |
| OpenVINO 2026.4.1（可选） | 在 [Intel NPU](intel-npu.md) 上运行 Feather 编码器，普通安装包不含此依赖 |
| WebView2 | 设置窗口；用系统里的 WebView2 运行时 |
| nlohmann/json | 配置和各种 JSON |
| darts-clone | 短码索引查找 |
| miniz | 备份和皮肤等压缩包 |
| Silero VAD | 语音断句 |
| SQLite | 只在构建词典时使用 |
| NSIS | 生成安装包 |

离线翻译另用 llama.cpp，由用户在设置里下载，不在安装包中。版本、下载地址和 SHA-256 固定在 `scripts/deps.lock.json`，
许可见 [THIRD_PARTY_NOTICES.txt](../THIRD_PARTY_NOTICES.txt)。

我们自己的程序静态链接 C 运行库。ONNX Runtime 需要动态运行库，所以安装包把 VC++ 运行库放在程序目录里，用户不用另装。

更新从 GitHub Releases 和国内镜像下载；`latest.json` 的签名和安装包的 SHA-256 都对得上才安装。

## 6. 相关文档

全部文档的索引在 [开发说明](development.md#文档索引)。
