# 词典数据与构建工具

`data/` 保存知意输入法的词典源数据、默认配置和词典构建工具。运行时二进制词典由这里的源数据生成，
不应手工修改。

## 数据分类

| 类型 | 文件 | 是否提交 | 说明 |
|------|------|---------|------|
| 词典源数据 | `pinyin.dict.db.zip` | 是 | 拼音 SQLite 词典的压缩分发副本 |
| 词典源数据 | `pinyin_additions.tsv` | 是 | 手工补进拼音词典的词（rime-ice 没有的，如 #59 的 对勾），每行“词、音节、权重”，打包时加进临时库 |
| 词典源数据 | `pinyin_letter_words.tsv` | 是 | 字母词（U盘、B站、卡拉OK），同上格式；来自 rime-ice `others/cn_en.txt`（GPL-3.0-only，文件头记着 commit 和 SHA-256），由 `tools/build_letter_words.py` 生成：只留汉字加 ASCII 字母、每段字母是一个字母或全大写的词，字母的音节是它自己的小写，汉字按拼音词典注音，权重按语料次数换算（最低 100）。不要手改 |
| 词典源数据 | `wubi86.dict.db.zip` | 是 | 未修改的五笔 86 词典源数据 |
| 词典源数据 | `pinyin-hant.dict.db.zip` | 是 | 繁體拼音 SQLite 词典（#62），由 `tools/build_hant_pinyin_dictionary.py` 生成，不要手改；打包时生成运行时文件 `pinyin-hant.*`，随安装包分发 |
| 词典源数据 | `pinyin-hant.regions.tsv` | 是 | 繁體词库的台灣 / 香港用词权重（#62），与上面同一次生成，不要手改；随安装包分发 |
| 简繁转换表 | `opencc/*.txt` | 是 | OpenCC ver.1.4.2 的 `STPhrases`、`STCharacters`、`TSPhrases`、`TSCharacters`、`TWVariants`、`HKVariants`（Apache-2.0），原样不改（SHA-256 与 `tools/dict_builder/opencc_tables.py` 固定的一致）；引擎的 `script_convert.h` 读它按词简繁转换、换台灣 / 香港字形，随安装包分发 |
| 英文词表 | `english.words.tsv`、`english/` | 是 | 英文单词与词频（`tools/build_english_dictionary.py` 由 `english/` 下的 rime-ice 词表和 wordfreq 生成） |
| 混输英文词频 | `mixed_english.tsv` | 是 | 英文词在中文句子里出现的次数，混输用它判断一段字母是英文还是拼音；每行“词、制表符、次数”，小写，次数多的在前。从 FineWeb-2（cmn_Hani）、CSL、LCCC、WildChat-1M 数出来的（见 `THIRD_PARTY_NOTICES.txt`），不要手改；随安装包分发 |
| 混输分词词表 | `words.zh-Hans.tsv`、`words.zh-Hant.tsv` | 是 | 混输把转换出来的句子分成词用的词和次数，简体、繁體各一份，按 UTF-8 字节排序；由 `tools/build_word_lists.py` 从 jieba、jieba-tw（MIT）、rime-cantonese（CC BY 4.0）和自己的拼音词库生成，不要手改，要补的词和阈值都在脚本里；拼音词库改了以后重新生成；随安装包分发 |
| 界面文字 | `ui.zh-CN.json`、`ui.zh-TW.json`、`ui.en-US.json` | 是 | 设置程序的简体、繁體、英文界面文字，三份的键必须一致 |
| 授权材料 | `licenses/rime-ice-GPL-3.0.txt` | 是 | 雾凇拼音 GPL-3.0-only 完整许可证 |
| 可审查派生数据 | `symbols.json` | 是 | 由 `symbol_catalog.json` 生成的符号分类，见“独立符号清单维护” |
| 默认配置 | `default.json`、`themes.json` 等 | 是 | 安装包使用的出厂配置 |
| AI 可改设置的名单 | `settings_catalog.json` | 是 | AI 软件经 `zhiyi-mcp.exe` 能查看和修改的设置：页面、文字键、可选的值、归哪个方法（`settings/settings_catalog.h` 读它，见 [让 AI 调设置](../docs/settings-mcp.md)）；随安装包分发 |
| 注音字调表 | `zhuyin-tones.bin` | 是 | 每个字在每个读音上的声调（#62 Z2），由 `tools/build_zhuyin_tones.py` 从 libchewing-data `tsi.csv`（LGPL-2.1+）生成，不要手改；随安装包分发 |
| 词典源数据 | `jyutping.dict.db.zip` | 是 | 粵拼 SQLite 词典（#62 J1），由 `tools/build_jyutping_dictionary.py` 生成，不要手改；随安装包分发 |
| 粤语口语表 | `yue_colloquial.txt` | 是 | 粤语口语字词（“粤语口语优先”用），与上面同一次生成，不要手改 |
| 粵拼拼写规则 | `jyutping.schema.json` | 是 | 粵拼的简拼（n、ng、gw、kw）和七对懒音（模糊位 1～64，顺序同设置的 `lazy_pairs`），打包时生成 `jyutping.spellings.bin`；可手改，改后跑 `jyutping_dictionary_test` |
| 注音键盘布局 | `zhuyin_layouts.json` | 是 | 注音六种键盘布局（大千、倚天、IBM、许氏、倚天 26、汉语拼音）的“键 → 符号”、声调键和 26 键改写规则（#62，`engine/src/zhuyin_layout.h` 读它）；键位按 libchewing v0.11.0 核对，可手改，改后跑 `zhuyin_layout_test` |
| 临时源数据 | `*.dict.db` | 否 | 从压缩源解包或下载得到的 SQLite 文件 |
| 运行时数据 | `*.dict.bin`、`*.dict.idx`、`*.spellings.bin`、`*.topn.bin`、`*.reverse.idx` | 否 | 打包阶段生成的二进制文件 |

拼音运行时词典由 `scripts/prepare_dictionary_bundle.py` 生成：先加入 `pinyin_additions.tsv` 里手工补的词和 `pinyin_letter_words.tsv` 的字母词
（已有同音节的词只在权重更高时提权），再用 `tools/repair_pinyin_dictionary.py` 修正
音节（源数据去空格后被最长匹配切错的约 3.4 万个词；tencent 词表没有注音的词按 Rime 的造词规则注音，只保留 3～4 字），
再保留全部单字和权重不低于 rime-ice 默认值 100 的词（约 146 万条，源数据约 190 万条）。

`engine/src/common_characters.inc` 是《通用规范汉字表》（2013）一级字 3500 个（候选分档里不算生僻字的常用字，
`engine/src/candidate_tiers.h`），由 `tools/generate_common_characters.py` 从 Unicode 17.0 的 Unihan 字段
kTGH（序号 1～3500 是一级字）生成；Unihan.zip 不入库，需要时另行下载（脚本里固定了地址和 SHA-256），
Unicode License v3，见 `THIRD_PARTY_NOTICES.txt`。

`dictionary_manifest.json` 由打包流水线在所有运行时数据生成完毕后写入，记录文件角色、大小和
SHA-256；它同样不作为源文件维护。

`pinyin-hant.dict.db.zip` 是繁體拼音词库（#62），由 `tools/build_hant_pinyin_dictionary.py` 生成：主干是上面
补词、修音、裁剪之后的简体词库，按词用 OpenCC 转成繁體（OpenCC 标准字形，如 裏、麪；台灣 / 香港字形在显示时
按 OpenCC 的 TWVariants / HKVariants 逐字换）；一字多繁时只留在原生繁體来源（知意 zh-Hant n-gram、
rime-luna-pinyin、libchewing 的 tsi.csv）里出现过的写法，并补进这些来源里转换得不到的词（軟體、捷運）；
单字权重按 n-gram 字频拆给各个繁体写法，有 n-gram 概率的词按分位数对齐换算到 rime-ice 的权重量纲，
权重正好 100 又没有原生来源的简体长尾词不收（约 50 万条）。来源和 OpenCC 表只在生成时下载
（脚本里固定了 commit 和 SHA-256，默认放在不入库的 `tools-cache/hant-sources/`），n-gram 由
`python scripts/fetch_deps.py` 取（`hant` 组，安装包构建默认就取）。`tools/check_hant_dictionary.py` 检查回归词
（頭髮、以後、乾淨、麵條……）、没有简体专用字、注音转拼音和音节表（与简体相同，拼写表和双拼表共用）。
运行时文件 `pinyin-hant.*` 由 `scripts/prepare_dictionary_bundle.py` 的 `prepare_hant_pinyin_dictionary` 生成。

繁體数据全部进安装包（#62 P19，owner 2026-12-17 方案 A，不做任何下载）：`scripts/package.py` 在准备词库时一起调用
`prepare_hant_data`（繁體拼音词库 + `pinyin-hant.regions.tsv`、五笔 86（繁體）、四张内置码表），把 zh-Hant n-gram
`models/ngram/zh-Hant-free.ngram`（只认 `scripts/deps.lock.json` 固定的 SHA-256）装成程序目录的 `ngram\zh-Hant.ngram`，
粤拼的 `models/ngram/zh-yue.ngram` 同样固定，原名装进 `ngram\`；
简繁转换表 `opencc/` 本来就在安装包里。词库清单里它们仍是可选角色（运行时有文件才开放繁體），正式打包时由
`verify_dictionary_bundle.py --require-hant` 和 `verify_package.py`（`package_checks/preflight.py` 的
`check_traditional_data`）要求全部都在；`--allow-missing` 的开发包缺来源时只警告、不带繁體数据。

同一次生成还写出 `pinyin-hant.regions.tsv`：台灣、香港字形下用的地区用词权重，每行“字形（`tw` / `hk`）、词
（标准字形）、音节、权重”，表示在这种字形下这个词条改用这个权重（只会更高）；通用字形不用它。台灣按 libchewing
tsi.csv 的词频，只给词库里没有权重的词（不高于 100、n-gram 没有概率：台北、史瓦辛格、東勢區）——n-gram 本来就偏台湾，
有权重的词不再动；香港按 [words.hk](https://words.hk/faiman/analysis/) 语料的词频（公有领域，
`existingwordcount.csv`，2026-11-29 版，SHA-256 固定在脚本里），只给 words.hk 用得比权重所示多 16 倍以上的词
（的士、返工、鎖匙、靚女），单字不动。两边都按分位数把词频对齐到权重量纲，取它和原权重的几何平均（香港最多
8 倍），并且不超过该地区词频不低于它的同音词。`tools/check_hant_dictionary.py` 检查 15 个回归词在三种字形下名次
不变，以及 台灣 zixun→資訊、wanglu→網路、ruanti→軟體、yingpian→影片，香港 ruanjian→軟件、dishi→的士 排第一。

繁體五笔码表“五笔 86（繁體）”（#62）没有开放许可的原生繁体五笔码表可用，由 `tools/build_hant_wubi.py` 推导，
不冒充王码官方繁体版：字码用极点五笔 86（`wubi86.dict.db.zip`）本来就给繁体字编的码（頭 gkum、髮 dedc），
去掉简体专用字（简体拼音词库有、繁體拼音词库没有的字）；词取繁體拼音词库里权重大于 100 的多字词，极点有同形词的
用极点的码，其余按 86 取码规则从每个字最长的码推出（二字各取前两码，三字 1+1+2，四字及以上取前三字和末字首码；
在极点自己的词上 99.97% 一致），某个字没有码的词不收。词的权重是 log2(拼音权重 / 100)（与极点的 10 同一量纲），
繁體拼音词库里权重低于 100 的生僻字权重记 0，候选顺序再按 `wubi_ranking.py` 以繁體拼音词库为语料排。码表只存标准字形，
不过字形表（五笔按字形取码，裏 / 裡 各有各的码）。码表不入库：打包时由 `prepare_dictionary_bundle.py` 的
`prepare_hant_wubi_dictionary` 现推，生成 `wubi86-hant.dict.bin / .dict.idx`（约 13 MB + 9 MB）；
`tools/check_hant_dictionary.py --wubi wubi86.dict.db.zip` 检查回归词的码和排名（頭髮 gkde、以後 nytx、麪條 swwh……
排第一或第二）、取码规则的一致率、繁体字的覆盖率和简体专用字。

内置繁體码表（#76）倉頡五代 `table:cangjie5`、倉頡三代 `table:cangjie3`、速成（三代速成）`table:quick3`、
行列 30 `table:array30` 由 `tools/build_builtin_tables.py` 从上游原文件编成 `tables/<id>.dict.bin / .dict.idx / .json`
（码表索引 v2：码元表 + 最长 6 码，`tools/dict_builder/table_index.py`；`.json` 记码元、键名（倉頡 日月金……、
行列 1↑ 1‐ 1↓……）、文件里的选项和 Rime 造词规则）。来源固定 commit 和 SHA-256 写在 `scripts/deps.lock.json`
（`python scripts/fetch_deps.py`，`hant` 组，放在不入库的 `tools-cache/tables/`）：rime-cangjie 的
`cangjie5.base / .stem / .extended`，ibus-table-chinese 的 `cangjie3.txt`、`quick3.txt`，rime-array 的
`array30_main`、`array30_phrases`。只收码元内的编码（ibus 表里 `"` → “ 这类标点行不收）和不含私用区字的条目；
行列的简码 / 特别码标记 `!`、`@` 按它的 schema 去掉，词组码末尾的 `'` 是码元。候选顺序：码短的在前，倉頡 / 速成
同码长按繁體拼音词库的字频，行列保持文件顺序（rime 的 `sort: original`，简码位置固定）。打包时由
`scripts/prepare_dictionary_bundle.py` 的 `prepare_table_dictionary` 生成，装在程序的 `data\tables\`，清单里是可选角色
`table_<id>_dict / _index / _meta`。

注音字调表 `zhuyin-tones.bin`（#62 Z2）由 `tools/build_zhuyin_tones.py` 从 libchewing-data 的 `tsi.csv`
生成（同 `build_hant_pinyin_dictionary.py` 固定的提交和下载目录）：单字和词里每个字的读音都算，注音换成不带调的拼音
音节 + 声调；字按 tsi.csv 的台灣字形和繁體词库的标准字形各记一份。格式（小端）：头 `"ZYTONES\0"`、版本 1、音节数、
音节字节数、条目数；音节表（不带调的拼音，NUL 结尾，排好序，位置就是 id）；条目 `{u32 码位, u16 音节 id, u8 声调位, u8 0}`
按（码位, 音节 id）排序，声调位 bit t-1 = 第 t 声（5 = 轻声）。表里没有的（字, 音节）引擎不按声调过滤。
`tools/check_hant_dictionary.py` 检查它按权重覆盖繁體词库单字的 99% 以上（luna 补的生僻读音没有调）。

粵拼词库（#62 J1）由 `tools/build_jyutping_dictionary.py` 生成 `jyutping.dict.db.zip` 和 `yue_colloquial.txt`，来源都在脚本里
固定提交号 / SHA-256（下载到不入库的 `tools-cache/jyutping-sources/`）：rime-cantonese（CC BY 4.0）的
`jyut6ping3.chars / .words / .phrase` 和 `essay-cantonese.txt`，**不用**它 ODbL 的 maps 文件（脚本拒绝任何名字带 maps 的
来源，打包检查 `scripts/package_checks/no_maps.py` 保证安装包里没有）；words.hk 公有领域的 `charlist / wordslist /
charcount / existingwordcount.csv`（网址不带版本，SHA-256 变了就报错，要更新固定值）。音节是不带调的粵拼（约 700 个，
唔 m、五 ng 也是音节）；字形按 OpenCC 换成标准字形，去掉简体专用字。权重：words.hk 语料次数为主，次数缺的词用
essay-cantonese 的词频按两者都有的词的中位比例换算；`100 + 10 × 次数`，按读音份额拆；没有次数的单字低于 100（生僻），
词为 100（不进 Top-N）。phrase 表没有注音，按已知的词和字的主要读音注一个。口语表：rime-cantonese 的字和词，
words.hk 至少出现 3 次，繁體普通话词库里没有或权重低于 30000、且低于粤语权重的一半（同时看台灣 / 香港字形和简转繁后的写法）。
`tools/check_jyutping_dictionary.py` 检查回归读音（nei → 你、keoidei → 佢哋、m → 唔……）、口语表（佢 哋 嘢 喺 咗 嘅 冇 啲 嚟
都在）、七对懒音各一例、音节数和条目数上限。打包时 `scripts/prepare_dictionary_bundle.py` 的 `prepare_jyutping_dictionary`
按 `jyutping.schema.json` 写拼写表，生成 `jyutping.dict.bin / .dict.idx / .spellings.bin / .topn.bin`（Top-N 用
`build_pinyin_topn.py --scheme jyutping`：ng / gw / kw 声母、没有字母单元），清单里是可选角色 `jyutping_dict`、
`jyutping_idx`、`jyutping_topn`、`jyutping_spellings`、`yue_colloquial`，注音字调表是 `zhuyin_tones`；都随繁體数据进安装包。

粤拼候选搜索用的粤语词语 n-gram `zh-yue.ngram`（`laya.ngram_yue`，21 MB）不在仓库里：词只有粵拼词库的词，概率由 FineWeb-2 的
粤语网页（yue_Hani，ODC-By 1.0）的计数、词库的权重和 zh-Hant n-gram 合成，不含原文。由训练目录的 `bench/yue_ngram.py` 生成，
同样的来源得到同样的文件；评测用的句子不参加统计。

`engine/src/common_characters_hant.inc` 是繁體的常用字表：Big5 一级常用字 5401 个（Unihan kBigFive A440～C67E），
加上它们按 OpenCC TWVariants / HKVariants 对应的标准字形（爲、裏），共 5427 字；
`python data\tools\generate_common_characters.py --unihan Unihan.zip --traditional --opencc <OpenCC 表所在目录>`。

## 数据授权

- 拼音词典派生自 [rime-ice](https://github.com/iDvel/rime-ice)，按 GPL-3.0-only
  发布。完整许可证保存在 `licenses/rime-ice-GPL-3.0.txt`，并随安装包分发。
- 五笔词典和 `symbols.json` 派生自
  [rime-wubi86-jidian](https://github.com/KyleBing/rime-wubi86-jidian)，按
  Apache-2.0 发布。繁體五笔码表的字码同样来自它，词表来自繁體拼音词库（GPL-3.0-only），整个码表按 GPL-3.0-only 发布。
- 注音字调表派生自 libchewing-data 的 `tsi.csv`，按 LGPL-2.1-or-later 作为独立数据文件发布（`licenses/LGPL-2.1.txt`）。
- 粵拼词库和粤语口语表派生自 [rime-cantonese](https://github.com/rime/rime-cantonese)（CC BY 4.0，已修改，
  `licenses/CC-BY-4.0.txt`）和 [words.hk](https://words.hk/faiman/analysis/) 的公有领域数据，署名见 `THIRD_PARTY_NOTICES.txt`。
  粤语词语 n-gram 按 CC BY 4.0 发布，统计用的网页来自 FineWeb-2（ODC-By 1.0）。
- 混输分词词表来自 [jieba](https://github.com/fxsjy/jieba)、[jieba-tw](https://github.com/APCLab/jieba-tw)（MIT，`licenses/jieba-MIT.txt`）
  和 rime-cantonese（CC BY 4.0，已修改），补了自己拼音词库里的词，整份按 GPL-3.0-only 发布。
- 英文词表来自 rime-ice（GPL-3.0-only），词频来自 [wordfreq](https://github.com/rspeer/wordfreq)
  （数据 CC BY-SA 4.0，只在生成时使用）。
- 繁體拼音词库派生自上面的 rime-ice 词库（整体仍按 GPL-3.0-only），生成时用到
  [OpenCC](https://github.com/BYVoid/OpenCC) ver.1.4.2（Apache-2.0）、
  [rime-luna-pinyin](https://github.com/rime/rime-luna-pinyin)（LGPL-3.0）、
  [libchewing-data](https://github.com/chewing/libchewing-data) v2026.3.22 的 `tsi.csv`（LGPL-2.1-or-later）
  和知意 zh-Hant n-gram（ngram-ml-1024，Apache-2.0）；`pinyin-hant.regions.tsv` 另用到
  [words.hk 粵典](https://words.hk/) 的语料词频（公有领域，感谢 words.hk）；版本和 SHA-256 见 `THIRD_PARTY_NOTICES.txt`。
- 内置繁體码表：倉頡五代来自 [rime-cangjie](https://github.com/rime/rime-cangjie)（码表头写“License: GPL”未写版本，
  按 GPL-3.0 随本体分发；《五倉世紀》出自 www.chinesecj.com，方法为朱邦復的公有领域工作）；倉頡三代、三代速成来自
  [ibus-table-chinese](https://github.com/mike-fabian/ibus-table-chinese)（文件头“Freely redistributable without
  restriction”，出自 chinesecj.com）；行列 30 来自 [rime-array](https://github.com/rime/rime-array)（GPL-3.0）及发明人
  廖明德的 Array Input Method Public License（全文 `licenses/Array-Input-Method-Public-License.txt`）。
- `opencc/` 是 [OpenCC](https://github.com/BYVoid/OpenCC) ver.1.4.2 的词典表原文件（Apache-2.0），
  出处见 `THIRD_PARTY_NOTICES.txt`。
- `zhuyin_layouts.json` 只记键位（事实数据，没有许可问题）；规则照 [libchewing](https://github.com/chewing/libchewing)
  v0.11.0 的布局代码写成数据，没有复制它的代码，libchewing 只在生成私有测试样例时用到。
- 知意输入法整体按 GPL-3.0-only 发布，不替代上述第三方词典数据各自的许可证；
  Apache-2.0 全文见 `licenses/Apache-2.0.txt`。

## 本地工具入口

需要单独调试 SQLite 到运行时格式的转换时，可使用：

```bat
python data\tools\build_runtime_dictionary.py ^
    --input data\pinyin.dict.db --output data\pinyin
```

五笔完整前缀索引必须显式指定，且输入必须是已经由 `filter_dictionary_symbols.py` 过滤符号扩展项的
临时 SQLite 词典：

```bat
python data\tools\build_runtime_dictionary.py ^
    --input <filtered-wubi-db> --output data\wubi86 ^
    --dict-only --wubi-prefix-index ^
    --wubi-ranking-source data\pinyin.dict.db.zip ^
    --wubi-ranking-baseline data\tools\dict_builder\wubi_ranking_baseline.json
```

## 工具职责

`data/tools/` 中的文件名使用“词典领域 + 动作或产物”命名，避免无法判断用途的通用名称。

| 工具 | 职责 |
|------|------|
| `build_runtime_dictionary.py` | 将 SQLite 源词典转换为运行时词典和对应索引 |
| `fetch_pinyin_dictionary.py` | 下载并生成拼音 SQLite 源词典 |
| `fetch_wubi_dictionary.py` | 下载并生成五笔 SQLite 源词典 |
| `convert_rime_dictionary.py` | 将其他 RIME YAML 词典转换为 SQLite 格式 |
| `generate_pinyin_spellings.py` | 根据拼音 schema 生成 spellings 表（字母词的字母不进拼写代数，各是一条缩写拼写） |
| `build_letter_words.py` | 从 rime-ice `others/cn_en.txt`、拼音词典和语料生成 `pinyin_letter_words.tsv`（只在更新词表时运行） |
| `letter_units.py` | 字母单位的规则（和 `engine/include/cxxime/letter_units.h` 一致） |
| `generate_pinyin_syllable_ids.py` | 为拼音 SQLite 词典生成音节 ID 分段字段（最长匹配，会切错 `xi'an` 这类词；打包时由下一项修正） |
| `repair_pinyin_dictionary.py` | 按每个字的读音修正拼音词的音节，为 tencent 无注音词注音（打包时在临时库上运行） |
| `filter_dictionary_symbols.py` | 从五笔和拼音源词典的临时副本里去掉纯符号、emoji 和五笔的符号扩展码 |
| `build_hant_pinyin_dictionary.py` | 生成繁體拼音源词库 `pinyin-hant.dict.db.zip`（只在更新来源时运行） |
| `check_hant_dictionary.py` | 检查繁體拼音词库（回归词、简体专用字、读音、音节表、大小），`--samples` 打印常见输入的候选，`--wubi` 再查繁體五笔码表 |
| `build_hant_wubi.py` | 推导繁體五笔 86 码表（`.dict.db`，打包时现推，不入库） |
| `build_builtin_tables.py` | 编内置繁體码表 倉頡五代 / 倉頡三代 / 速成 / 行列 30（`tables/<id>.*`，打包时现编，不入库） |
| `generate_common_characters.py` | 生成候选分档的常用字表（`--traditional`：繁體） |

`data/tools/dict_builder/` 是构建实现包，不是面向用户的命令集合：

| 模块 | 生成内容 |
|------|---------|
| `runtime_dictionary.py` | 通用 `.dict.bin` |
| `table_index.py` | 码表的 `.dict.bin`、前缀索引 v2 `.dict.idx` 和 `.json`（#76） |
| `pinyin_spellings.py` | 拼音 `.spellings.bin` |
| `pinyin_syllable_index.py` | 拼音 `.dict.idx` |
| `wubi_prefix_index.py` | 五笔完整前缀候选 `.dict.idx` |
| `wubi_ranking.py` | 五笔可见候选的离线语料排序与全量验收 |
| `reverse_index.py` | Settings 词语反查使用的 `.reverse.idx` |
| `source_archive.py` | 安全解析 `.dict.db` 与 `.dict.db.zip` 输入 |
| `opencc_tables.py` | 读 OpenCC 文本表（固定版本）、按词简转繁、台灣字形归一 |
| `zhuyin_pinyin.py` | 注音 → 不带声调的拼音（ü 写 v） |

## 数据流水线

拼音：

```text
pinyin.dict.db.zip
  -> 临时 SQLite
  -> 加入 pinyin_additions.tsv 的手工补词、pinyin_letter_words.tsv 的字母词
  -> repair_pinyin_dictionary.py 修正音节、为 tencent 词注音，裁剪到权重 ≥100
  -> 按拼音 schema 生成全拼拼写表，再由 zhiyi-scheme.exe 从 schemes/shuangpin/ 的六个方案编译双拼拼写表
  -> 共享 dict.bin + 七份 spellings.bin（全拼一份、双拼六份） + syllable idx + reverse idx
```

五笔：

```text
wubi86.dict.db.zip
  -> 临时 SQLite
  -> 过滤后的临时 SQLite
  -> 读取 pinyin.dict.db.zip 的通用词频
  -> dict.bin + 完整前缀候选 idx + reverse idx
```

符号：
```text
symbol_catalog.json(独立收录清单)
  -> generate_symbols.py
  -> symbols.json(引擎使用)
```

二进制文件必须从源数据重建，不应手工编辑或提交。
`symbols.json` 作为可审查派生数据提交，
构建时重新生成并比对；修改清单后必须重新生成，不可只改输出文件。

五笔离线排序在各输入前缀的既有前 10 个候选内，对同一完整编码、同源词频的相邻纯符号与中文词进行稳定调整：
有正通用语料词频、且词频不低于符号的中文词可以越过符号，但不越过其他普通词。
一至三码保留原语料排序后的首选及精确短码候选顺序，仅调整补全项；四码可调整首选。
系统纯符号在排序前过滤，保留既有排序算法和版本；混合文本（如 `U盘`、`SD卡`）不按纯符号处理。
排序使用冻结的符号范围，避免 Python 的 Unicode 版本影响产物；全库变化由
`wubi_ranking_baseline.json` 的规则版本、排序指纹和独立符号调整计数验收。

## 系统词典过滤规则

- 普通系统词候选保留文字和混合文本；完整 emoji、全部由 Unicode 标点或符号
  （P/S 类）组成的文本统一过滤，不设置"常用符号保留普通编码"白名单。
  单独的数字、字母以及含标点的人名不属于纯符号；旧 co* 扩展项按明确编码过滤，
  保留同前缀普通词保护及新增扩展码审查。
- 分类依据固定 Unicode 17.0 数据，不依赖构建机 Python 的 Unicode 版本或字体。
- 完整序列覆盖肤色、ZWJ 和限定/未限定形式；仅兼容默认 emoji 单字符加 FE0F
  这一已审计别名。未知图形组合或畸形序列使构建失败，须先审核；孤立 P/S 组件按
  纯符号过滤。标准 Objects、Flags 等序列不要求已被符号清单收录，过滤不会自动扩库。
  未知纯图形串附带标点、单位、变体选择符、ZWJ 或 tag 仍需审核，不能因此视为混合文字。
  数字仅在组成 keycap 时按图形处理；含普通数字或文字的混合内容继续保留。
- 过滤在主词典、前缀/音节索引、Top-N 和反查索引生成前完成，不能只跳过一种索引。
  离线过滤只处理系统源的临时副本，不改源 ZIP。个人词、历史偏好、手动排序及组句学习
  在加载、导入时过滤纯符号；手工新增或修改个人词、排序项时也执行检查。
  正常文字、混合文本和只由 emoji 组成的文本（默认按 emoji 显示，或带 FE0F、keycap）
  保留，用户可以自己收 emoji 词；内部候选提交学习沿用已有来源与结构检查，不重复字符分类。
  不改 IPC 或文件格式，不在查询候选时扫描分类。符号模式提交不写入普通候选偏好。

### 分类数据的来源与再生成

三份 Unicode 17.0 官方原始输入随仓库保存在 `data/unicode/17.0/`，不依赖外部工作区。
来源、下载链接、体量及更新步骤见 [`unicode/README.md`](unicode/README.md)。
从项目根目录执行以下命令即可完全离线重生成分类表：

```bat
python data/tools/generate_emoji_classification.py
```

默认生成 `data/tools/dict_builder/emoji_classification.json`。输入、输出默认路径均以
脚本位置为基准，不依赖终端工作目录；`--source-dir` 可指定另一组待审核的原始输入，
`--output` 可指定临时产物。所有输入在生成前必须通过固定 SHA-256 校验，
缺少文件或内容不符会报错，且不会覆盖已有分类表；不自动下载、不猜测版本。
普通构建使用冻结 JSON；再生成直接使用仓库内的三份 TXT，均无需联网。

`emoji_classification.json` 是识别数据，不是供用户选择的 emoji 库（那是符号清单的 `/bq`
分类）。构建仍需识别完整序列，并让未知或畸形组合进入人工审核，而不是猜测删留。
它保留来源、版本、哈希和生成后的序列，维护动作是更新上游输入并重新生成，不能手改
其中某条数据。输入运行时不加载这份完整表，只使用生成的紧凑属性范围。

## 独立符号清单维护

`symbol_catalog.json` 是收录与导航的唯一来源。人工只维护分类和有中文用途说明的分组，
不再逐项保存 Unicode 英文名称。每组只允许三种形式之一：

```json
{"name":"带圈数字1-20", "range":["2460", "2473"]}
```

```json
{"name":"温度与角度", "codepoints":["2103", "2109", "00B0"]}
```

```json
{"name":"笑脸与情感", "emoji_group":"Smileys & Emotion"}
```

`range` 是升序闭区间，只用于已审核的连续系列；中间有空洞就拆成多组，不自动补齐
整个 Unicode 区块。`codepoints` 按显式顺序展开，每项也可用空格分隔完整序列的码点。
`emoji_group` 按 `unicode/17.0/emoji-test.txt` 的分组和顺序展开完全限定的 emoji：
不收肤色变体（保留基本形）和 Emoji 15.0 以后的新 emoji（Windows 11 的 emoji 字体画得出的范围），
旗帜分组不收（Windows 把它画成两个字母）。
分类、组和组内列表顺序即最终候选顺序，分组名称只帮助维护，不改变运行时导航。
生成器拒绝同时指定两种规则、未知规则字段、非法范围、代理码点及展开后的类内重复。
不依赖字体识别字符，也不引入区块自动收录、继承或通用表达式。

默认 11 类：10 类、304 个符号，围绕中文写作、办公、技术表达和汉语教学收录；
另有 `/bq` 表情符号 1601 个。不提供日文假名、西里尔字母、注音分类，不全量导入 Unicode 区块。
电脑符号不再独立分类，三个标准键盘符号并入"常用符号"：移除 F8FF、E76C 私用项。
"补充标点"避开已有中文标点按键映射；序号按系列连续排列；单位保留温度、角度、面积
和体积；货币优先标准形式，保留全角人民币在末尾。带调拼音去掉普通拉丁字母。
类内重复报错，跨类重复须有明确用途（当前仅数学与希腊字母中的 π）。
分类按常用程度排列：表情符号、常用符号、补充标点在前，偏旁在最后；常用符号里
星形和几何图形、※、✓ 在前，键盘符号在后。

| 编码 | 分类 | 项数 |
|------|------|------|
| bq | 表情符号 | 1601 |
| ts | 常用符号 | 28 |
| bd | 补充标点 | 14 |
| sz | 数字序号 | 74 |
| jt | 箭头 | 13 |
| sx | 数学符号 | 49 |
| dw | 单位 | 5 |
| hb | 货币 | 6 |
| xl | 希腊字母 | 48 |
| py | 拼音字母 | 26 |
| pp | 偏旁 | 41 |

单位由 `/dw`、数学由 `/sx`、音符等由 `/ts` 输入。
中文、中文标点、半角状态空闲时输入 `/` 可浏览分类，再按一次 `/` 打出 `/`。

维护时只在对应分组中审核范围或显式码点及顺序，再运行：

```bat
python data/tools/generate_symbols.py --catalog data/symbol_catalog.json ^
    --output data/symbols.json
```

清单顶层的 `"emoji_words": "bq"` 让生成器同时写出 `symbols.json` 的 `emoji_words`：
中文词 → 最多 3 个该分类里的 emoji，供拼音候选在词后面显示（`engine.emoji_candidates`）。
来源是 `unicode/cldr48/annotations.zh.json`（CLDR 48 的中文 emoji 注释，固定 SHA-256）。
名字正好是这个词的 emoji 排前，其次是名字含这个词的（名字短的在前），再次是关键词含这个词的
（按 Unicode 的 emoji 顺序；CLDR 的关键词按字母排，不代表相关度）。单个汉字打得多，只收名字
就是这个字、或这个字加一个字、且关键词里有这个字的 emoji：“笑”有 😄（大笑），“小”没有 ▪️（黑色小方块）。

清单顶层的 `symbol_words` 是知意手写的“中文词 → 普通符号”（#59：上 → ↑、对 → √ ✓、度 → °；另有 CLDR 漏掉的爱心、心形 → ❤️），按清单里的顺序原样
写进 `symbols.json` 的 `symbol_words`（在 `emoji_words` 后面；来源一栏是 “Zhiyi IME (symbol_words, hand-written)”），
不混进 CLDR 生成的 `emoji_words`，重新生成也不会丢。词必须是汉字，符号不能为空、不能重复。运行时
`SymbolTable::emoji_for` 把同一个词的符号排在 emoji 前面，只去掉完全相同的重复（符号和它的 emoji 形式，如 ↖ 和 ↖️，两个都留，普通符号在前），
和 emoji 共用 `engine.emoji_candidates`（设置里的“表情和符号候选”）。

词典过滤与符号收录是两项独立决策：后续词典新增纯符号会被过滤，但不会自动加入清单。
新增符号应按用途、可发现性和体量单独审核，不能以词典是否包含它作为收录依据。

运行时分类范围由同一冻结数据派生：

```bat
python data/tools/generate_symbol_ranges.py ^
    --source data/tools/dict_builder/emoji_classification.json ^
    --output shared/src/symbol_ranges.inc
```

范围为 Unicode P/S 加非数字 Emoji 属性；数字只有组成 keycap 时才按 emoji 处理。
ZWJ、变体选择符及 tag 等组件不使纯图形变成普通词；带文字的混合内容保留。
运行时只编译紧凑码点范围，不加载完整 Unicode 或 emoji 序列表。
历史文件加载时逐条忽略符号，不强制重写磁盘；正常保存、合并导入时写出过滤结果。
