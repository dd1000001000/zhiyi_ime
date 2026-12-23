# 词典系统设计

本文讲词典文件的格式、怎样从源数据构建、运行时怎样加载。面向改词典格式或构建流程的人。词怎样排序见
[候选排序](candidate-ordering.md)，词库数据的来源和许可见 [data/README.md](../data/README.md)。

## 1. 架构概览

拼音从按键到候选经过三层：

| 层 | 运行时类 | 文件 | 作用 |
|---|---|---|---|
| 拼写 | `SpellingsIndex` | `*.spellings.bin` | 一段字母能读成哪些音节 |
| 切分 | `Syllabifier` | — | 用拼写表把整串输入切成音节，见[候选排序](candidate-ordering.md#1-默认排序拼音) |
| 词条 | `Dict` | `*.dict.bin`、`*.dict.idx` | 一串音节对应哪些词 |

短输入另有 `*.topn.bin`，直接从字母查到排好的候选，见[短输入快速路径](short-input-fast-path.md)。

五笔和其他码表不切分，只用 `*.dict.bin` 和前缀索引。

一个 `Dict` 对象还带着用户的数据：用户词、学习、固定、隐藏的词、自定义词表。它们不在上面这些文件里，见
[用户词库与候选偏好](user-dictionary.md)。

## 2. 词典包里的文件

`dictionary_manifest.json` 是清单，列出每个文件的角色、大小和 SHA-256。角色和文件名的对应在
`scripts/dictionary_bundle_layout.py`。

必需的：

| 角色 | 文件 |
|---|---|
| `pinyin_dict`、`pinyin_idx`、`pinyin_topn` | `pinyin.dict.bin`、`pinyin.dict.idx`、`pinyin.topn.bin` |
| `pinyin_spellings` | `pinyin.spellings.bin`（全拼） |
| `pinyin_spellings_<方案名>_shuangpin` | 六种内置双拼各一份 `pinyin.<方案名>-shuangpin.spellings.bin` |
| `wubi_dict`、`wubi_prefix_index` | `wubi86.dict.bin`、`wubi86.dict.idx` |
| `pinyin_reverse_index`、`wubi_reverse_index` | `*.reverse.idx`，按文字排序的反查索引。打包和校验时检查，输入法运行时不读 |

繁体的数据都是可选角色，安装包里都有：

| 角色 | 内容 |
|---|---|
| `pinyin_hant_dict`、`_idx`、`_topn`、`_regions` | 繁体拼音词典和地区用词权重 |
| `wubi_hant_dict`、`wubi_hant_prefix_index` | 五笔 86（繁體） |
| `table_<id>_dict`、`_index`、`_meta` | 倉頡五代、倉頡三代、速成、行列 30 |
| `zhuyin_tones` | 注音字调表 |
| `jyutping_dict`、`_idx`、`_topn`、`_spellings`、`yue_colloquial` | 粤拼词典和口语表 |

## 3. 二进制格式

所有整数都是小端。加载时检查 magic、版本和边界，不对就拒绝，不会猜着读。

| 格式 | magic | 版本 |
|------|-------|------|
| 拼写表 | `CXSPL\x03\0\0` | 3 |
| 词典 | `CXDIC\x02\0\0` | 2 |
| 音节 ID 索引 | `CXIDX\0\0\0` | 3 |
| 码表前缀索引 | `CXWIDX\x01\0` | 1、2、3 |
| Top-N 索引 | `CXTOPN\x04\0` | 4 |

`scripts/verify_dictionary_bundle.py` 按同样的要求检查词典包。

### 3.1 拼写表（spellings.bin）

压缩前缀树（Patricia trie），依次是 28 字节的头、节点、字符串。每个节点有一段字母、若干条拼写和若干个子节点。结构体在
`spellings_index.h`，一条拼写 15 字节：

| 偏移 | 类型 | 字段 | 说明 |
|---|---|---|---|
| 0 | uint32 | 音节偏移 | 在字符串区里的位置 |
| 4 | uint32 | 音节长度 | |
| 8 | uint8 | 类型 | 0 正常，1 模糊，2 缩写 |
| 9 | uint16 | 模糊组 | 用到哪几组模糊音，每组一位；0 表示不需要 |
| 11 | float | 可信度 | 自然对数；缩写是 ln 0.5 |

模糊音的拼写总在表里，运行时只取用户打开的那几组。没打完的最后一个音节由运行时补全，不在表里。

双拼的拼写表平时由服务端从方案包（`data/schemes/shuangpin/<id>/`，见[方案包](schemes.md)）在内存里编译，导入的方案也一样。词典包里
那六份是同一编译器的输出，在找不到方案包时用。全拼和所有双拼共用一份词典。

### 3.2 词典（dict.bin）

依次是 28 字节的头、词条、字符串。词条按音节串的字节序排列，每条 20 字节（`CandidateStoreEntry`，`candidate_store.h`）：

| 偏移 | 类型 | 字段 |
|---|---|---|
| 0 | uint32 | 音节串偏移，如 `ni:hao`；码表里是编码 |
| 4 | uint32 | 文字偏移 |
| 8 | uint32 | 音节串长度 |
| 12 | uint32 | 文字长度 |
| 16 | int32 | 词频或权重 |

Top-N 索引和前缀索引都用词条的序号引用它，不重复存文字。

### 3.3 音节 ID 索引（dict.idx）

把音节换成整数。文件里有音节表，和按“音节 ID 序列”排好序的词条序号，所以查一串音节、查以它开头的词都是二分查找。只有拼音
类词典有。

### 3.4 码表前缀索引（CXWIDX）

记录每个编码前缀下的全部词条，顺序在构建时排好。运行时二分找到前缀，直接读出来。依次是 48 字节的头、（第 2、3 版的）码元表、
键、词条序号。每个键 12 字节：压缩的编码、起点、个数，按压缩的编码升序。

第 1 版只给五笔 86：a–z，每键 5 位，最长 4 码。缺了这个文件，服务端不能启动，不会改用逐条扫描。

#### 码表索引 v2（形码，#76）

其他码表用第 2 版或第 3 版：

| 版本 | 用在 | 码元 | 每键位数 | 最长编码 | 码元表 |
|---|---|---|---|---|---|
| 1 | 五笔 86 | a–z | 5 | 4 | 无 |
| 2 | 内置繁体码表、导入的码表 | 最多 31 个 | 5 | 6 | 32 字节 |
| 3 | 码元多于 31 个的导入码表 | 最多 63 个 | 6 | 5 | 64 字节 |

- 码元表按码表自己的顺序列出可打印 ASCII，余下补 0。压缩值是“在码元表里的位置 + 1”，先打的键在高位。
- 同一前缀下，编码短的在前（`short_code_first` 可以关），再按权重从高到低，再按源文件里的先后。
- 旁边同名的 `.json` 记码元、最长码长、键名、文件自带的选项、造词规则和来源的 SHA-256。

写它的有两处，对同样的词条输出逐字节相同，改一处必须改另一处：

- `data/tools/dict_builder/table_index.py`：打包时写内置码表，入口是 `data/tools/build_builtin_tables.py`。第 3 版只有 C++ 写。
- `table_compiler.h`：在用户的电脑上编译导入的码表。先写临时文件再换上，`.json` 最后写，所以 `.json` 在就说明另两个完整。

读取源文件的是 `table_source.h`。认得哪些格式、什么样的行会跳过、什么时候整张拒收，见[形码码表](shape-tables.md)。

#### 码表造词

每张码表自己的词放在用户数据文件夹：五笔 86 是 `words_wubi.tsv`，五笔 86（繁體）是 `words_wubi_hant.tsv`，其他是
`tables\<id>.words.tsv`。每行“编码 Tab 词”。

编码按造词规则算：五笔 86 用自己的规则，其他码表用 `.json` 里的规则（`table_word_code.h`）。没有规则的码表不会自动造词，只能
手填编码。`TableWords`（`table_words.h`）管这个文件，会话用到这张码表时发现文件变了就重读。什么时候自动造词见
[形码码表](shape-tables.md)。

## 4. 构建流程

### 4.1 源数据

源词典是 SQLite，压缩成 `data/*.dict.db.zip` 放在仓库里：`pinyin`、`pinyin-hant`、`jyutping`、`wubi86`。拼写规则在
`data/schemas/` 和 `data/jyutping.schema.json`。内置繁体码表的源文件由 `scripts/fetch_deps.py` 下载到 `tools-cache/tables`。

主要的两张表：

| 表 | 列 |
|---|---|
| `dict` | `text`、`code`、`frequency`、`syllable_ids`（如 `ni:hao`） |
| `spellings` | 输入、音节、类型、可信度等，由规则重新生成 |

### 4.2 一条命令

```bash
python scripts/prepare_dictionary_bundle.py --data-dir data --output-dir dist/data \
    --topn-builder <topn_builder.exe> --scheme-tool <zhiyi-scheme.exe> --with-hant
```

`topn_builder` 和 `zhiyi-scheme` 要先编译出来。不加 `--with-hant` 就只做简体。它在临时副本上工作，不改源文件：

| 步骤 | 做什么 | 脚本 |
|---|---|---|
| 1 | 从 `symbol_catalog.json` 生成 `symbols.json`，必须和仓库里的一致 | `generate_symbols.py` |
| 2 | 去掉词典里的纯符号和表情 | `filter_dictionary_symbols.py` |
| 3 | 加入 `pinyin_additions.tsv`（补充的词）和 `pinyin_letter_words.tsv`（字母词） | `prepare_dictionary_bundle.py` |
| 4 | 修正音节 | `repair_pinyin_dictionary.py` |
| 5 | 去掉词频低于 100 的多字词；单字全部保留 | `prepare_dictionary_bundle.py` |
| 6 | 按规则生成拼写，写出拼写表、词典、索引 | `generate_pinyin_spellings.py`、`build_runtime_dictionary.py` |
| 7 | 生成 Top-N 索引 | `build_pinyin_topn.py`、`topn_builder` |
| 8 | 五笔 86 的前缀索引和顺序审计 | `build_runtime_dictionary.py --wubi-prefix-index` |
| 9 | 繁体数据 | 见第 5 节 |
| 10 | 编译六份双拼拼写表 | `zhiyi-scheme compile` |
| 11 | 最后写清单 | `prepare_dictionary_bundle.py` |

源数据改了以后，只需重新运行这条命令。单个脚本的参数看它的 `--help`。

### 4.3 修正音节

`pinyin.dict.db` 由 rime-ice 转换而来，音节间的空格丢了，一部分词切错了（西安成了 `xian`），一部分词没有注音。
`repair_pinyin_dictionary.py`：

- 有编码的词，按每个字自己的读音重新切分；带间隔号的译名只算汉字；
- 没有注音的词只留 3–4 个字的，读音优先取自词里已有的词，其余的字取常用读音，最多 4 种组合，词频记 100。

## 5. 用户数据

用户词、学习、手动固定、隐藏的词都是用户数据文件夹里的文本文件，每本词典一套：

| 词典 | 文件名的结尾 |
|---|---|
| 简体拼音 | `_pinyin.tsv` |
| 繁体拼音和注音 | `_pinyin_hant.tsv` |
| 粤拼 | `_jyutping.tsv` |
| 五笔 86 | `_wubi.tsv` |
| 五笔 86（繁體） | `_wubi_hant.tsv` |
| 其他码表 | `tables\<id>.*.tsv` |

模糊音和纠错的学习（`learning_fuzzy.txt`、`learning_typo.txt`）简体和繁体拼音共用。格式和语义见
[用户词库与候选偏好](user-dictionary.md)。

## 6. 繁体词典

### 6.1 繁体拼音词典（#62）

`pinyin-hant.*` 的格式和简体相同，词按 OpenCC 标准字形存（裏、着）。它的音节和简体一样，所以共用全拼和双拼的拼写表。
由 `data/tools/build_hant_pinyin_dictionary.py` 生成。

- **什么时候打开**：勾选了繁体、文件也在时，第一次用到才打开。
- **字形**：选台湾或香港时，查出的词在给出前换成当地字形，并用 `pinyin-hant.regions.tsv` 里的地区权重。每行是
  “`tw` 或 `hk`、词、音节、权重”，权重只会让词更靠前。换字形不用重开词典（`hant_forms.h`）。
- **地区权重的限制**：Top-N 没收的词，输入很短时不会因为权重而补进来。
- **常用字**：判断生僻字用 Big5 常用字表，不用简体的表。
- **没有繁体数据的地方**：用简体写的短语、内置日期、V 模式的中文数字，按 `data/opencc/` 的表转换（`script_convert.h`）。

### 6.2 注音字调表和粤拼词典（#62 Z2、J1）

**注音字调表** `zhuyin-tones.bin`：注音用繁体拼音词典，打了声调时按这张表留下这个调的字。表里没有的读音不过滤。格式：

- 头：`ZYTONES\0`、版本 1、音节数、音节区字节数、条目数；
- 音节区：不带调的拼音，以 NUL 结尾，已排序；
- 条目，8 字节：码位（uint32）、音节序号（uint16）、声调位（uint8，第 t 声是第 t−1 位，第 5 声是轻声）、0。按码位、音节序号排序。

**粤拼词典** `jyutping.*`：格式和拼音词典相同，音节是不带调的粤拼（`nei:hou`）。它有自己的拼写表：声母可以是 `ng`、`gw`、`kw`，
七对懒音各占一个模糊位。单个的 `m`、`ng` 是音节，不是字母。

**粤语口语表** `yue_colloquial.txt`：每行一个字或词，`#` 开头是注释。开着“粤语口语优先”时，表里的词加分。

生成脚本是 `build_zhuyin_tones.py` 和 `build_jyutping_dictionary.py`，都在 `data/tools/`。怎样打字见[注音](zhuyin.md)和
[粤拼](jyutping.md)。

## 7. 运行时加载

`dict.bin`、`dict.idx`、`topn.bin`、`spellings.bin` 都用 `MappedFile` 只读映射，打开时预取整个文件：

- 页面由文件支持，不占进程的私有内存，内存紧张时系统可以丢掉再读回。
- 映射期间不能原地覆盖或截断文件，只能改名。替换词典要写新文件、把旧的改名挪开、再换上新的（`MappedFile::rename_away`）。

服务端按清单加载，先核对文件。简体拼音或五笔 86 的文件缺失、损坏，或者 Top-N 索引和词典对不上，都会启动失败。繁体的文件有问题时，
只是那种语言或方式不可用。什么时候重新加载见[共享资源](shared-resources.md)。

`Dict::open` 是给工具用的另一条路：从 `dict.bin` 的名字推出其他文件，没有 `dict.idx` 就现场建，没有 Top-N 就不用。
