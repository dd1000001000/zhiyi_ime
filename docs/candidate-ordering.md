# 候选排序

本文档讲一页候选是怎么排出来的：从输入查出候选、默认排序、学习偏好与手动固定、全拼长词提前、上文推荐，
到快捷短语、英文单词等固定位置的候选和分页。（原来的“候选排序设计”“候选词选词算法”“候选的位置”三篇合并于此。）

## 概述

第一页按下面的顺序排出来，每一步只调整前一步的结果：

| 步骤 | 做什么 | 代码 |
|---|---|---|
| 1. 查词与默认排序 | 从词典、用户词库查出候选，按词典打分排序（无个性化数据时的顺序） | 每种输入方式自己的翻译器（见下面“按输入方式分开的部分”） |
| 2. 学习偏好 | 选过的词加分或置顶（`apply_candidate_preferences`），再按分数重排 | 同上 |
| 3. 手动固定 | 为某个编码固定的词按指定顺序放在最前（`apply_manual_candidate_order`） | 同上 |
| 4. 全拼长词提前 | `xian` 的“西安”这类多音节词放到第 4 位（手动固定的词多于 3 个时在它们之后） | `pinyin_translator.cc` 的 `promote_long_words` |
| 5. 上文推荐 | 第一页取 2 页的候选，模型（或插件）按光标前的文字挑一个放到首位并标星，再截回一页 | `engine.cc` 的 `translate_composition`、`laya_rerank.cc`、`plugin_rank.cc` |
| 6. 固定位置的候选 | emoji 跟在它的词后面；快捷短语、日期时间、英文单词放到各自的位置 | `engine.cc`、`candidate_placement.h` |
| 7. 分页 | 第 2 页起来自一个翻页池（不再经过模型和插件），第一页没放下的候选排在最前 | `engine.cc` 的 `translate_later_page`、`later_pages.h` |

要点：

- **手动固定 > 学习偏好 > 默认排序**。上层只改变下层结果的先后，不改变候选集合（手动固定可能补回被截断的词典候选，
  见[边界与交互](#9-边界与交互)）。
- **上文推荐不动手动固定的词**：模型只在它们之后挑，挑中的放在它们后面。
- **固定位置的候选在所有排序之后放进去**，模型看不到也挪不动它们。
- **后页不重新排第一页**：第 2 页起从翻页池里接着取，已经显示过的候选不再出现（见 [第 8 节](#8-分页与缓存)）。

### 按输入方式分开的部分

一页怎么排（上表第 2-7 步）只有一份，全拼、双拼、五笔共用：学习偏好、手动固定、模型和插件、固定位置的候选、首页填满、
同一文字只出现一次、纠错不坐第 1 位、翻页池。每种方式只有两样不同：

1. **候选从哪来、打的键怎么对上词典读音**，各在自己的文件里：

   | 方式 | 文件 |
   |---|---|
   | 全拼（含简拼、混拼、字母词、纠错） | `pinyin_translator.cc`；纠错 `pinyin_typo.cc` |
   | 双拼 | 同一个 `PinyinTranslator`，用方案的拼写表读键；按路径的音节查词和读音闸门在 `shuangpin_source.cc`；单打的键另经全拼读一遍（“桥”，`shuangpin_bridge.cc`） |
   | 五笔 | `wubi_translator.cc` |
   | 辅码（全拼、双拼共用） | `pinyin_aux.cc` |

   简拼不是一种方式，是读法：同一串字母里可以混着整音节、声母和字母，全拼和双拼里都有。
   “这些键能不能拼出这个读音”只在一处判断：`TypedReadingMatcher`（`engine/src/reading_match.h`）。每个输入建一次
   切分图，再问任意多个读音：每个音节都要由方案的一个完整拼法打出（模糊音开着时算模糊拼法；音节后的 r 键是“儿”；
   字母词的字母由它自己的键打出；撇号是音节边界）。`still_typing` 时最后几个键可以是没打完的音节，词也可以比键长
   （`zhuqi` 的“住起来”）。用它的地方：`laya.exact_pinyin_first`（`Engine::exact_spelling`）、纠错的整音节检查、
   双拼的读音闸门（下面）。

   **双拼的读音闸门**（`shuangpin_source.cc` 的 `keep_spellable_readings`，PR #73 提出的规则）：双拼两个键打出的是一个
   打完的音节，边界也是定的。所以方案自己的候选，读音都必须能由所打的键拼出来：`vuqi`（zhu qi）不出 竹签
   （zhu:qian）、主桥；小鹤 `fhan`（fang an）不出 反感（fan:gan）；`xm`（xian）不出 西安（xi:an）。学过的词、手动固定的词
   也一样（全拼、双拼、简拼、五笔共用一份词库，词只在打的键能拼出它的地方出现）：全拼学过的 先 不出现在 `xi` 下，
   就（jiu）不是 `jixu` 的前缀候选 ji，学过的 请求 不出现在 `qyqi` 下（`qyqq` 照常出）。放行的：最后单独一个键是正在打的
   音节（`vuq` 出 竹签），比键长的词（`vuqi` 的 住起来），开着的模糊音（`chen` 的键出 cheng 的词），字母词的字母
   （`upj` 的 U盘），音节后的 r（儿）。前缀候选按它占的键判断，要求打全。没有读音的候选不查。
   - 只在一处：方案的整份列表（从第一个候选起，至少 30 个，翻页池照原样）出来以后、和桥合并之前
     （`shuangpin_scheme_list`）。所以词典、Top-N 索引、用户词、我的词表、学习、手动固定、前缀候选、辅码列表都经过它。
     桥的候选（`Candidate::shuangpin_bridge`，单打的键当声母读）在闸门之后合并，不查；桥自己只留拼得出它那种读法的候选。
     辅码状态的页面按原样建好再查（查掉一个时这一页少一个）。
   - 候选从哪来（`shuangpin_source.cc`）：每条路径有一个带边界的 key（`ShuangpinKey`：读音 `zhu:qi`，字母 `zhuqi`）。
     词典按音节 ID 查，本来就对。Top-N 索引、用户词、我的词表、学习、手动固定是按全拼字母存的，`zhuqi` 也会查到全拼
     那种读法的词；每条路径只留以自己读音开头的词（`finish_shuangpin_path`），快速路径向 Top-N 要一个 key 的全部
     64 个（`lookup_shuangpin_paths`），留下的够一页就不用走慢路径，同读音词的先后和以前一样（视频、食品）。所以闸门
     几乎不用再丢东西。
2. **几个开关**，每种方式一行数据，在 `engine/src/method_traits.cc`：

   | 开关 | 全拼 | 双拼 | 五笔 |
   |---|---|---|---|
   | 候选按拼音读（组句、模型的音节槽位、打全优先、长拼音后页按段、什么都读不出时给字母、F2 英文通道） | 是 | 是 | 否 |
   | 模型读什么 | 打的键 | 候选读音的全拼 | 不读拼音 |
   | 键就是拼音字母（模糊音的代价按字母算、学习按字母记、U/V 模式不用 Shift） | 是 | 否（学习按音节的全拼记） | 否 |
   | 内置日期、时间、星期（rq、sj、xq） | 是 | 是（2026-12-12 用户决定保留） | 否 |
   | 中文里的英文单词 | 是 | 只在读不成拼音时 | 否 |
   | emoji 跟在词后 | 是 | 是 | 否 |
   | 打全的字母词置顶（U盘） | 是 | 否（由方案的键和桥读出） | 否 |
   | 两个键时拼出的音节的候选排第一（vg 正 / 中国） | 否 | 是 | 否 |
   | 单打的键经全拼再读一遍（桥） | 否 | 是 | 否 |
   | 翻页池逐页变大 | 否 | 否 | 是 |

   页面层的代码只问这些开关，不问现在是哪种方式。`test/data/page_layer_method_check_test.py` 检查页面层的文件
   （`candidate_placement`、`later_pages`、`candidate_tiers`、`custom_phrases.cc`、`plugin_rank.cc`）和 `engine.cc` 里
   排页面的函数（`translate_composition`、`translate_later_page` 等）里没有方式判断。要给一种方式开关一样东西，在
   `method_traits.cc` 那一行里改，不在页面代码里加 `if`。

相关文档：

- 短输入快速路径与 Top-N 索引见 [短输入快速路径](short-input-fast-path.md)；
- 五笔默认排序的质量约束与审计见 [五笔候选质量排序](wubi-candidate-ranking.md)；
- 学习偏好与手动固定的数据结构、持久化见 [用户词库与候选偏好](user-dictionary.md)；
- 快捷短语的写法见 [快捷短语](custom-phrases.md)；
- 查询预算与超时见 [查询预算与候选收集](query-control.md)。

## 1. 默认排序：拼音

```
用户输入 → TSF → IPC → Engine::process_key → PinyinProcessor → PinyinTranslator → 候选词列表
```

`PinyinTranslator::translate()` 分四步；短输入另有 Top-N 快速路径（见 [短输入快速路径](short-input-fast-path.md)），
其分数由构建期按同一公式预先算好，顺序与这里一致。

### 1.1 拼写图（Syllabifier）

将输入字符串（如 `"sdf"`）构建为拼写图。图中每个节点是输入位置（0, 1, 2, 3），边是输入片段→完整拼音音节的映射。

```
输入: s d f
      │ │ │
      ▼ ▼ ▼
     s→shui  (缩写, 消耗1字符, 信度-0.693)
     s→sa    (缩写, 消耗1字符, 信度-1.2)
     ...
     d→dian  (缩写, 消耗1字符)
     d→da    (缩写, 消耗1字符)
     ...
     f→fei   (缩写, 消耗1字符)
     f→fa    (缩写, 消耗1字符)
```

每个位置的边来自 `SpellingsIndex::prefix_search()`（Patricia trie 前缀搜索）。三种拼写类型：

| 类型 | 示例 | 说明 |
|------|------|------|
| 正常拼写 | `"shu"→"shu"` | 输入=音节，完全匹配 |
| 模糊拼写 | `"zong"→"zhong"` | 模糊音纠正（z/zh 不分） |
| 缩写 | `"s"→"shui"` | 声母缩写，消耗 1 字符 |
| 字母 | `"u"→"u"`（U盘 的 U） | 字母词的字母（1.7 节）：只有它自己这一个键，类型和信度同声母（缩写，ln 0.5），但算“打全了”；只在整条读法都打全时出现 |

### 1.2 路径枚举（enumerate_paths）

从图中枚举从位置 0 到最远可达位置的所有音节路径。

```
图:   0──s→1──d→2──f→3
       ├─sha→1
       ├─shai→1
       └─...×35

路径: ["shui","dian","fei"]
      ["sa","da","fa"]
      ["shi","da","feng"]
      ...
```

- **最优先枚举（A\*）**：路径按"可信度 + 音节权重"从高到低产出。可信度就是最终排序用的那一个（每个简拼、
  模糊音各扣一次）；音节权重是该音节在词典里的占比取对数（`engine/src/syllable_frequency.h`，由
  `scripts/gen_syllable_frequency.py` 从词典生成）。每个声母会展开成它的全部音节（`womsh` 的 m、sh），
  以前的深度优先按字母序展开，256 条的上限花在 wo:ma:sa:ha… 上，根本到不了 wo:men:shi，于是 `womsh` 没有
  我们是、`zhegsh` 没有 这个是、`tabsh` 给 他把手；现在 men、shi 这些常见音节先出来。搜索对每个位置先算好
  "到终点还能拿到的最高分"做启发值，所以只展开即将被报出的那些路径的前缀，死胡同从不进入。
- **枚举上限**：`Syllabifier` 最多产出 256 条路径（`engine/src/syllabifier.cc` 的 `kMaxPaths = 256`），
  `PinyinTranslator` 只消费前 128 条（`pinyin_translator.cc` 的 `kMaxPaths = 128`）：全拼后面跟两个声母时
  读法有几百种，想要的那种（`womenjd` 的 jue:de）未必在前 64 条里。
- **儿化**：音节之后的 r 读成 儿（`huar` 花儿、`nar` 哪儿、`yihuir` 一会儿），当作打全的音节 er（可信度 0），
  查到的词在这个位置必须真是 儿（十二、华尔 不算）；r 做声母的读法（华人、纳入）照旧是简拼，于是
  `nar` 先给 那儿 / 哪儿，再给 纳入 / 那人。Top-N 索引为以 儿 结尾的词另外生成 r 结尾的 key。
- **末音节补全**：切分一次之后总是再切一次开着末音节补全（`enable_terminal_completion`，"ji" → jie、
  "buzhida" → bu:zhi:dao），只收尾音节是补全的那些路径，和 Top-N 索引对它收录的每个 key 都做补全保持一致：
  `buzhida` 给 不知道（补全组，在打全的 不知大 之下、更长的 不知大体 之上），`xianggan` 给 香港，`huanyin`
  给 欢迎。以前只在全拼路径查不到词时才补全，7 个字母以上的输入就少了这些候选。

### 1.3 路径过滤（has_prefix）

将每条路径的音节转为整数 ID 序列，查询 ID 索引（`id_index_`）：

```
["shui","dian","fei"] → [id(shui), id(dian), id(fei)]
```

二分查找 + 前缀匹配。只有词典中存在对应 N 元音节记录的路径保留（`QueryScratch::live_path_indices`）。不存在的路径被丢弃（如 `["sa","da","fa"]` ——不存在这个三字词）。

### 1.4 查词与打分（lookup_by_ids + sort）

对保留的每条路径，在二进制词典中查找所有匹配词条：

```
id_index_ 二分查找: "shui:dian:fei" → entries[117200..117500]
  扫出: 水电费(freq=117200), 税费点(freq=85000), ...
id_index_ 前缀匹配: "shui:dian" → entries[...]
  扫出: 水电(freq=150000), 水点(freq=90000), ...
```

同时查询用户词库（见[第 3 节](#3-用户词)），补充个性化候选。

每个候选按 Rime 的方式打分（`rank_fallback_candidate`，与 Top-N 索引同一公式，见
[短输入快速路径](short-input-fast-path.md#排序规则)）：先分组——音节全部对上（完整）> 最后一个音节靠补全、
或输入能切成完整音节却走了简拼（补全）> 覆盖全部输入的组句（见下）> 词比输入长（更长的词）；组内按
`ln(词频) + 路径可信度`（每个简拼音节 ln 0.5，补全的音节再加 ln 0.1 即共 ln 0.05，模糊音再加 ln 0.2，
结尾的 儿 打成 r 不扣分）。

- 词典里处在权重下限（100，导入的长尾词）的词，在路径用了声母时不做补全也不做更长的词：`nikanx`（x 只是声母）
  不会给 你看行不行，而 `biecuogu` 仍补全出 别错过。
- 既靠模糊音又靠声母才能覆盖输入的词（开了 n/l 模糊时 `nikanx` 的 李康勋）归入"更长的词"一组，
  排在按所打字母组出的句子（你看+下）之后。
- 词典几乎没见过用的单字（词频不超过 100：㝵、給、瘧、祋）排在所有词和句子之后，分数只取对数分的百分之一
  （`kRareCharacterScale`）：`de` 是 的 地 得 德 嘚 锝 然后才是 等、定额，而不是一页生僻字。
- 比输入长的词是联想：分数最高的 3 个留在原位（`kLeadingExtensionWords`），其余的一个不丢，排在所有常用的
  候选（整词、句子、前缀候选）之后、生僻单字之前，按词频从高到低：`bandaoti` 第 1 页是 半导体、半导体产业、
  半导体激光器、半导体业，后面接前缀候选 搬到 / 半，再往后翻才是其余的 半导体×××（2026-12-08 起；以前只留 3 个）。
  第 1 页不满一页时用这些联想词补满（`nv`：女 虐 疟 女人 女性 女孩 女子），模型排过的条目不动。

所有路径的结果合并去重，按分数降序排列（`sort_candidates_by_score`：score desc → 文本长度 asc → 文本字典序）。

整个输入的候选和前缀候选（读到一半的，如 `jie` 按 ji'e 切开的 ji）合并时，先放分数最高的 10 个整输入候选
（`kLeadingFullSpanCandidateCount`），再放前缀候选，再放其余的整输入候选（`group_parts_after_leading_wholes`）。
往后翻的候选池里（第 1 页不变，模型排的仍是原来那批），输入正好是一个打全的音节时（`jie`、`xian`，双拼的两个键）不设 10 个的上限：常用的整输入候选全在前缀候选之前
（`PinyinTranslator::leading_wholes`，2026-12-20 起），`jie` 往后翻先是 节 杰 街 借 介 阶……，再到 ji 的字；
多个音节（`zhongguo`）仍是 10 个。后置的扩展词和生僻字照旧排在最后。

### 组句

整词候选不足一页时，`PinyinComposer` 在完整音节路径上把多个词拼成整句，做法同 Rime 的 Poet（不带语法模型）。
词典里没有覆盖全部输入的词（完整或补全）时，句子排在只是更长的词之前；和补全词（`wansha` 的 晚上）比，
Rime 按分数：常用词的 ln(词频) + ln 0.05 远高于两个以上词各扣 ln(1e-6) 的句子，所以句子排在补全组的底部
（`kSentenceBase`，45,000,000 起、补全词之下，组内按句子分数）。已有整词覆盖输入时（`mohei` 有 抹黑），
句子只是备选，排在所有词之后（`covered_sentence_frequency`），和 Rime 在有整词时不给句子一样：

- 句子分数 = Σ（ln(词频 / 1e8) + ln(1e-6)），每多一个词扣 ln(1e-6)，所以词越少、越常用越好；
- 每段音节取最多 3 个同音词，只取词频不低于该段最高者 10% 的（改/该 保留，瓦/哇 不要）；
- 歧义切点两边合起来也能读作一个音节，如 `xian` 的 xi|an。跨过切点或从切点起词都扣 ln 10。手动键入分隔符时不扣分；
- 只有一个词的组合不输出，词典候选已有；
- 常规组句先选至多 5 句。至少 4 个音节且没有整词覆盖或启用评分器时先选至多 8 句。其他切法的最佳结果足够接近时还可补入至多 3 句。第一页前排的自动组句仍最多 5 句（`engine.shown_sentences`），同一读音最多 3 句（#80）；长输入和最后一个音节没打完时只放 1–2 句（#89，见下）；
- 没有词图评分器时按词频和切分代价排序。词频无法判断语义，例如 `xianhenre` 的“先很热”可能排在“西安很热”之前。输 `xi'anhenre` 可指定切分。开启上文推荐后，实际顺序还取决于模型、上文和词语 n-gram；
- 每段的同音词按词频从高到低存放，取够后即停止扫描，13 个音节以上的长句不会因扫描预算
  （`max_entry_scans = 2048`）用完而缺最后几段；ü 打成 v 的拼写（jv、lve）也参与组句；
- 最后一个音节还没打完（`…yizhengj`）时没有整句候选：第一个候选是已打完部分的整句（`…yizheng` 的组句），
  选中后剩下的字母接着打（`translate()` 的 leading sentence）。
- 最后一个音节没打完、但有整句（末尾 1–2 个字母只是音节的开头：`womenquchifanb` 的 b、`…zaitl` 的 tl；
  整句来自下面的 `compose_typed_spans`）时（#89）：第一页只放 1 条整句；第 2 条整句的组句器分数（ln）和第 1 条
  差不超过 `engine.unfinished_sentence_gap`（默认 1.5）才放，模型把别的句子挪到第一时按挪后的第一条比；
  其余整句按原顺序排到第 2 页开头。整句后面紧跟已打完部分的整句（我们去吃饭，`engine.unfinished_prefix_sentence`）：
  取第一条整句去掉末尾没打完那几个音节的字（字和音节对不上时才另外组句），再接前半句的词（我们去、我们）。
  每种读音的第 4 句起本来就后移，不算进条数。
  “没打完”指输入的任何切法都不以完整音节结尾（`pinyin_internal::unfinished_tail_letters`）。
- 最后一个音节打全的长输入（音节最少的切法也有 `engine.long_input_syllables` 个，默认 4；全拼和双拼）同样
  只放 1–2 条整句（用户 2026-12-19，#89）：`womenquchifan` 第一页是 我们去吃饭 / 我们去 / 我们 / 我 / …，
  我们取吃饭 等排到第 2 页开头；不插“已打完部分”的整句。判断在 `pinyin_internal::few_sentences`。
  更短的输入（`nianzhao`、`xianhenre`、`xianzai`）仍按上一条（同读音 3 句、共 5 句），词典的词不受影响。
  第一页本身的部分凑不满一页时（双拼的部分列得少），后移的整句先补满第一页。

长拼音（`laya.continuation`，默认开，至少 4 个音节）时，组句的词不只按词频打分：上文推荐模型的续写头给词图里
每个词的每个字打分，和词频分按 `laya.continuation_weight` 混合，整句由模型和词频一起决定。模型没加载或没有这个头时
退回上面只按词频的做法。

**全拼混着声母的输入**（`rangwolaibsmoxing`、`zhegemx`、`nikanx`）没有一条全拼音节路径，上面的组句不会
运行；只要没有一个打全的词覆盖全部输入——Rime 同样在有整词时不给句子——`compose_typed_spans`
直接在输入字母上组句。词是靠声母覆盖输入的（`womenjd` 的 我们决定）时句子照样组，但排在所有词之后
（`covered_sentence_frequency`），给上文推荐挑（我们+觉得）：

- 输入的每个子串 `[start, end)` 查一次 Top-N 索引（它的 key 本来就含简拼和混拼：`bs`、`mx`、`x`、`rangwolai`），
  子串恰好拼出的词（每个音节打全或只打声母）成为一条边，分数同 Poet：`ln(词频 / 1e8) + ln(1e-6)`，
  每个声母 ln 0.5；
- 声母后面明明接着打了这个音节的全拼时（`nikanx` 里把 看 读成 k），再扣 ln 0.05——Rime 的切分器会直接丢掉
  这种简拼边；单个声母只配一个单字（`wssb` 的 维生素 + 把）再扣 ln 0.1；
- 每段最多留 12 个词（声母段能配的词很多，上文推荐在整句之间挑），字母位置上做宽 16 的 beam，
  最多 6 个词；至少两个词（一个词覆盖全部输入就是词典候选本身）；只差最后一个单字的状态是单个声母的
  同音字（我们将+的、我们将+到、我们将+大…），同一个前缀只留两个，给其他读法（我们+觉得）留位置；
- 按分数输出至多 12 句（`kMaxTypedSpanSentences`，与最好的一句相差不超过 ln 100），和词典候选一起按分数排序。
  `rangwolaibsmoxing` → 让我来表示模型 / 让我来部署模型 …，`zhegemx` → 这个明显 / 这个梦想 / 这个模型 …，
  `nikanx` → 你看下 / 你看小 …；两个声母对应哪个词（`bs` 是 部署 还是 表示）只能靠词频和上文推荐，
  没有上文推荐时 `wssb` 仍是 卫生设备 在前。

**重复的短码**（`hhhh`、`nihh`）按每个字母一个字组出（`CompositionPathKind::kRepeatedShortCode`）：
字母读成哪个音节，看词典里它的叠词（三叠优先于两叠）谁最常见——h 是 哈（哈哈哈 9 万次，呵呵呵 100 次），
所以 `hhhhhhhhh` 是 哈哈哈哈哈哈哈哈哈，而不是单字更常见的 会。

### 1.5 示例：输入 `"sdf"`

```
1. 拼写图: s(35候选)×d(~20候选)×f(~10候选)
2. 枚举: 8050 条路径 (按信度排序)
   5634: shui:dian:fei  (信度之和最高的一批排在前面)
3. 过滤: has_prefix 筛掉不存在的三字词
4. 查找+排序:
   [0] 士大夫  124450  (来自 shi:da:fu)
   [1] 斯蒂芬  117510  (来自 si:di:fen)
   [2] 史蒂夫  117465  (来自 shi:di:fu)
   [3] 水电费  117200  (来自 shui:dian:fei)
   ...
```

系统词典在构建期已剥离纯符号与 emoji（见 [词典系统设计](dictionary.md)），默认排序只处理文字与混合文本候选；
符号候选统一由 `/` 符号输入提供，不参与这些排序。

### 1.6 打错的拼音（issue #64）

内置，设置程序里没有开关（`engine/include/cxxime/pinyin_typo.h`、`engine/src/pinyin_typo.cc`）；第 2 步的门是配置文件里的
`engine.typo_composer_weight`。分两步：第 1 步纠读不通的输入，
第 2 步纠读得通、但改一处读起来好得多的输入。两步用同一个函数列改法（`PinyinTranslator::typo_edits`）。

**改法**（只改一处，第一个字母不改）：

| 改法 | 例 | 标出的键 |
|---|---|---|
| 对调一个音节里相邻的两个字母 | `yinwie` → yinwei | 两个键 |
| 换成同一行（QWERTY）左右相邻的键 | `yinweo` → yinwei | 那个键 |
| 多打：删掉一个重复的键，或和前后键同一行相邻的键 | `wozaaijia` → wozaijia | 那个键 |
| 漏打：在两个字母之间补一个字母 | `wozajia` → wozaijia | 空位前面那个键 |

改后要能切成整音节：只查改动附近（改动前最多一个音节到改动后第一个切点），没打完的音节只能在改动之后。
拼写表里读成单个字母的读法（a、e、o 除外）不算音节，也不算声母：那是字母词的字母（1.7 节，U盘 的 u，F盘 的 f）。纠错候选也要把它的字母读成整音节
（最后一个音节可以没打完，`TypedReadingMatcher`（reading_match.h）的 `still_typing`）：改法是按整音节找的，翻译出来的候选
却可能按简拼读，这种不要（`feiexia` 补 l 成 feliexia，曾读成 f(en):e:lie:xia 的“份额裂罅”）。
排序（两步共用）：增益大的先（第 1 步没有增益），改后音节少的先，键数和打的一样的（换键、对调，最常见）先于漏打、多打，
离锚点近的先（第 1 步是卡住处，第 2 步是输入末尾），最后是改后窗口分高的先。

**窗口分**：改动碰到的音节，左右各多一个（`kTypoContextSyllables`）。分数取组句器最好句子的分，和盖住整段的最常用系统词
（`composed_word_score`）里大的，同 LayaRerank 的规则（`composed_reading_score`）。窗口分按字母记住，下一个键不重算；
每个键最多新算 `kTypoNewWindows`（64）个窗口，离末尾近的先算。

#### 第 1 步：读不通

- **什么时候纠**：只在全拼。输入至少 4 个字母，切不成整音节（最后一个音节可以没打完，如 `yinwe`），也读不成简拼或混拼，
  也不是英文单词或单词的开头。辅助码状态、双拼都不纠。
- **怎么纠**：在卡住的位置或之后改一处（上表四种）。最多 `kTypoMaxReadings`（2）条读法
  （`yinweo`：yin:wei 和 yin:wo）。
- **怎么排**：纠错候选只加，不替换原样的候选。原样的第一个整句候选在前，纠错读法的整句紧跟其后，纠错的部分候选排在原样的
  部分候选之后（`PinyinTranslator::typo_translate`，后页池同样处理）；同一文字、同样多的键的候选只留一个。上文推荐里纠错候选的分数减
  `kTypoChoiceWeight`（2.3，约 ln 10），续写头不为纠错读法写句子。
- **学习**：候选记的是改对后的字母（`yinweo` 选 因为，学到的是 yinwei）；改过的键在
  `TextSelectionAction::corrected_keys`。
- **显示**：高亮的是纠错候选时，它改读的那几个键在预编辑里淡色标出（像青简那样），高亮移开就恢复。
  引擎把这几个键换成显示串里的一段字节区间（`CompositionPresentation::corrected_start_bytes/end_bytes`），
  经 IPCResponse / UiPresentationSnapshot 末尾追加的 `corrected_preedit_start_bytes/end_bytes` 传给两个显示面：
  - 程序里的组合串（TSF）：一个显示属性，字用 `COLOR_GRAYTEXT` 的灰色（`TF_CT_COLORREF`；Chromium 系只认这种），
    下划线不变。TSF 没有删除线，所以这里只变灰；不认字色的程序照旧只有点状下划线。
  - 候选窗的拼音行：`PreeditRunKind::Corrected`，主题的拼音颜色取一半透明度，再加删除线（高对比度下只剩删除线）。
  - 候选后面不附原串；回车照旧上屏打的字母。区间不合法时只丢掉这个标记，响应照常。

#### 第 2 步：读得通，改一处好得多

- **什么时候纠**：只在全拼、第一页（不在后页池、不在辅码状态），原样列表不空。条件同第 1 步（至少 4 个字母，不是英文单词
  或开头），但输入能切成整音节。
- **门**：改后窗口分 − 同一批键原样的窗口分 > `engine.typo_composer_weight`（配置文件，默认 18，维护者 2026-12-11 定，
  0–100，越大纠得越少；默认值在 `reading_penalty.h` 的 `kTypoComposerWeight`；`laya_smoke` 用
  `LAYA_SMOKE_ENGINE_EXTRA='"typo_composer_weight": <值>'` 换）。原样窗口读不成整音节的不纠。原样窗口要按输入自己的读法切：
  它的末尾必须是输入音节最少的读法里的一个切点，不能切在一个打出的音节中间（`jituan` 在末尾 n 前补一个 n 成 jituann，
  曾拿 集团 去比 ji:tu:a，第 2 位出了“集团内部”；`shierdian` 对调 i、a 曾拿 dai 比 dia，出了“十二带你”）。
- **怎么放**：最好的一处改动翻译一次，取它的第一个整句候选，作为固定位置候选放到第 2 位（第 7 节，优先级最低）。
  它永远不是第一个：第 1 位总是原样排序的第一个；第 2 位被快捷短语、英文单词或英文句子占了就往后放；原样列表里已经有
  同样的文字就不加；原样列表空了也不加。原样列表本身不变。
- **学习和显示**：同第 1 步（学改对后的字母，改过的键淡色标出）。
- **不再纠**：显示着纠错时把字母原样上屏（回车、Shift、临时英文等），记下这串字母（`Context` 记着最后一个显示过纠错的输入），
  同样的输入以后不再纠（长一点或短一点的照纠）。上屏后紧接着按退格就撤回。存在 `learning_typo.txt`（每行 `s <字母>`，
  最多 2048 行，旧的先丢），和学习偏好一起保存、导出、导入、清除（`typo_suppressions.h`）。

### 1.7 字母词（U盘、B站、卡拉OK）

词表 `data/pinyin_letter_words.tsv`（来自 rime-ice `others/cn_en.txt`，见 `data/README.md`）在打包时加进拼音词典。
字母词里每个英文字母是一个单独的单位，名字是它的小写（U盘 = `u:pan`，卡拉OK = `ka:la:o:k`）；a、e、o 本来就是音节，
不算字母（`engine/include/cxxime/letter_units.h`，Python 一侧 `data/tools/letter_units.py`，两边一致）。

**唯一规则**：字母词只在输入把它**完整打出来**时出现——每个字母打了它自己的键，每个汉字音节打成整音节
（用户开了的模糊音也算），不多不少。简拼（`wssb` 不出 维生素B）、补全和更长的词（`u`、`up`、`us`、`hi`、`tv` 不出
U盘、USB接口、换IP、TV版）、最后一个音节还没打完（`upa`）、纠错后的读法（`wi`、`zivl`）都不出。字母在别处不是读法：
不当声母，不进纠错，也不进句子，除非是一个打全的字母词的一部分（`woyongupan` 的 我用U盘）。普通词的最后一个音节可以没打完，
字母词不行：这样 `u`、`up`、`us`、`upa` 保持原来的候选，规则也只有一条。规则写在 `letter_units.h`，执行的地方：

- **切分**（`Syllabifier::segment`）：带字母的读法每个单位都打全了（`spelling_types_unit_in_full`），
  字母不和声母、补全混在一条读法里（`wssb` 不读成 w:s:s + 字母 b，`hi` 不读成 h + 字母 i）。带字母的读法读到
  最远处；字母读得比音节远时，不带字母的读法也留着，停在它们自己停的地方（`usb` 不读成 US）。
- **字母只在字母词里**（`keep_letter_word_readings`，`pinyin_path_filter.h`，每次切分后查词典前调用）：
  一条读法里的每个字母都要落在一段是字母词的音节里（`wo:yong:u:pan` 的 U盘、`t:v:ban` 的 TV版），
  这样的读法留下，比它短的读法去掉（`tvban` 出 TV版，不出 他）；别的带字母的读法都去掉，输入和以前字母
  没有读法时一样读（`leu` 了、`doi` 都、`zhuhi` 祝贺 珠海、`wi` 我、`gi` 个、`tv` 他）。
- **查词典**（`Dict::lookup_by_ids`）：字母词只按音节完全相同查到，不当更长的词。
- **按键索引**：Top-N（`build_pinyin_topn.py`）、我的词表（`ExtensionLexicon`）、学过的词（`UserLexicon`）
  都只在字母词的完整键下列它，不在简拼键、前缀键下。
- **纠错**（`pinyin_typo.cc`）：字母不是读法（不当整音节，也不当声母），纠错的结果也不出字母词。
  整串正好是一个打全的字母词时不纠错（`upan`）。

其他：

- **排序**：字母的拼写只有它自己的键，类型是缩写、信度 ln 0.5（`generate_pinyin_spellings.py`，双拼由
  `shuangpin_compiler.cc` 加，编译器版本 2）。打全的读法之间，字母按一个声母打分：`bzhan` 的 B站 和 本站、备战 按词频比；
  `kge` 原来的句子（开个、看个）都还在，K歌 在后面。“输入整串都被打全了吗”（`input_covered_in_full`）不算字母词，
  所以 `kge` 照样组句。
- **只靠字母读的输入是第一**：u、i、v 没有别的读法，`upan` 第一是 U盘，`ipdizhi` 第一是 IP地址。
- **句子**：全拼的整拼路径不收字母（否则带字母的读法会挤掉原来的整句），带字母的句子由按段组句（`compose_typed_spans`）
  给出：`woyongupan` 第一是 我用U盘。双拼的整拼路径（`is_complete_normal_path`）也不收字母：字母只占一个键，
  会把后面的两键配对整个错开一位，读出用户没打的句子（小鹤 `djiuggc` 的 D级升高、`deybytkbchj` 的 的音乐K宝汉）。
- **双拼 + 简拼桥**：双拼里带字母的句子只由桥给出。一个单独的键在桥里先读成它代表的声母，再读成它自己的字母
  （小鹤 `u` 先是 sh，再是 U盘 的 u；`shuangpin_bridge_readings`）。所以字母只站在单独一个键的位置上（单独的键最少的
  切法，不拆开一对键），而且同样的键读成声母的句子在前，带字母的读法只占声母读法剩下的名额：`guuiupj` 第一是 股市收盘，股市U盘 在后面；`woysupj`
  读成声母没有句子，第一是 我用U盘。键本身就是声母时（`b`：B站）桥的读法本来就一样。方案自己读出整串是一个
  打全的字母词时（小鹤 `upj` 的 U盘、`bvj` 的 B站），和“每个键都成对”一样，方案自己的候选在前
  （`bridge_translate`），这个词留在第一页；方案自己不组带字母的句子。
- **英文单词**：第 7 节“输入是完整拼音时英文单词在第 2 位”：`upan` 是 U盘 第一、英文（有的话）第二；`up`、`us`、`it`
  没有字母词，英文词仍在第 1 位。中英混输（`english_sentence_lane.cc`）不把字母当整音节，也不当声母。
- **U / V 模式**：输入整串正好是字母词的打全读法时，字母词排最前，英文单词紧跟其后，然后才是 U 模式自己的结果
  （`Engine::uv_mode_entries`，最多 3 个，见 [U 模式和 V 模式](uv-mode.md)）。
- **模型**：字母在 Laya 的槽里是 `{'l', 字母}`；一个拉丁字母的分数取这个槽最好的字的分，槽写不出字时为 0
  （`laya/model_sentences.cpp` 的 `latin_letter_ln_p`）。
- **限制**：权重正好 100（语料里没有）的约 120 个词不进 Top-N，按段组句找不到它们（句子里的 我去V站）；单独打 `vzhan`
  照样能出。开了 `exact_pinyin_first` 时，`bzhan` 的 B站 会被当成打全的词排第一（这个选项默认关）。

## 2. 默认排序：五笔

五笔编码固定 1–4 码，无歧义切分，因此不走拼写图/路径枚举，直接以码查询：

```
WubiTranslator → Dict::lookup → WubiPrefixIndex::find(packed_code 二分)
               → 预排序 postings → 偏好/手动固定 → 去重 → 快照缓存 → 分页
```

1. **前缀索引定位**：`Dict::lookup(code)` 对 `wubi86.dict.idx`（CXWIDX v1）的 `packed_code` 做二分查找（O(log P)），
   定位到该编码前缀的 posting 区间。
2. **预排序 postings**：postings 是 `dict.bin` 词条索引数组，构建期已按 **精确匹配 → 码长升序 → 词频降序 → 码序 →
   文本长度 → 文本字典序** 排序并按文本去重。运行时线性读取（O(K)）即可得到默认顺序，不做实时评分。
3. **构建期审计**：五笔默认排序由 `wubi_ranking.py` 约束（如三码补全提升预算、前 10 候选集合不变、频率不倒退等），
   完整规则见 [五笔候选质量排序](wubi-candidate-ranking.md)。例如 `qdr` 的预排序 postings 里“然后”（词频高）
   被审计提升为首选，排在罕见的精确字“厃”之前。

`WubiTranslator::translate()` 使用快照缓存避免重复查询，快照同样跟踪偏好、手动固定和禁用词的版本。

## 3. 用户词

用户词典通过多路索引（exact / prefix / abbr / mixed）查询，与系统词典结果合并（拼音与五笔共用同一套用户词机制）：

| 查询方法 | 触发条件 | 使用的索引 |
|----------|---------|------|
| `UserLexicon::lookup_exact()` | `lookup_by_syllables()` 精确匹配 | `exact_index_` |
| `UserLexicon::lookup_prefix()` | `lookup()` 前缀匹配 | `prefix_index_`（前缀长度 ≤ 6）或 `code_sorted` 二分（前缀更长） |
| `UserLexicon::lookup_indexed()` | 短输入快速路径 | exact → prefix → abbr → mixed 四路桶 |

`lookup_prefix()` 根据 key 长度走不同的索引路径，两路都在收集后按 `score_match()` 评分降序排列，再根据
`max_user_scan` 截断：key 长度 ≤ 6 时通过 `prefix_index_` 哈希桶定位；更长时对 `code_sorted`（按 code 字典序排序的
`EntryId` 数组）做 `lower_bound` 二分定位，线性扫描前缀匹配条目。

用户词评分（`score_match()`，`engine/src/user_lexicon_query.cc`）按匹配类型分档：

```cpp
// 基础分（按匹配类型）
kExactBase     = 200000000   // 完全匹配（key == code）
kPatternBase   = 120000000   // 缩写/混合匹配
kNearPrefixBase = 800000     // 前缀：key_len + 1 >= code_len
kMidPrefixBase  = 160000     // 前缀：key_len * 2 >= code_len
kWeakPrefixBase = 4000       // 前缀：其余情况，含 key_len <= 2

// 频率加成（bounded）
bounded_frequency = clamp(frequency, 1, 50000)

// 近期使用加成
recent_bonus = (current_sequence - entry_sequence <= 1000)
             ? 1000 - delta
             : 0

// 最终分
score = base + bounded_frequency + recent_bonus
```

| 档位 | 条件 | 行为 |
|------|------|------|
| `kPinyin` | 拼音模式（默认） | 完整分档：exact → pattern → nearPrefix → midPrefix → weakPrefix |
| `kWubi` | 五笔模式 | 前缀匹配一律 `kWeakPrefixBase`（4000），避免用户词干扰五笔码长精确匹配 |

档位由 `Dict` 在初始化时通过 `UserLexicon::set_scoring_profile()` 设置（`engine/src/dict.cc`）。用户词候选以
`candidate.origin = kUser` 标识，评分远高于系统词典前缀匹配，保证用户选过的词优先于系统未选过的同码词。
用户词查询遵守 `QueryBudget::max_user_scan`（默认 256）；`user_scan_count` 只反映命中 bucket 或二分范围内的实际
检查次数，不随用户词总量增长。

## 4. 学习偏好与手动固定

默认排序结果合并后，各翻译器按同一顺序处理：

```text
默认排序结果
  → apply_candidate_preferences()   （学习偏好，仅候选学习启用时）
  → sort_candidates_by_score()       （按最终分数降序）
  → apply_manual_candidate_order()   （手动固定，固定项前置）
```

- **拼音**（`pinyin_translator.cc`）：`lookup_indexed_fast()`（短输入快速路径）与标准管道各自生成默认排序结果后都走这三步。
- **五笔**（`wubi_translator.cc`）：`lookup_candidates()` 从 `Dict::lookup()` 取得结果后按相同顺序处理，再按 text 去重并标记 `source = kWubi`。

### 4.1 学习偏好

启用候选学习（`engine.candidate_learning`）后，用户选中的候选会记录为偏好，做法参照 Rime 的用户词典
（`engine/src/candidate_preference.cc`）：

- 每次上屏给该词记一次，并让它的权重（dee）加 1；所有词的权重每 200 次上屏衰减为 1/e（librime `algo::formula_d`）。
- **只选过一次**：只在本组内加分（`kLearnedBoost`，约词频 ×20）；权重衰减到 `kTentativeExpiry`（0.35）以下时遗忘，
  约 210 次其他上屏之后。
- **选过两次以上**：置顶在词典词之前，分数 `kPreferenceBaseScore (210000000) + 10000 + min(权重, 20000) × 1000`，
  权重高的在前；长期不用、权重衰减到 `kPinFloor` 以下时退回组内加分。
- 五笔没有词频可以在组内加，选过一次就置顶。
- 学习按音节而不是按打出来的字母生效：在 `xianzai` 下学过的 现在，打 `xz`、`xianz` 时同样命中（打全的排在只打
  声母的前面，简拼的可信度计入分数）。双拼两键打全的音节不算没打完：学过的 先 不出现在 `xi` 下（双拼的读音闸门，
  见“按输入方式分开的部分”）。
- 上屏后紧接着按 Backspace 撤销这次学习；单条学习记录可在设置的词库管理里删除。
- 只影响排序，不进入查询索引，不写入用户词库；符号（`kSymbol`）候选不记录；逐段选出来或由组句上屏的拼音整句作为
  一条整句记在同一份偏好里，规则相同，置顶后和词按权重排。
- 学习偏好由服务端统一保存，`CandidatePreference::version()` 用于设置页与查询缓存的新鲜度判断。

详见 [用户词库与候选偏好](user-dictionary.md#候选偏好)。

### 4.2 手动固定

用户可对某个输入编码固定最多 16 个候选（`MANUAL_CANDIDATE_ORDER_MAX_ENTRIES = 16`），顺序完全由用户指定。
固定项按用户指定顺序插入候选列表头部，候选带 `pinned` 标记；未固定的候选保持原有相对顺序。

```cpp
// shared/include/cxxime/user_dict.h
struct ManualCandidateOrderEntry {
    std::string text;       // 候选文本
    std::string code;       // 候选编码
    std::string syllables;  // 冒号分隔音节（拼音），五笔可空串
};
```

- 以输入编码为键，每编码最多 16 条，全局最多 100,000 条（`kMaxEntries`）。
- 加载/保存时校验：文本、编码、音节格式合法；编码长度不超过该模式上限（拼音 64、五笔 4）；同一编码内不允许重复身份。
- 固定项在被系统词隐藏过滤、词典重载后仍按身份解析；无法解析的固定项被跳过。
- `version()` 为序列化内容的哈希（`version_token(serialize(...))`），任何修改都会使版本变化，用于设置页与 IPC 的并发控制。

**设置界面**：CxxIME 的设置程序在「词库管理」里提供候选排序编辑（固定置顶、上移下移、恢复默认等）。知意输入法的
设置程序只保留自学习开关与“清除学习记录”，没有这个页面；手动固定的数据格式、引擎逻辑与下面的 IPC 接口仍然保留，
`%USERPROFILE%\zhiyi\candidate_order_*.tsv` 中的固定项照常生效。

**IPC**：`lexicon_control.h` 为手动固定提供三个操作（`LexiconOperation`）：

| 操作 | 语义 |
|------|------|
| `kQueryCandidateOrder` | 查询某编码的候选列表 + 当前固定项 + 版本号 |
| `kSetCandidateOrder` | 写入固定项（携带 `expected_version`，乐观并发控制） |
| `kClearCandidateOrder` | 清空某编码的固定项（携带 `expected_version`） |

查询结果 `CandidateOrderQueryResult` 含 `input_code`、`version`、`has_more`、候选列表 `entries`（带 `reason` /
`available`，`available` 表示该候选是否仍可从词典解析）与当前固定项 `manual_entries`。

### 4.3 候选身份

手动固定与学习偏好都使用完整候选身份 `{text, code, syllables}` 而非仅文本：

- 同一文本可能对应多个编码（拼音 `srf` / `shurufa`，五笔重码），固定其一不应影响另一个；
- 拼音下同一文本可能存在不同音节切分，Top-N v3 保存规范音节正是为了提供一致的候选身份；
- 设置界面按身份展示排序原因，避免"同文词"互相覆盖。

### 4.4 持久化文件

文件位于 `%USERPROFILE%\zhiyi\`：

| 文件 | 内容 |
|------|------|
| `candidate_order_pinyin.tsv` / `candidate_order_wubi.tsv` | 手动固定 |
| `learning_pinyin.tsv` / `learning_wubi.tsv` | 学习偏好 |
| `user_pinyin.tsv` / `user_wubi.tsv` | 用户词库（影响候选集合，不改变系统词排序） |
| `disabled_pinyin.tsv` / `disabled_wubi.tsv` | 系统词隐藏列表（过滤，不改变排序） |
| `learning_typo.txt` | 原样上屏过、不再纠错的输入（1.6 节） |
| `pinyin.topn.bin` / `wubi86.dict.idx` | 随包默认排序（构建期生成，在安装目录） |

手动固定文件格式（`# cxxime-candidate-order format=1` 头 + 每行 5 列 TSV，`position` 从 1 开始）：

```text
# cxxime-candidate-order format=1
input_code<TAB>text<TAB>candidate_code<TAB>syllables<TAB>position
```

## 5. 全拼长词提前

拼出整个输入、但音节比第一个候选的字数多的词（`xian` 的 西安、`tian` 的 提案、`jie` 的 饥饿、`qie` 的 企鹅），
按词频会排在单音节读法的所有常用字之后（西安 曾在第 25 位）。和雾凇的 `long_word_filter` 一样，其中最常用的两个
放到第 4 位，留在第一页，上文推荐看得到它们、也可以再挪动（`promote_long_words`）：

- 只限全拼、打全的词（没有声母、没有模糊音），词频高于词典下限，输入不超过 12 个字母；
- 在排序之后、手动固定之后做：快速路径和标准管道一样，先手动固定的词，再长词；手动固定的词多于 3 个时放在它们之后。

## 6. 上文推荐

只作用于拼音和五笔的第一页。`engine.cc` 的 `translate_composition` 里，模型、插件和同音组句按以下顺序处理。

| 顺序 | 谁 | 什么时候跑 | 代码 |
|---|---|---|---|
| 1 | 内置模型选词（也给整句打分） | 选词：`laya.rank` 开且没有选选词插件；整句：`laya.compose` 开且没有选组句插件（1.9.1 以前两者都看 `laya.enable`） | `LayaRerank::apply` |
| 2 | 内置组句：续写头自己的整句放到首位 | 开启内置组句且续写头可用 | `promote_model_sentence` |
| 3 | 组句插件 | `laya.compose` 开，选了组句插件，插件可用，不是隐私输入框，拼音 | `Engine::compose_with_plugin` |
| 4 | 同音整句后移（同读音 3 句、共 `engine.shown_sentences` 句；全拼最后一个音节没打完或长输入时 1–2 句，#89） | 普通输入。辅助码输入改在第 5 步后过滤，再分组 | `move_extra_sentences_back` |
| 5 | 选词插件 | `laya.rank` 开，选了选词插件，插件可用，不是隐私输入框 | `Engine::rank_with_plugin` |

谁在服务哪个场景只有一个函数判断：`Engine::stage_active`（`plugin` 参数分内置模型和插件）。
“只让拼全的词排第一”（issue #34，`laya.exact_pinyin_first`；双拼两键也用）由 `Engine::exact_spelling`
做成一个判断函数，模型和插件共用这个判断（`TypedReadingMatcher`，打的撇号是音节边界：`xi'an` 只算 西安，不算 先）。

### 第一页的处理细节

1. **取候选**：启用模型或插件时，第一页先取 `laya_candidate_count()` 个候选（`laya.max_candidates`，0 即每页候选数的 2 倍）。
2. **只比覆盖整个输入的候选**：其中拼出全部输入的候选参与比较（显示 / 西安市、今天 / 今天是），只覆盖一部分输入的
   （`piaol` 的 飘）留在原位；**手动固定的词不参与，也不动**。可比较的候选少于 `laya.min_candidates`（2）时不调整。
   第一个可比较的候选前面有只覆盖一部分输入的候选时，内置模型也不调整、不标星：挑中的词到不了它该在的位置（第一位，或下面
   设的第二位）。前面只有手动固定的词时照常；之后才插进来的快捷短语、日期、英文词把它往后挤也照常；插件不受影响。
3. **打分**：模型按光标前的文字（最多“模型”页“选词”一行的“上文”字数，`context.rank`，默认 128 字，内置模型最多读 512 字）和所打拼音给这些候选打分，再加上：
   - 原来顺序的先验（`laya.rank_prior_weight`，中文默认 0）；
   - 词语 n-gram 的 ln P(候选 | 前文)（`laya.ngram_weight`）；有 n-gram 时光标前没有文字也照常推荐（`laya.ngram_without_context`）；
   - 候选是组出的长句（至少 `laya.sentence_min_chars` 个字）时，组句器的分数（`laya.sentence_score_weight`）。
   五笔候选不带拼音，也不用 n-gram。
   繁體的码表里只有内置的速成（`table:quick3`）用内置模型（`Engine::stage_active`）：模型读到打的编码（`LayaTyped::text`，训练时就是
   这样给的），不用 n-gram，只在编码和打的完全一样的单字里挑（`LayaApplyOptions::spells_exactly`），这样的字不到两个时不调整、
   不标星。倉頡、行列、五笔 86（繁體）和导入的繁體码表保持码表的顺序；选了选词插件时仍由插件排。
4. **放到首位**：分数最高的候选挪到可比较候选的第一个位置（即手动固定的词之后），标上推荐（星标）；其余候选保持原顺序。
   勾选 `laya.exact_pinyin_first`（默认不勾，issue #34）时，候选里有每个音节都打全的词，就只在这些词里挑。
   不勾时是软规则：候选里有打全的词，没打全的词（`guoji` 的 国家）减 `laya.unfinished_penalty`（ln）再比，要上文明显更支持才排
   第一；没有打全的词、那个词是学过的、或者是双拼按声母读出来的（小鹤 `hhhh` 的 哈哈哈哈，这四个键也读得成 行行），不减。因为减分
   没当上推荐的词紧跟在推荐的词后面，不会掉出第一页。只管内置模型，不管选词插件。硬性只让打全的排第一会伤到最后一个音节没打完就选词
   的人，所以默认不用。
   **放第几位**（“常规”页“推荐的词放在”，`laya.promote_position`，issue #95，只管选词，不管整句和联想）：设成第二位时，
   挑中的词（M）和引擎原来的第一个候选（E，按词库、词频和学习记录排的）不同时，E 留在第一位（空格仍打出它），M 放在紧跟其后
   的第二位、照样标星，原来的第二位及以后各往后挪一位、顺序不变；M 就是 E 时仍在第一位。挑中的是整句时照常放首位。
   勾了 `exact_pinyin_first` 时先照旧挑 M；E 拼得不全而 M 拼全了，E 不能留在首位，M 照常放第一。
   内置模型（`LayaRerank::apply`）和选词插件（`put_plugin_pick_first`）用同一个函数 `place_word_pick`（`model_provider.cc`）。
   英文单词补全不受影响：那里第一位总是所打的字母本身，推荐的词本来就在它后面。
5. **长拼音的整句**：续写头自己写出的句子（`laya.model_sentences`）在明显好过首选时放到首位（`promote_model_sentence`），
   同样在手动固定的词之后。
6. **组句插件和同音整句**。组句插件排完后，按完整音节序列分组，长短句都适用。每种读音最多把前三句放在分段词前，**自动组句最多 5 个排在前面**。学过或手动固定的整句不因同音后移，也不占这五个名额。例如 `xianhenre` 的“先很热”和“现很热”同音，“西安很热”按另一种切分单独计数。没有模型时也会多取分段词来填补空位。
7. **选词插件和辅助码**。选词插件处理词的顺序。使用辅助码时，在这一步之后过滤不匹配的模型或插件结果，命中区和未命中区分别按读音排序。辅助码页只列完整候选，优先展示每种读音的前三句。有空位时继续用命中的同音句填充，所有命中项都排在未命中项之前。
8. **截回一页**。超出一页的候选保存在 `TranslationResult::set_aside`，翻页时仍可选择。

不是“照原样读”的候选要扣分，所有扣分的数字都在 `engine/include/cxxime/reading_penalty.h` 一个文件里：
模糊音（组句、选词、解码器句子、词条各一个权重）和打错的拼音（选词一个权重）。

插件：先看插件有没有给过这个输入的答案；没有就把问题留给后台（`take_plugin_rank_work` / `take_plugin_compose_work`），
等答案时沿用上一次的顺序。选词插件和组句插件各有一个 `PluginPageMemory`，记着要问的问题和上一次显示的顺序。
插件的顺序只有一个函数算（`plugin_rank.cc` 的 `order_plugin_scores`）；选词插件的首选就是这个顺序的第一个（要有分数）。

后面几页不再推荐，见第 8 节。

## 7. 固定位置的候选

固定位置的候选在上面所有排序之后放进去（`engine/src/candidate_placement.h`），模型看不到也挪不动它们。只在第一页放；
被挤出第一页的普通候选在后页出现（翻页池里有它们）。

| 来源 | 位置 | 优先级 |
|---|---|---|
| 快捷短语（[快捷短语](custom-phrases.md)） | 文件里写的位置（1–9） | 最高 |
| 内置日期时间（拼音读作日期 / 时间 / 星期；全拼、双拼，五笔没有） | 第 2 位起 | 次之 |
| 中文输入里的英文单词（打全的词典词，或英文模式学会的词，如 `wokao`；`english.position_in_pinyin`，默认第 2 位；输入不是完整拼音时第 1 位；带字母的候选只有打全时才算完整拼音，1.7 节） | 第 2 位 | 再次 |
| 中英混输的英文句子（`english.mixed_in_sentence`，默认关；`engine/src/english_sentence_lane.h`） | 第 1 位、第 2 位或下一页（见下） | 再次 |
| 读得通的打错拼音（issue #64 第 2 步，1.6 节） | 第 2 位，永远在原样第一个候选之后（`yields_to_ranked`） | 最低 |

规则：

1. 普通候选里和置位候选文字相同的去掉（只出现一次）；两个置位候选文字相同时留优先级高的。打错拼音的纠错反过来：普通候选
   里有它的文字就不放它；普通候选空了也不放。
2. 按优先级依次放：放到它的位置，被占了就往后找第一个空位；位置超过末尾就放在最后。
3. emoji 和符号（“跟随候选”）在置位之前插到它的词后面（`Engine::add_emoji_candidates`，`engine.emoji_candidates`），
   不会挤占置位候选的位置：有符号或 emoji 的拼音词（`symbols.json` 的 `symbol_words` 和 `emoji_words`，符号在前，
   `SymbolTable::emoji_for` 合并去重）后面紧跟它们。规则（#59，2026-12-08）：每个词不限个数；每页最多
   `page_size / 2` 个（7 个一页时 3 个）；这一页放不下的接到下一页开头（下一页同样最多这么多，之后才是词），按顺序，
   同一文字只出现一次（已显示或列表里已有的文字不再跟），一个也不丢；后面没有词了，剩下的占满后面几页（中间不出短页）。
   第 1 页的第一个候选总是文字；F1 辅码的命中块里不插，块里词的符号排在尾部开头。它们与跟着的词消耗同样的拼音，来源是符号，
   选了不记学习。第 2 页起由翻页序列排（`later_pages.h` 的 `lay_out_followers`，`Engine::lay_out_paging_followers`）：
   翻页池里没有它们，序列建好后按页（从第 2 页开头算）重新排一次，前面几页没显示完的先放；所以上翻、下翻看到的页相同。
4. 最后截到一页；被挤出去的普通候选出现在下一页。
5. 中英混输（F2）：英文句子来自单独的一条“英文通道”（不经过模型和插件，用不带模型的组句分数），只放一个到第 1 页：
   比不带英文的最好读法分数高出 0.5 以上时第 1 位（没有这种读法时也是第 1 位）；正在打一个音节（没有完整的拼音读法）
   时要高出 ln 1000，且不能以 2–4 个字母的英文词结尾，否则第 2 位；低得不多（ln 1000 以内）时第 2 位；再低就放到
   下一页开头。“不带英文的最好读法”里的词也可以把音节打成声母（简拼，如 daxde 的 x 读作“学”），每个声母扣 10
   （ln），一个词最多 4 个音节；整个输入正好两个字母、读成单独一个英文词（没有中文）时最多第 2 位（2026-12-08 用户
   决定）。整个输入正好是一个英文单词、
   上面那行英文单词已经给出时，第 1 页只有那个词。和别的候选文字相同时英文句子让位。被它挤出第 1 页的候选和其余英文句子
   （以及句子开头的英文词，单独一个候选）放在下一页开头（`TranslationResult::set_aside`）。F1 辅码状态里不加。

拼音第一页什么都没查到（既不是拼音也不是英文单词）时，给出所打的字母本身。

五笔四码唯一的字会自动上屏；这个码另有快捷短语时，页上是两个候选（字和短语），不自动上屏
（`wubi_input_policy.cc` 的 `should_auto_commit`）。这是有意的：短语是用户给这个码定的，自动上屏就再也选不到它
（2026-12-12 决定）。短语的编码是这个码加聚拢键（`abcd/`，#97）时也不自动上屏。

编码以聚拢键结尾的快捷短语（[快捷短语](custom-phrases.md#以聚拢键结尾的编码)）按下聚拢键才出：排在整页最前，后面是符合辅码的字
（`lead_with_gathered_phrases`）；辅码聚拢不适用时只有短语。

双拼直接辅助码（#93、#96，[辅助码](aux-code.md#双拼直接辅助码)，默认关）的辅码读法在整页排好以后才放进去
（`Engine::translate_direct_aux`）：普通读法的首选永远不变，辅码读法的候选紧跟在它后面（第 2、3 位，最多
`advanced.aux_direct_slots` 个），和首选文字相同的不放，后面文字相同的普通候选去掉。只开“直接辅助码”时，辅码字母是单数键的
最后一个字母；再开“句中直接辅助码”时，句中音节后面的一个字母（最多 25 键）或两个音节后面各一个字母（最多 16 键）也这样读：
各种读法的候选放在一起，固定的词在前，其余按组句器分数排，再由模型一次比较排在前面的那些（到了
`advanced.aux_direct_budget_ms` 就中止模型，按组句器分数的顺序）；字母在句中的读法不出含生僻字的候选（自己的词除外）。

## 8. 分页与缓存

有序候选列表按 `page_size` 切分返回（`CandidatePage{page_index, page_offset, page_size, total_count, highlighted}`），
高亮项固定为当前页第一个候选。分页不改变排序，只负责切片与展示。

### 后页（翻页池，issue #57）

第一页之外的页不重新查第一页（`engine/src/later_pages.h` 开头有完整设计）：

- 第一次往后翻时建一个序列：先放第一页没显示的候选（`set_aside`），再放翻页池（翻译器按固定顺序给出的全部候选，
  不经过模型和插件）；每个候选只出现一次。顺序是：整句、部分、其余、后置的扩展词、生僻字（`order_later_pages`）。
  整输入候选在部分之前的有 10 个，一个打全的音节是全部（见 [1.4](#14-查词与打分lookup_by_ids--sort)）。
  长拼音按光标位置另排（`arrange_later_pages`）。辅码状态：命中块在前，其余在后。
- 第 k 页就是序列里的一段；往回翻看到的页和原来一样。
- 序列建好时记下它是为什么建的：`PagingKey`（输入、修订号、第一页的内容、长拼音、辅码状态），用 `==` 比较；
  不一样就重建。
- 横排按 ↓ 展开的候选面板（issue #69）每行就是这个序列里的一页：它只读序列（`Engine::peek_candidates`，一次最多 50 个，
  即可见的 5 行），不改已经翻过的页和去重的记录；在面板里选中的候选按全局下标（页偏移）走正常的上屏和学习。
  第一页和模型排序不变；面板开着时，模型或插件晚到的结果不再替换第一页。只有每页都放满时“一行 = 一页”才严格成立：
  横排窗口在 max_width 下少放了几个（候选很长）时，翻页的起点会跟着变，格子仍按每页个数排。

### 查询页缓存

与短输入快速路径并行的缓存层，按「输入 + 页码 + 页大小」保存已计算出的候选页，`translate_page()` 开头先查此缓存，
未命中才进入快速路径或标准管道。标准管道返回页面前将结果存入 LRU 缓存，`candidate_offset` 也参与缓存键与命中判断：

```cpp
// pinyin_translator.cc — 返回前
if (!deadline_hit && !(trace && trace->deadline_exceeded))
    store_query_cache(pinyin, page_index, candidate_offset, page_size, versions, page);
```

| 属性 | 值 |
|------|-----|
| 触发条件 | 任意输入长度，只要输入与页参数命中已缓存条目 |
| 容量 | LRU 64 条（`kMaxQueryCacheEntries = 64`），`sequence` 递增序号实现淘汰 |
| 命中条件 | input + page_index + candidate_offset + page_size + 用户词/偏好（含整句）/手动排序/禁用词/模糊音偏好版本全匹配（`QueryCacheVersions`，用 `==` 比较） |
| 失效 | 任一相关版本变化后全部缓存自动失效 |
| 非缓存场景 | deadline 命中或 deadline_exceeded 时不写入缓存，避免缓存过期/不完整结果 |

`lookup_query_cache()` 命中时设置 `trace->cache_hit = true` 并清零 trace 计数字段（exact/prefix/user_scan = 0），
语义与短输入快速路径的 cache hit 一致。

### Candidate 结构

```cpp
// shared/include/cxxime/candidate.h（节选）
struct Candidate {
    std::string text;                          // 候选词文本
    std::string comment;                       // 注释（五笔编码、拼音等）
    int frequency = 0;                         // 评分/频率（降序排列依据）
    CandidateSource source = kPinyin;           // 词典来源：kPinyin / kWubi
    std::string code;                          // 码表编码（如 "shurufa"）
    std::string syllables;                     // 音节序列（如 "shu:ru:fa"）
    CandidateOrigin origin = kSystem;           // 候选来源：kSystem / kUser / kLearned / kCache / kComposed
    bool pinned = false;                       // 手动固定
    bool recommended = false;                  // 上文推荐挑中（星标）
};
```

| 字段 | 说明 |
|------|------|
| `code` | 紧凑码表编码，系统词来自 `syllable_ids → compact_syllable_code()`，用户词存 `user_entry.code` |
| `syllables` | 冒号分隔的音节字符串（如 `"shu:ru:fa"`），系统词从二进制词典字符串表读取，用户词存 `user_entry.syllables` |
| `origin` | `kSystem`（系统词典）、`kUser`（用户词库）、`kLearned`（候选偏好命中）、`kCache`（查询页缓存命中）、`kComposed`（组句） |
| `source` | `kPinyin`（拼音模式查询）、`kWubi`（五笔模式查询） |

### 性能

拼音用 `query_bench` 实测（2026-11-06，一台台式机上 11-04 构建的引擎和词典，查询页缓存为冷、开组句，每个输入 200 次，
`query_bench --data data --cache cold --input ...`）：

| 输入 | 走哪条路 | 中位数 | p95 |
|---------|--------|------|------|
| `n`（1 字符） | Top-N 快速路径 | 0.03 ms | 0.05 ms |
| `ni`（2 字符） | Top-N 快速路径 | 0.04 ms | 0.06 ms |
| `sdf`（3 字符缩写） | Top-N 快速路径 | 0.24 ms | 0.34 ms |
| `shui`（4 字符全拼） | Top-N 快速路径 | 0.24 ms | 0.37 ms |
| `nihaoshijie`（11 字符全拼） | 标准管道（路径封顶 256） | 1.2 ms | 2.0 ms |
| `woxiangshuruyiduanhenchangdepinyin`（34 字符） | 标准管道 + 组句 | 2.9 ms | 3.6 ms |
| 五笔 1–4 码 | 前缀索引二分 + 读 postings，O(log P + K) | < 0.1 ms（未随此次重测） | |

以上不含上文推荐的模型推理，也不含 IPC 与候选窗绘制。查询管道支持 deadline 超时和扫描预算截断，通过 `QueryBudget`
结构传递，详见 [查询预算与候选收集](query-control.md)。

## 9. 边界与交互

- **系统词隐藏**：手动固定解析出的候选若在隐藏列表且非用户词，会被过滤，即使被固定。
- **数量截断**：固定项前置后超出 `limit` 的部分被截断，不改变未固定候选的相对顺序。
- **词典更新**：固定项按身份解析，词典重载后同身份候选仍可被固定；无法解析的固定项不产生候选。
- **上文推荐与手动固定**：模型只在固定项之后挑，挑中的放在固定项之后。
- **Tab 锁定**（issue #96，`methods.<语言>.<拼音方法>.tab_key` 为 `"lock"`，默认 `"cycle"` 是选下一个候选）：
  Tab 把高亮的候选变成已选的一段（`CompositionState::lock`），留在输入串里不上屏；和选一部分候选走同一条路，但整串也可以。
  候选只管一部分拼音时只锁那一部分。锁定后没打新字母再按 Tab，最后一个字放回拼音（`release_last_character`，
  按 `ConvertedSegment::typed_ends` 切，句中的辅码跟着字走），每按一次多放一个；放回后换了高亮再按，锁定那个候选。
  Backspace 把整段放回，空格、标点、数字和失去焦点把锁定的内容上屏。
  锁定（或用空格、数字选了一部分）后又打了字母、这些字母没有候选时，空格不上屏也不清空，输入原样留着，和辅助码一个都不符合时一样；
  回车上屏已选的字加原样字母，退格接着改，Esc 清空。没有已选部分时也是这样（全拼打 `i` 再按空格，`i` 还在）。
  锁定后上屏学到的和直接选中一样；放回过字的那一段不再学。
  不知道每个字读到哪个键的候选（英文、表情等）锁定后只能用 Backspace 放回；快捷短语的候选不锁定。
- **格式演进**：Top-N v3（CXTOPN v3）为 0.4 磁盘基线，候选身份字段（text + syllables）禁止重排，未来只追加字段。

## 10. 测试

- `disabled_system_lexicon_test`：固定/偏好与系统词隐藏的交互；
- `dictionary_format_test`、`short_cache_test`：Top-N v3 身份与候选写入；
- `user_data_separation_test`：手动固定与偏好的事务、版本与失效语义；
- `session_manager_status_test` / `session_manager_integration_test`：服务端加载与 IPC；
- `wubi_engine_test`：五笔排序、自动上屏、第五键、固定/偏好；
- `reading_match_test`、`syllabifier_completion_test`：键能不能拼出读音（全拼、小鹤、自然码、智能 ABC、微软双拼，模糊音、儿化、
  撇号、字母词、更长的词）；
- `shuangpin_reading_gate_test`：双拼的读音闸门（`vuqi` 没有 竹签、`fhan` 没有 反感、`xm` 没有 西安，学过的 先 / 就 / 请求
  只在拼得出的键下，住起来、`vuq` 的 竹签、模糊音、U盘、#68 的 `ty`、首页满；随机的小鹤、自然码键串，每个候选都拼得出）；
- `page_layer_method_check_test`：页面层的代码不判断输入方式（见“按输入方式分开的部分”）；
- `custom_phrases_test`：快捷短语和内置日期时间的位置，双拼保留 rq / sj / xq，五笔四码有短语时不自动上屏；
- `candidate_placement_test`、`processor_pagination_test`（含 `later_pages_test`）、`paging_pool_test`：固定位置的候选、
  后页与翻页池；
- `engine_test`（含 `shuangpin_test`）、`letter_words_test`、`pinyin_typo_test`、`segmented_selection_test`、
  `candidate_quality_test`：拼音和双拼的默认排序、字母词、纠错；
- `tab_lock_test`：Tab 锁定、逐字放回和学习；
- `plugin_rank_test`、`plugin_compose_test`、`laya_promotion_test`：模型和插件的先后；
- `dictionary_symbol_policy_test` / `symbol_catalog_test` / `ordinary_candidate_test`：系统符号剥离与用户数据的纯符号过滤；
- `pinyin_topn_pipeline_test` / `wubi_prefix_index_test`：默认排序构建验证。

## 11. 加新规则放在哪

每条规则只有一个家，不在 `translate_composition` 或 `LayaRerank::apply` 里为一个功能加特判：

- 新的扣分（一种不是照原样的读法）：数字加在 `reading_penalty.h`；选词的扣分只在 `after_reading_penalty` 里算。
- 新的固定位置候选：在 `translation_result.h` 的 `PlacementPriority` 里加一个优先级，再在 `translate_composition` 收集
  `requests` 的地方（`phrase_requests` 旁边）加一个 `SlotRequest`；翻译器自己的放在 `TranslationResult::slot_requests`
  （打错拼音第 2 步就是这样）。按槽位和优先级放进页面的是 `candidate_placement.h` 的函数，不用另写。
- 新的“放到最后”的类别：在 `candidate_tiers.h` 里加判断。
- 新的模型或插件：在 `translate_composition` 里加入相应步骤，`stage_active` 判断它跑不跑。
- 某种输入方式要不要一样东西：`method_traits.cc` 里那一行的开关；候选从哪来、键怎么读：那种方式自己的翻译器
  （按输入方式分开的部分）。
- 只给测试和 `laya_smoke` 看的东西：放在 `engine_diagnostics.h`，不放进 `Engine` 的接口。
