# 用户词库与候选偏好

本文面向开发者，说明用户数据在内存里怎么组织、存成哪些文件。候选怎么排见 [候选排序](candidate-ordering.md)，系统词典见
[词典系统设计](dictionary.md)，文件夹位置见 [路径解析](path-resolution.md)，界面操作见 [设置指南](settings-guide.md)。

| 数据 | 内容 | 代码 |
|---|---|---|
| 用户词库 | 用户添加或导入的词 | `UserLexicon`（`user_lexicon.h`） |
| 候选偏好 | 选过的词和整句，即自学习 | `CandidatePreference`（`candidate_preference.h`） |
| 手动候选顺序 | 某个编码固定在最前的候选 | `ManualCandidateOrder`（`manual_candidate_order.cc`） |
| 隐藏的系统词 | 用户不想看到的系统词 | `DisabledSystemLexicon` |
| 自定义词表 | 导入的词库和“我的词表” | `ExtensionLexicon`（`extension_lexicon.h`）、`ListedWords`（`listed_words.h`） |

头文件在 `engine/include/cxxime/`，实现在 `engine/src/`。对外都经过 `Dict`（`dict_user_data.cc`）。

## 文件

都在用户数据文件夹里，默认是 `%USERPROFILE%\zhiyi\`。每种词典各有一套：

| 输入方式 | 用户词库 | 候选偏好 | 手动候选顺序 | 隐藏的系统词 |
|---|---|---|---|---|
| 简体拼音 | `user_pinyin.tsv` | `learning_pinyin.tsv` | `candidate_order_pinyin.tsv` | `disabled_pinyin.tsv` |
| 繁体拼音、注音 | `user_pinyin_hant.tsv` | `learning_pinyin_hant.tsv` | `candidate_order_pinyin_hant.tsv` | `disabled_pinyin_hant.tsv` |
| 粤拼 | `user_jyutping.tsv` | `learning_jyutping.tsv` | `candidate_order_jyutping.tsv` | `disabled_jyutping.tsv` |
| 五笔 86 | `user_wubi.tsv` | `learning_wubi.tsv` | `candidate_order_wubi.tsv` | `disabled_wubi.tsv` |
| 繁体五笔 | `user_wubi_hant.tsv` | `learning_wubi_hant.tsv` | `candidate_order_wubi_hant.tsv` | `disabled_wubi_hant.tsv` |
| 其他码表 | `tables\<id>.user.tsv` | `tables\<id>.learning.tsv` | `tables\<id>.order.tsv` | `tables\<id>.disabled.tsv` |

此外：

| 文件 | 内容 |
|---|---|
| `words_wubi.tsv`、`tables\<id>.words.tsv` | 码表输入的造词 |
| `learning_english.json` | 英文纠错的选择和学到的英文单词，提交两次后生效 |
| `learning_fuzzy.txt`、`learning_typo.txt` | 学到的模糊音和拼音输错的习惯；双拼同一串键先出带辅码的词还是平常的词 |
| `wordlists\index.json`、`wordlists\<编号>.tsv` | 自定义词表；`my-zh`、`my-en` 是“我的词表” |

## 用户词库

### 索引

`UserLexicon` 用几份只存条目编号的索引查词，不扫描全表：按编码精确匹配、按前缀（1–6 个字母）、按首字母缩写、按首字母混合键、按文本，
以及按编码排序的列表（更长的前缀用二分）。混合键的桶里只留排在前面的 64 条。

一次查询最多检查 `QueryBudget::max_user_scan`（默认 256）条，达到上限就停，并标记 `truncated`。

### 评分

`score_match()`（`user_lexicon_query.cc`）：

```
score = base + clamp(frequency, 1, 50000) + recent_bonus
recent_bonus = max(0, 1000 − delta)，delta = 词库当前序号 − 这个词的序号
```

| 匹配情形（从上到下取第一个符合的） | base |
|---|---|
| 精确匹配，或输入和编码一样长 | 200,000,000 |
| 缩写、混合键 | 120,000,000 |
| 五笔的前缀匹配 | 4,000 |
| 前缀不超过 2 个字母 | 4,000 |
| 只差 1 个字母就打全 | 800,000 |
| 至少打了一半 | 160,000 |
| 其余前缀 | 4,000 |

### 更新和文件格式

加载、添加、修改、删除和导入都在 `transaction_mutex_` 里准备好新的快照和索引，再一次发布，并增加 `version()`。
名字带 `_and_save` 的接口把改动和写盘放在同一个事务里，写盘失败时内存不变。

文件是 TSV，每行 `词 <Tab> 编码 <Tab> 词频`，可以有第四列：冒号分隔的音节。导入是严格模式：文件不超过 64 MiB，任何一行有错就整份不导入；
成功后替换当前词库。

加载、导入和手工添加时都去掉纯符号的词；只由 emoji 组成的词（例如把 `dz` 设成 👍）可以保留。

## 候选偏好

做法参照 Rime 的用户词典：每选一次计一次，权重随时间衰减。

### 记录

- 有音节的词，按“词 + 音节”只有一条记录，不管当时打的是哪些字母：在 `xianzai` 下选过“现在”，打 `xz` 时也有效。
- 符号不记。私密输入框里、或自学习关着时，什么都不记。
- 刚上屏就按 Backspace，说明选错了，`revoke_candidate_preference` 撤回这次记录。
- 逐段选出来或由组句上屏的拼音整句也记在同一个文件里，带“整句”标记。
- 中文候选里选的英文词（整个输入就是它，如 `ai` 选 AI）也记在拼音的文件里，和中文词共用一个计数，所以能比谁最近用得多。它按“词 +
  所打的字母”记，不当作拼音候选，也不告诉高级模型；放在第几位见[候选排序](candidate-ordering.md#7-固定位置的候选)。

### 权重

任何词每选一次是一个 tick，权重每 200 个 tick 衰减到 1/e：

```
dee_now = dee × exp((sequence − 当前 tick) / 200)
```

| 状态 | 效果 | 何时结束 |
|---|---|---|
| 选过一次 | 在它所在的排序组里加 1,500,000（相当于词频 ×20），不越过组的上限；不在本次结果里时按记住的分数补进来 | 权重低于 0.35 时遗忘 |
| 选过两次以上 | 置顶，分数从 210,000,000 起，最近常选的在前 | 权重低于 0.05 时退回只加分，再选一次又置顶 |

- 全拼、双拼、注音和粤拼默认用统一搜索，那里只加分、不置顶（见 [candidate-ordering.md](candidate-ordering.md)）。上表是原来的顺序。
- 五笔和其他码表没有可加分的词频尺度，选一次就置顶。
- 用声母或没打完的音节命中时，按拼写可信度减分，所以打全的排在前面。
- 整句选过一次时，排在组出来的句子之前、打全的整词之下；选过两次以上和词一样置顶。

`apply_candidate_preferences` 在每次翻译时应用偏好，并把不在结果里的条目补进来（`origin = kLearned`）。

### 文件格式

TSV，8 列：词、输入码、候选编码、次数、序号、音节、权重、排序分；整句有第 9 列 `s`。旧版本的 6 列和 7 列也能读。
英文词的输入码是 `english` 加所打的字母（AI 是 `englishai`），没有音节：1.9.4 及更早的版本照样保留和备份这些行，打 `ai` 时不会查到它们。
改动后约 1.5 秒写盘，已遗忘的条目不再写出。`freeze()` 之后不再接受改动，但仍能保存。

## 手动候选顺序

给一个编码固定的候选，按“词、编码、音节”匹配，整体放到最前面；其他候选保持原来的顺序。设置窗口里没有编辑它的页面，文件里的内容照常生效。

- 每个编码最多 16 条，全部最多 100,000 条，文件不超过 16 MB。
- 文件首行是 `# zhiyi-candidate-order format=1`，之后每行 5 列：输入编码、词、候选编码、音节、位置（从 1 开始）。
- `version()` 是内容的哈希。控制管道上可以用 `kQueryCandidateOrder`、`kSetCandidateOrder`、`kClearCandidateOrder`（`lexicon_control.h`）
  读写，写入时带 `expected_version`；不一致时返回 `ERROR_REVISION_MISMATCH`。

## 隐藏的系统词

每行一个词。查询时统一过滤，也过滤自定义词表里的词。写盘失败时内存不变。

## 自定义词表

用户导入的词库不进用户词库，而是作为**扩展词典**和系统词典一起查，按系统词的规则排。

### 读取（`word_list_read.cc`）

支持搜狗细胞词库 `.scel`、Rime 词典 `.yaml` / `.yml`，以及文本 `.txt`、`.csv`、`.tsv`。按内容识别格式：

- 文件最大 64 MB。编码可以是 UTF-8、UTF-16、GB18030 或 Big5；个别损坏的行跳过。
- Rime 词典按文件头的 `columns` 取列；`import_tables` 列出的词库要放在同一个文件夹里，一起读，找不到的记在 `missing_tables`。
- 文本按 Tab 或逗号分列，可以有表头。中文行取词、拼音和权重，英文行取词或短语；英文后面跟中文释义的当作单词本。
- 拼音可以带声调符号或数字，音节用 `'`、`-` 或空格分开；没有分隔时按字数切开，有几种切法时取系统词典的读法。
- 没有拼音的中文词表单独返回 `kNoPinyin`。
- 跳过的行按原因计数，各留一个例子，预览里会列出来。

### 对照系统词典（`word_list_resolve.cc`）

- 拼音：每个音节都要在系统音节表里，音节数等于字数。系统已有的同字同音词留在词表里，但不再进候选。
- 只有五笔编码的词，用系统词典推出读音，并标记为“推出来的”。
- 没给五笔编码的词，按五笔 86 的组词规则算出编码。
- 词频：两字词 1000，三字以上 500，单字 100；文件有权重时，按名次在一半到两倍之间分配。英文默认 400，按名次 300–500。

### 存放（`server/src/word_list_service.cc`）

- 词表文件的首行是 `# zhiyi-wordlist format=1`。中文每行：词、音节、五笔、词频、`g`（读音是推出来的）、`known 读音`（系统词典已有这个读音，可以是空的）；英文每行：词、分数。旧版本不认识最后一列，会跳过只有它的词。
- `index.json` 记每份词表的编号、名称、原文件名、格式、语言、导入时间、是否启用、计数和原文件校验和。它损坏或不见时按词表文件重新生成。
- 中文、英文各最多 64 份；同一个文件不导入第二次。
- 设置程序经控制管道的 `kWordListRequest`（`ipc/include/cxxime/word_list_control.h`）预览、导入、启用、停用、删除词表，以及管理“我的词表”。
- 启动、重载词典和每次改动后，服务程序的一个后台线程（`WordListApplier`）把启用的词表合并去重，交给 `Dict::set_extension` 和 `EnglishLexicon::set_extension`；中文词里算用户自己的（见下面“告诉高级模型的词”），包括系统已有的，交给 `Dict::set_listed_words`，只供查找，不进候选；例外是“我的词表”里没打完的长词，见[候选排序](candidate-ordering.md#7-固定位置的候选)。
- 几十万个词的词表要几秒才生效，期间照常打字，只是还没有这些词。期间又有改动时，正在做的作废，按最后的词表重做。
- 删除词表时，只属于它的词的候选偏好也一起删除。只在停用词表里的词，学习记录不再把它补进候选；什么都没学过时，不读停用的词表。
- 每份词表可附带跟词和整组位置。两部分一起启停、替换或删除，文件按版本写入，校验成功后切换索引。多份来源提供的同一个跟词合并显示，停掉其中一份不会删除另一份的数据。跟词和快捷短语一样，选中时不参与自学习，上屏后按普通文档文字处理。
- 完整备份的 `wordlists/wordlists.json` 一并保存普通词、跟词和位置。恢复“我的词表”时按原词补充缺少的组，已有组沿用本机的跟词和位置。导入旧备份不会清除本机跟词。“我的词表”的单独文本导出只含普通词条。

### 查询（`extension_lexicon.h`）

`ExtensionLexicon` 只读，改动时整份换掉，正在查询的线程不受影响。

- 拼音词按系统词典的音节编号排序，所以和系统词走同样的查询，也参与组句和分段选词。
- `pinyin.topn.bin` 只有系统词，扩展词典另有一份规则相同的短输入索引，见 [短输入快速路径](short-input-fast-path.md)。
- 五笔先精确匹配，再按码长，排在同一组的系统词之后。

## 告诉高级模型的词

`Dict::is_own_word()` 判断一个候选是不是用户自己的词：启用的自定义词表里的（`ListedWords`，系统词典已有的也算），或者用户加的、学到的新词，而且系统词典里没有这个词（不管读音和编码）。
系统词典的词由 `Dict::index_texts()` 建索引，只在打开高级模型时建（`EngineRuntimeState::create`）。
高级选词逐个问当前页的候选；混输用 `Dict::own_words_read_as()` 按音节取。改错的保护用 `SessionManager::is_user_word()`，用户加的词不管系统词典里有没有。
“我的词表”里的词都算。导入的词表可能有十万个常用词，所以系统词频（不管读音）到 `playground.uni.common_word` 的词不算（`remove_common_words`，应用词表时去掉）：告诉模型会把普通句子带偏，保护它们会让改错改不动。
混输分词时，系统词典也有的词不强行合并，只是概率不低于一个下限（`mixed_align.cc` 的 `kListedWord`），所以加了“我的”也还是切成“我”“的”。

## 缓存失效

| 数据 | 用什么判断 |
|---|---|
| 用户词库和自定义词表 | `Dict::user_dict_version()`：用户词库的版本加扩展词典的代数，是查询缓存键的一部分 |
| 手动候选顺序 | `ManualCandidateOrder::version()` |
| 候选偏好 | 不进查询缓存，每次翻译时应用 |

## 并发

- 用户词库、候选偏好和手动候选顺序的查询拿共享锁，改动和写盘各自串行。
- 用户词库的删除是软标记，不从容器里移除。
- 后台服务用 `reload_mutex_` 串行化词典重载和会话的创建、销毁；关闭时先冻结候选偏好，再强制保存。
