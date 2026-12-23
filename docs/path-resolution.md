# 路径解析

知意输入法的数据文件分布在两个位置：安装目录（只读共享数据）和用户目录（可写用户数据）。

## 目录布局

### 安装基目录 `%ProgramFiles%\ZhiyiIME\`

当前分支采用**多版本安装**布局：安装基目录下每个版本独占一个子目录，升级/降级不再覆盖旧版本目录，而是安装到新版本目录并把新版本注册为活动版本；旧版本保留到系统重启清理。

```
C:\Program Files\ZhiyiIME\             安装基目录（首次安装时选择，默认 Program Files）
├── <版本号>.<8位十六进制>\         活动版本目录（如 0.7.6.77048fc8\），每个版本自包含完整程序与 data\
│   ├── zhiyi_tsf_x64.dll / zhiyi_tsf_x86.dll
│   ├── zhiyi_ime_x64.ime / zhiyi_ime_x86.ime
│   ├── zhiyi-server.exe / zhiyi-settings.exe
│   ├── zhiyi-resources.dll
│   ├── onnxruntime.dll / onnxruntime_providers_shared.dll   Laya 推理
│   ├── DirectML.dll                                         显卡推理（只在设置里选了显卡时加载）
│   ├── vcruntime140*.dll / msvcp140*.dll                    VC++ 运行时（随程序放置）
│   ├── collect_diagnostics.ps1
│   ├── uninstall.exe
│   ├── laya\                       Laya 模型（laya.int8g.onnx、tokenizer、配置、unified_vocab.json）
│   └── data\
│       ├── default.json            默认配置
│       ├── themes.json             颜色主题（12 套）
│       ├── settings_presets.json / punctuation.json / symbols.json
│       ├── dictionary_manifest.json 词典清单
│       ├── pinyin.dict.bin / pinyin.dict.idx / pinyin.spellings.bin
│       ├── english.words.tsv       英文词表
│       ├── opencc\                 OpenCC 简繁转换表和台灣 / 香港字形表
│       ├── ui.zh-CN.json / ui.en-US.json  设置程序的界面文字
│       ├── pinyin.topn.bin         拼音 Top-N 短码索引（CXTOPN v4）
│       ├── wubi86.dict.bin / wubi86.dict.idx
│       └── pinyin.reverse.idx / wubi86.reverse.idx
├── maintenance\install-state.json  生命周期状态（活动 / 待清理版本）
├── maintenance\zhiyi-mcp-*.old    升级或卸载时正在运行的旧 zhiyi-mcp.exe，下次重启时删除
├── zhiyi-mcp.exe                  活动版本的 zhiyi-mcp.exe 的副本，AI 软件填这个路径（docs/settings-mcp.md）
├── update\                         安装暂存目录（stage）
├── .zhiyi-backup\                 安装备份/回滚目录
└── .zhiyi-install-* / .zhiyi-runtime / .zhiyi-ime-*.pending  安装事务与系统 IME 更新标记
```

同一个版本升级时使用 `<version>.next` 临时目录完成替换，避免与已注册的活动版本目录冲突。安装状态通过注册表记录：

| 注册表值（`HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\ZhiyiIME`） | 含义 |
|------|------|
| `InstallLocation` | 活动版本目录（当前生效的程序 + data） |
| `InstallBaseLocation` | 安装基目录 |
| `PreviousInstallLocation` | 待清理的上一版本目录（存在时阻塞新的安装） |

`data_dir()` 与活动版本无关——每个版本目录内的 exe 都按自身目录解析 `data\`，登录自启动的 `ZhiyiIMEServer` 指向当前活动版本的 `zhiyi-server.exe`。

### 用户目录 `%USERPROFILE%\zhiyi\`

```
C:\Users\<username>\zhiyi\
├── default.json              用户配置覆盖（可选）
├── themes.json               用户主题覆盖（可选）
├── punctuation.json          标点映射覆盖（可选）
├── user_pinyin.tsv           用户词库（拼音）
├── user_wubi.tsv             用户词库（五笔）
├── learning_pinyin.tsv       选词偏好（拼音，含学过的整句）
├── learning_wubi.tsv         选词偏好（五笔）
├── candidate_order_pinyin.tsv 手动候选顺序（拼音）
├── candidate_order_wubi.tsv   手动候选顺序（五笔）
├── disabled_pinyin.tsv       系统词隐藏列表（拼音）
├── disabled_wubi.tsv         系统词隐藏列表（五笔）
├── learning_english.json     英文学习（选过的纠正、常打的新词）
├── user_pinyin_hant.tsv 等   繁體拼音的四份用户文件（同上四种，名字带 _pinyin_hant）；模糊音和纠错的学习
│                             （learning_fuzzy.txt、learning_typo.txt）简繁共用一份
├── user_wubi_hant.tsv 等     繁體五笔 86 的四份用户文件（同上四种，名字带 _wubi_hant）
├── user_jyutping.tsv 等      粵拼的四份用户文件（同上四种，名字带 _jyutping）；注音用繁體拼音那四份
├── tables\                   导入的码表原文件 <id>\source\（shape_tables 的 file / schema），每张码表（五笔 86 以外）
│                             的四份用户文件 <id>.user.tsv / .learning.tsv / .order.tsv / .disabled.tsv，
│                             和造的词 <id>.words.tsv（设置程序里手动加的、打字时自动造的）；整个随备份导出，
│                             内置繁體码表（cangjie5 等）只有用户文件，也导出
├── words_wubi.tsv 等         五笔 86 造的词（同上两种；繁體是 words_wubi_hant.tsv）
├── logs\                     诊断日志与用户体验改进计划记录（见 docs/privacy.md）
├── updates\                  下载的更新安装包
└── update-state.json         跳过的版本与正在安装的版本
```

以上文件都在用到时才创建。

导入的码表编好的缓存在本机数据文件夹（`local_data_dir()`，默认 `%LOCALAPPDATA%\zhiyi\`）的 `tables\<id>.dict.bin / .dict.idx / .json`，
不进备份：缺了、或 `.json` 里的编译器版本、`short_code_first`、来源文件的 SHA-256 和现在的对不上时，服务端第一次用到这张表时重编
（`cxxime/table_files.h`）。正在用的旧缓存文件被映射着，重编时先改名挪开（和词典重载一样），旧副本下次重编时删掉。

用户目录跨版本共享，由 `user_data_dir()` 首次调用时自动创建；多版本并存时用户数据不随版本切换而改变。

## 路径解析函数

声明在 `shared/include/cxxime/data_path.h`，实现在 `shared/src/data_path.cc`。

### data_dir()

共享数据目录，只读。回退链：

1. **运行时覆盖** — `set_data_dir()` 设置的路径（server 的 `--data` 参数）
2. **编译时常量** — `CXXIME_DATA_DIR` 宏（开发构建由 CMake 定义）
3. **生产默认** — `<exe_dir>\data\`（GetModuleFileNameW 推导）

```
server --data "D:\custom\data"  →  优先级 1
cmake -DCXXIME_PRODUCTION_BUILD=OFF  →  优先级 2
NSIS 安装到 Program Files  →  优先级 3
```

### 数据位置（设置 > 词库）

用户可以在“词库”页把所有数据放到别的文件夹（如 D 盘）。所选文件夹记在注册表
`HKCU\Software\ZhiyiIME` 的 `DataDirectory`（UTF-16 路径，不在数据文件夹里，否则启动时找不到）：

| | 默认 | 选了文件夹后 |
|---|---|---|
| `user_data_dir()` 用户数据 | `%USERPROFILE%\zhiyi\` | `<所选文件夹>\zhiyi\` |
| `local_data_dir()` 本机缓存与下载的模型 | `%LOCALAPPDATA%\zhiyi\` | `<所选文件夹>\zhiyi\local\` |

所选文件夹不存在（移动硬盘未连接）时两者都回到默认位置，设置里会提示。开发诊断日志（未打包时）跟随
`user_data_dir()`。设置程序移动数据时持有互斥量 `Local\ZhiyiIME.DataMove`，`zhiyi-server` 启动时等它释放再加载。

### 本机缓存 `local_data_dir()\laya-cache\`

```
C:\Users\<username>\AppData\Local\zhiyi\laya-cache\
└── <key>\                    key = 模型文件 + tokenizer.json + ONNX Runtime 版本 + CPU 型号的哈希
    ├── laya.onnx             优化后的图（权重引用 laya.data）
    ├── laya.data             权重，按本机 CPU 预打包（约 125 MB）
    └── tokenizer.bin         分词器的紧凑镜像（排好序的词表与 merges，约 13 MB）
C:\Users\<username>\AppData\Local\zhiyi\laya-gpu.json   显卡测速结果（按显卡、驱动版本和模型），设置程序写入
C:\Users\<username>\AppData\Local\zhiyi\voice-gpu.json、translator-gpu.json   语音识别和离线翻译试过的显卡，设置程序和 zhiyi-server 写入
C:\Users\<username>\AppData\Local\zhiyi\translator\    离线翻译模型与运行库（学习模式，设置程序下载）
```

Laya 模型的本机缓存（`laya.cache`，见 [设置指南](settings-guide.md)），两部分：

- **预打包权重。** ONNX Runtime 建会话时把每个 int8 矩阵的权重重排成内核要的布局并放在堆上，约 200 MB
  私有内存；服务端首次启动时让它把这份结果写进 `laya.data`，以后启动直接只读映射该文件，权重成为可丢弃的
  共享页。布局随 CPU 和 ORT 版本变化，所以放在本机目录（不随漫游配置，也不在用户数据目录里）。
- **分词器镜像。** 解析 33 MB 的 `tokenizer.json` 要 0.8 s，哈希表约 70 MB；首次启动把词表和 merges 排好序
  写成 `tokenizer.bin`（`engine/src/laya/tokenizer.h` 描述格式，二分查找），以后直接映射。

key 不匹配的旧缓存会在下次启动时删除；缓存写不进去或损坏时退回到内存打包 / 解析 JSON。卸载时删除整个目录。

### user_data_dir()

用户可写目录。默认 `%USERPROFILE%\zhiyi\`（CSIDL_PROFILE + `\zhiyi\`），选了数据位置时为 `<所选文件夹>\zhiyi\`（见上）。

首次调用时通过 `CreateDirectoryW` 自动创建。

### data_path() / user_data_path()

便捷拼接：

```cpp
cxxime::data_path("pinyin.dict.bin")       // → data_dir() + "pinyin.dict.bin"
cxxime::user_data_path("user_pinyin.tsv")  // → user_data_dir() + "user_pinyin.tsv"
```

### set_data_dir()

运行时覆盖 `data_dir()` 的返回值。自动补尾 `\`。

```cpp
cxxime::set_data_dir("D:\\mydata");   // data_dir() → "D:\\mydata\\"
cxxime::set_data_dir("");             // 清除覆盖，恢复默认回退链
```

### 拼音方案的拼写表路径

服务端从词典清单（`dictionary_manifest.json`）取拼写表：全拼用角色 `pinyin_spellings`（`pinyin.spellings.bin`），
设置中所选的双拼方案（`engine.shuangpin_scheme`：`microsoft_shuangpin`、`xiaohe_shuangpin`、`ziranma_shuangpin`、
`sogou_shuangpin`、`abc_shuangpin`、`shoudao_shuangpin`）用角色 `pinyin_spellings_<方案名>_shuangpin`（`pinyin.<方案名>-shuangpin.spellings.bin`，即
`PinyinSchemeDescriptor.spelling_filename`），两份同时载入，按拼音方式选用；双拼表缺失时双拼按全拼处理。自带资源的
`Engine::initialize(dict_path)`（测试与工具）按主词典路径推导：同目录下的 `pinyin.spellings.bin`，以及存在时的所选双拼表。
全拼一份、内置双拼六份，共七份拼写表，共用同一个 `pinyin.dict.bin`，换双拼方案只重新载入那份拼写表，不重新加载主词典。

## 配置加载顺序

server 和 settings 按以下顺序加载配置，后者覆盖前者：

```cpp
config.load(data_path("default.json"));         // 安装目录默认配置
config.load(user_data_path("default.json"));    // 用户目录覆盖
config.load_themes(data_path("themes.json"));   // 主题（仅从安装目录）
```

## CMake 宏

| 宏 | 定义位置 | 用途 |
|----|----------|------|
| `CXXIME_DATA_DIR` | 顶层 CMakeLists.txt（非 production）<br>test/CMakeLists.txt（测试） | `data_dir()` 编译时回退值 |
| `CXXIME_PROJECT_DIR` | test/CMakeLists.txt | 测试中拼接项目根路径 |

### 生产构建

```cmd
cmake -DCXXIME_PRODUCTION_BUILD=ON ...
```

不定义 `CXXIME_DATA_DIR`。`data_dir()` 走 `<exe_dir>\data\`。

### 开发构建

```cmd
cmake -DCXXIME_PRODUCTION_BUILD=OFF ...
```

定义 `CXXIME_DATA_DIR="${CMAKE_SOURCE_DIR}/data/"`。`data_dir()` 直接返回源码 data/ 目录。

### 测试

test/CMakeLists.txt 为每个测试目标定义：

```cmake
target_compile_definitions(${name} PRIVATE
    CXXIME_PROJECT_DIR="${CMAKE_SOURCE_DIR}/"
    CXXIME_DATA_DIR="${CMAKE_SOURCE_DIR}/data/"
)
```

测试代码用 `project_path()` 拼接项目根路径：

```cpp
static std::string project_path(const char* rel) {
    return std::string(CXXIME_PROJECT_DIR) + rel;
}
// project_path("data/pinyin.dict.bin")  → D:/gitee/cxx-ime/data/pinyin.dict.bin
// project_path("data/default.json")     → D:/gitee/cxx-ime/data/default.json
```

## Python 脚本路径

Python 脚本分布在两个目录，职责不同：

| 目录 | 定位 | 脚本 |
|------|------|------|
| `scripts/` | **主入口脚本**：依赖下载、词典准备与校验、打包发版、诊断（基准脚本不公开） | `fetch_deps.py`、`package.py`、`fetch_onnxruntime.py`、`fetch_model.py`、`dictionary_bundle_layout.py`、`prepare_dictionary_bundle.py`、`build_pinyin_topn.py`、`verify_dictionary_bundle.py`、`collect_diagnostics.ps1` |
| `data/tools/` | **词典数据处理工具**：由 `scripts/` 入口调用，也可独立运行 | `fetch_pinyin_dictionary.py`、`fetch_wubi_dictionary.py`、`convert_rime_dictionary.py`、`build_runtime_dictionary.py`、`generate_pinyin_spellings.py`、`generate_pinyin_syllable_ids.py`、`filter_dictionary_symbols.py`、`generate_symbols.py`、`generate_symbol_ranges.py`、`generate_emoji_classification.py`，以及 `dict_builder/` 实现包 |

脚本通过 `--input`/`--output` 参数接收路径，不依赖环境变量。打包时经 `scripts/prepare_dictionary_bundle.py` 调用 `data/tools/` 下的词典工具时传入绝对路径：

```python
# prepare_dictionary_bundle.py 内部
cmd = [sys.executable, os.path.join(DATA_TOOLS, "build_runtime_dictionary.py"),
       "--input", db_path, "--output", output_prefix]
```
