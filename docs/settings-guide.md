# 设置指南

设置程序里每一页、每个选项的说明，最后是[配置文件](#配置文件)的字段。第一次使用先看 [新手入门](getting-started.md)。

## 打开设置

右键任务栏上的“中/英”，选“设置…”；或从开始菜单打开“知意输入法设置”。

- 左边是 16 页：[语言与输入](#语言与输入)、[常规](#常规)、[皮肤](#皮肤)、[按键](#按键)、[词库](#词库)、[自定义词表](#自定义词表)、
  [快捷短语](#快捷短语)、[语音输入](#语音输入)、[学习](#学习)、[模型](#模型)、[高级](#高级)、[实验室](#实验室)、[个人主页](#个人主页)、
  [隐私](#隐私)、[更新](#更新)、[关于](#关于)。上方的“搜索设置”可以直接找到某个选项。
- 底部按钮：**确定**（保存并关闭）、**取消**（不保存）、**应用**（保存，不关闭）。保存后立即生效。
  少数操作不用点“应用”就生效：换皮肤、导入和删除、清除记录，下文会写明。
- 设置窗口需要 Microsoft Edge WebView2 运行时，Windows 11 自带；没有时会提示下载。

## 任务栏“中/英”

- **左键单击**：切换到下一种勾选的语言。
- **右键菜单**：切换语言、当前语言的输入方式、中英文标点、半角全角；设置…；关于；退出。
- **悬停**：显示当前状态，例如“中文 · 双拼（小鹤） · 半角 · 中文标点”。
- 图标：中文 **中**、英文 **英**、繁体中文 **繁**，大写锁定时 **A**。颜色跟随 Windows 任务栏的深浅。
- “退出”会关闭后台服务，释放内存。再次切换到知意输入法时自动启动，要等几秒。

## 语言与输入

### 切换

最上面显示切换语言的键（默认轻按 Shift）和切换输入方式的键（默认 Ctrl + 空格），以及它们轮换的顺序。“改按键”转到“按键”页。
只勾了一种语言，或当前语言只勾了一种方式时，对应的键不起作用。

### 语言和输入方式

| 语言 | 输入方式 |
|---|---|
| 简体中文 | 全拼、五笔 86、双拼，和导入的码表 |
| 英文 | 打单词、只打字母 |
| 繁体中文 | 拼音、双拼、[注音](zhuyin.md)、[粤拼](jyutping.md)、五笔 86（繁體）、倉頡五代、倉頡三代、速成、行列 30，和导入的码表 |

- **勾选**：参加轮换。至少留一种语言，每种语言至少留一种方式。
- **圆点**：这种语言正在用的方式，点另一种的圆点就换成它。
- **排序**：拖动左边的把手，或把焦点放在把手上按 Alt + ↑ / ↓。列表的顺序就是轮换的顺序。
- **点名字或行尾的 ›**：打开它自己的设置。点 ‹、按 Esc 或 Alt + ← 返回。

每种方式各有一份设置，互不影响。底部的“从…复制”可以复制另一种方式的设置，“恢复默认”只恢复这一种。

### 全拼、双拼

| 选项 | 说明 |
|---|---|
| 双拼方案（只有双拼） | 微软、小鹤（默认）、自然码、搜狗、智能ABC、首道，或用“导入…”装上的 [方案包](schemes.md)。下面画出键位；导入的方案可以检查、重新导入、导出或删除，“全部方案…”列出所有方案 |
| 模糊音 | 见 [模糊音](#模糊音) |
| 辅助码 | 默认关。打完拼音后加上字形的码来选字：形码方案、引导键、看哪个字、是否在单字后面显示辅助码，双拼还有直接辅助码、句中直接辅助码和聚拢键，见 [辅助码](aux-code.md)。“我的码表”是所有拼音方式共用的 |
| Tab 键 | **切换候选**（默认），或**锁定前面的字**：把高亮的候选定下来、先不上屏，接着打后面的字；还没打新字母时再按 Tab，从最后一个字开始逐个放开 |
| Shift+字母 | 没在打字时按住 Shift 打字母：**开始打英文**（默认），或**直接打出大写字母** |
| 候选里出英文单词 | 默认开。打出完整的英文单词时，它会出现在候选里 |
| 中英混输（整句） | 默认关。句子里直接夹英文单词，如 `nijuedewodeenglishhaoma` → 你觉得我的 English 好吗 |
| 中英之间加空格 | 默认开。英文单词和旁边的汉字、英文单词之间加一个空格；数字、标点和已有的空格旁边不加 |

双拼的几点说明：

- 两个键打一个字，前一个是声母，后一个是韵母；没有声母的字按各方案的规则打（如小鹤 `aa` 啊、`an` 安）。
- 输入框显示实际按下的键。只打了最后一个声母时，照常给出补全的词。
- 双拼和全拼共用词库和学习记录。
- 首道双拼里 ue 和 ai 都在 L 键（学 `xl`），üe 在 B 键（略 `lb`）。

### 模糊音

在全拼或双拼的面板里，每种方式各有一份。总开关默认开着，但一组都没勾，所以要勾上需要的组才起作用：

- 声母：z=zh、c=ch、s=sh、n=l、l=r、f=h；
- 韵母：an=ang（包括 ian=iang、uan=uang）、en=eng、in=ing、wang=huang。

“方案”一次勾选多组，之后还可以自己调整：

| 方案 | 勾选的组 |
| --- | --- |
| 川渝 | z=zh、c=ch、s=sh、n=l、f=h、en=eng、in=ing |
| 两湖 | n=l、f=h、en=eng、in=ing |
| 江浙沪 | z=zh、c=ch、s=sh、an=ang、en=eng、in=ing |
| 闽台 | z=zh、c=ch、s=sh、f=h、en=eng、in=ing |
| 广东 | z=zh、c=ch、s=sh、n=l、en=eng、in=ing |

- “保存为方案”把当前的勾选存成自己的方案，最多 20 个，所有拼音方式共用。
- 模糊匹配出的词排在原音之后，并标出正确拼音：`zongguo` → 中国(zhong guo)。
- 混输也按勾选的组：打的读音和标准读音不同时，两种都让高级模型转一次，用它更有把握的那句。
- 声母、韵母各最多模糊一次：同时勾了 n=l 和 l=r 时，n 和 r 不互通。

### 注音

键盘布局（大千、倚天、倚天 26 键、许氏、IBM、汉语拼音）、组字（整句式 / 逐字式）、声调（可以不打 / 一定要打）、只打声母、
选字从（光标前 / 光标后）、空格（选字 / 上屏）、Esc（清空整段 / 只关候选窗）、Tab 断词。选字键固定为 1–9。打法见 [注音](zhuyin.md)。

### 粤拼

只打声母 / 简拼（默认开）、Shift+字母、Tab 键、懒音容错（默认开，有七对可以分别勾选）、粤语口语优先（默认关）。打法见 [粤拼](jyutping.md)。

### 五笔和其他码表

每一项的意思见 [每张码表的设置](shape-tables.md#每张码表的设置)。

| 组 | 选项 |
|---|---|
| 码表 | 名字、文件；重新导入…、导出…、删除…（内置的码表只能导出） |
| 码长与上屏 | 最长码长、满码唯一自动上屏、满码后顶屏、空码前顶屏、空码时（清空 / 提示 / 保留） |
| 候选 | 选字键（数字 / 空格选第一个、2–9 选其余 / 自定义）、简码优先、出词还是只出单字、编码提示 |
| 和拼音一起用 | 临时拼音和它的引导键：不会打的字按引导键后用拼音打，候选旁显示它的编码 |
| 造词 | 自动造词的规则、我造的词、添加词… |

在语言的方式列表底部点“导入码表…”导入自己的码表：选文件，看读到的内容，起名字，然后导入。认得的格式和造词规则见 [形码码表](shape-tables.md)。
删除码表时，它的文件和用户词进回收站。

### 英文

- **打单词**：打几个字母就给出整个单词。选项有**拼写纠错**（只在候选里给出正确拼写，不会自动替换）和**自动添加空格**
  （用数字、鼠标或回车上屏的词后面加一个空格）。
- **只打字母**：按键直接交给程序，适合终端和 vim，没有设置。

### 标点和字形

- 简体中文、英文、繁体中文各有一张标点表，点“编辑…”修改，见 [自定义标点](punctuation.md#每种语言一张表62)。
- 繁体中文还可以选**字形**（通用 / 台湾 / 香港）和**标点预设**（「」『』 或 “” ‘’）。

## 常规

**符号与表情**

| 选项 | 默认 | 说明 |
|------|---|------|
| 表情和符号候选 | 开 | 拼音候选里的词后面跟着它的符号和表情（打 `xiao`，“笑”后面有 😄）。第一个候选总是文字，每页最多占一半 |
| 斜杠键打开符号输入 | 开 | 没在打字时按 `/` 打开符号和表情菜单，再按一次 `/` 打出斜杠。关掉后 `/` 直接打出斜杠 |
| 成对符号自动补全 | 关 | 打左括号、左引号时连右半边一起打出，光标停在中间，见 [自定义标点](punctuation.md#成对符号自动补全) |

**上文推荐**

| 选项 | 默认 | 说明 |
|------|---|------|
| 按上文选词 | 开 | 模型读取光标前的文字，把最合适的词排到前面并标上星标。英文单词补全的顺序也归它管。繁体的形码里只有速成用它，见 [形码码表](shape-tables.md#候选的顺序) |
| 推荐的词放在 | 第一位 | 选“第二位”时，原来的首选不动，推荐的词放在它后面 |
| 按上文组长句 | 开 | 长拼音停顿后，由模型按上文组出整句。关掉后仍有词库组出的整句 |
| 只把拼音完全对上的候选提到首位 | 关 | 开了以后，有拼音打全的候选时，只推荐这样的候选：打 `xian` 时不会把“想”推到第一位 |
| 打完一个词后显示联想 | 开 | 列出接下来可能要打的词，见 [联想](next-words.md) |

- 某一项在“模型”页选了插件时，这里的开关同样管插件。选词、组句、联想三项都关掉、又没有选插件时，不加载推荐模型，可以省内存。
- 底部一行显示现在用的模型，“更换模型”转到“模型”页。

**界面与启动**

| 选项 | 默认 | 说明 |
|------|---|------|
| 设置窗口主题 | 跟随系统 | 只改设置窗口；候选框的外观在“皮肤”页 |
| 界面语言 | 跟随系统 | 简体中文、繁體中文、English |
| 开机时自动启动 | 开 | 关掉后，第一次切换到知意输入法时才启动，要等几秒 |

## 皮肤

**选择皮肤**：列表里有内置的“知意浅色”“知意深色”和你导入的皮肤。选中一个点“使用”（或双击），马上生效，不用点“应用”。

- **跟随系统的浅色 / 深色**：默认关。打开后，“使用”变成“浅色时用”和“深色时用”，分别给 Windows 的两种模式选皮肤。
- **导入…**：选皮肤的 zip。导入后不会自动换上。有同名皮肤时会问你替换还是都留着。
- **重命名…**、**删除**（进回收站）、**刷新**、**打开皮肤文件夹**。内置的两个不能改名和删除。

怎么做皮肤见 [皮肤](skins.md)。

**候选框**

| 选项 | 默认 | 说明 |
|------|---|------|
| 字号 | 中 | 特小 / 小 / 中 / 大 / 特大 / 超大（10 / 12 / 14 / 17 / 20 / 25 磅） |
| 候选排列 | 竖排 | 竖排或横排 |
| 在候选框内显示拼音 | 关 | 候选词上面多一行，显示正在输入的拼音 |
| 横排时按 ↓ 展开更多候选 | 开 | 见 [候选框](candidate-window.md#横排展开更多候选issue-69)；竖排时不起作用 |
| 候选词数 | 7 | 每页 3–10 个 |

皮肤自己写了尺寸时，以皮肤为准。

## 按键

### 切换快捷键

| 切换键 | 默认 |
|--------|------|
| 切换语言 | 轻按 Shift |
| 切换输入方式 | Ctrl + 空格 |
| 中英文标点 | Ctrl + . |
| 全角 / 半角 | Shift + 空格 |

- 左键点按键框，再按新的键（Esc 取消）；右键点是清空，不使用这个键。
- 可以是单独轻按的 Shift、Ctrl 或 Alt，也可以是 Ctrl / Alt 组合、Shift + 空格或 F1–F11。F12 被 Windows 保留，不能用。
- 轻按的键默认不分左右；点按键框右侧的箭头可以改成只认左边或右边。同一个修饰键只能给一项。
- 和其他切换键重复，或是复制、粘贴这类常用快捷键时，不能使用，并提示原因。黄色提示表示这个键被其他程序占用，可能无效。
- “恢复默认”只恢复这四个键。语音输入的快捷键在“语音输入”页。

点按和长按的规则见 [快捷键的点按与长按](key-gestures.md)。

### 单按一个键时

| 项 | 可选 |
|----|------|
| 切换语言时已打的字母 | **按原样上屏**（默认）、清空、上屏第一个候选。切换语言的键不是单独轻按的键时，这一项是灰的 |
| Caps Lock | **清空已打的字母，再打大写**（默认）、只切换大小写 |

### 候选翻页

| 项 | 可选 |
|----|------|
| 上一页 | `-`（默认）、`,`、`[`、不使用 |
| 下一页 | `=`（默认）、`.`、`]`、不使用 |

- 这些键只在有候选时翻页，没在打字时照常打出符号。英文单词联想里不翻页。
- PageUp / PageDown 总能翻页。↑ / ↓ 逐个移动高亮，到头时翻页；Tab / Shift+Tab 只在当前页里移动。
- 横排时 ↓ 默认展开更多候选。

不能更改的键：学习模式下 Ctrl + 1～9 打出候选的翻译，见 [学习模式](learning-mode.md#打出翻译)。

## 词库

**候选排序**

- **自学习**（默认开）：选过的词往前排，选过两次的词固定在最前面，逐字选出的新词也会记住；长期不用的会慢慢淡掉。
  全拼里按回车原样上屏的英文词（如 `wokao`），上屏两次后也会学到。
  刚上屏就按退格，可以撤销这次学习。密码框和程序标为私密的输入框里不学习。
- **清除学习记录**：删除全部学习记录，无法撤销。

**换电脑：导出全部设置和数据 / 从备份导入**

- **导出…**：生成一个 `.zhiyi-backup` 文件，里面有：
  - 全部设置（“隐私”页体验改进的两项除外）和当前的语言、标点状态；
  - 自己的词、学习记录、调整过的候选顺序和删除的系统词；
  - 自定义词表、快捷短语、辅助码“我的码表”、导入的双拼和辅助码方案、导入的码表和造的词；
  - 自己装的皮肤和模型插件（插件合计超过 50 MB 时会问要不要带上）；
  - 个人主页的统计、AI 的改动记录和高级模型的记忆（“自动记忆”的选择留在这台电脑）。
- 语言包、下载的模型、日志和体验改进记录不在备份里。
- **导入…**：设置覆盖本机的设置，词库和学习记录与本机合并。导入后无法撤销，所以会先问要不要备份本机的数据。
  - 备份文件损坏时什么都不导入；只有某一项用不了时跳过它，完成时列出名字和原因。
  - 本机已有同名的皮肤、插件、方案或码表时，保留本机的。
  - 导入的插件要重新确认才会运行。
- 1.8.x 的备份里没有每种输入方式各自的设置，导入后按备份里的老设置重新得出。
- 1.9.3 起的备份不能导入到 1.9.2 及以前的版本，请先更新那台电脑上的知意。
- 备份里有你打过的词，请妥善保管。

**数据位置**

词库、学习记录、语言包、日志、缓存和下载的模型放在哪里。“更改…”选一个文件夹后，数据搬到 `<所选文件夹>\zhiyi\`，核对无误后才删除原来的；
出错时什么都不改。新位置已有知意的数据时，可以沿用它；那里的 `zhiyi` 文件夹里有别的文件也可以选，知意不会动它们。所选文件夹暂时打不开（如移动硬盘没接上）时用默认位置。“恢复默认”搬回 C 盘。

## 自定义词表

### 我的词表

- **添加词…**：一行一个词，一次最多 100 行。
  - 中文词可以不写拼音，会自动推算，多音字请看预览；要指定就写在后面：`行长 hang zhang`。
  - 英文写单词或短语，短语打字时连着打：`machinelearning` 出 machine learning。
  - 中英混合的词（如 B站）请用[快捷短语](custom-phrases.md)。
  - 系统词库已有的中文词也可以加：候选不变，但[高级模型](#实验室)把它当作你自己的词。
- **编辑…**：搜索、改读音、删除。
- **导出… / 导入…**：存成一个文本文件，或从这样的文件读回来，格式和“添加词…”一样。

### 导入的词表

“导入词表…”支持这些格式，自动识别编码（UTF-8、UTF-16、GBK / GB18030、Big5）：

| 格式 | 说明 |
|---|---|
| 搜狗细胞词库 `.scel` | 从搜狗词库网站下载的 |
| Rime 词库 `.dict.yaml` | 拼音、五笔或英文；它引用的词库放在同一个文件夹里时一起导入 |
| 带拼音的文本 `.txt` `.csv` `.tsv` | 搜狗、QQ 导出的，或“词、拼音、词频”几列的 |
| 英文词表 `.txt` `.csv` `.tsv` | 一行一个词或短语，可以带词频 |

- 没有拼音的中文词表不能导入；其他输入法的专用格式（如百度 `.bdict`、QQ `.qpyd`）可以先用“深蓝词库转换”转成 Rime 或搜狗文本格式。
- 文本每行一个词，例如 `'a'li'ba'ba 阿里巴巴`（搜狗）、`a'li'ba'ba 阿里巴巴 1`（QQ）、`阿里巴巴,a li ba ba,100`（CSV）。拼音可以带声调（`zhī yì`、`zhi1 yi4`），ü 可以直接写。
- 确认前会显示有多少词、新增多少、系统词库已有多少，以及用不了的行和原因。系统已有的词不重复出现在候选里；其中不常用的，高级模型当作你自己的词。
- 中文、英文各最多 64 份，一份文件最大 64 MB。
- 取消勾选就是停用，马上生效。“查看读音”列出自动推出的拼音。“删除”会连同只属于它的词的学习记录一起删除，无法撤销。
- 导入的词和系统词一起排序，常用后靠自学习往前排。
- 五笔编码按五笔 86 的规则自动算出：两字词取各字前两码，三字词取前两字的首码和末字前两码，四字以上取第一、二、三和最后一个字的首码。

## 快捷短语

打一个编码，在指定的位置出现事先写好的文字。

- **启用快捷短语**：总开关。下面的**日期**、**时间**、**星期**：拼音打出这几个词时，候选里有当前的日期、时间、星期。
- **添加**：编码（最多 32 个小写字母，不以 u、v 开头，末尾可以加 `/`）、位置（1–9）和短语。
- **导入… / 导出… / 清除**：可以导入搜狗和 Rime 的短语文件。

格式、日期变量和出现的规则见 [快捷短语](custom-phrases.md)。

## 语音输入

- **语音输入**：
  - **开启语音输入**：还没有能用的语音模型时是灰的。
  - 当前使用的模型，“更换模型”转到“模型”页。
  - **快捷键**：默认没有，必须设。右边选“点按两次”（按一下开始、再按一下结束）或“长按”（按住说话，松开结束）。
- **内置语音模型**：下载、更新或删除。下载后不会自动选用，也不会打开开关；点“改用”换成它。
  - SenseVoice-Small（推荐，约 240 MB）：说完后出字；
  - Qwen3-ASR-0.6B（约 680 MB）：更准，边说边出字。
- **识别设置**：
  - **识别设备**：CPU 或独立显卡。只对 SenseVoice 有效，Qwen3-ASR 只用 CPU。
  - **识别语言**：自动、普通话、英语、粤语。
  - **数字和日期写成阿拉伯数字**：对 SenseVoice 和支持它的插件有效。

“从文件导入…”用于 [离线包](offline-packages.md)。怎么用见 [语音输入](voice-input.md)。

## 学习

候选翻译（学习模式）：在每个候选旁边显示它的外语意思和词性，见 [学习模式](learning-mode.md)。

- **候选翻译**：
  - **中文候选**、**英文候选**各选一种语言。灰色的语言还没有语言包。
  - **翻译**：语言包里没有的词用翻译模型补上。还没有能用的翻译模型时是灰的。
  - **数字键直接打出翻译**（默认关）：开了以后，数字键打出翻译，Ctrl + 数字打出候选本身。
- **语言包**：中文 → 外语、英文 → 外语各 7 个，可以下载、更新、卸载。中 → 英、英 → 中随安装包提供。
- **内置翻译模型**：知意翻译模型 V5（约 360 MB），在本机运行。**运行在**选独立显卡或 CPU；在所选的设备上跑不起来时会提示，不会自己换。

## 模型

选词、组句、联想、翻译、语音五项各用**哪个模型**。功能的开关不在这一页：前三项在“常规”页，翻译在“学习”页，语音在“语音输入”页。

- 每一项可以用内置模型，或你导入的 [自定义模型插件](model-plugins.md)，互不影响。只有一个能用时直接显示它的名字。
- 选了插件的那一项完全交给插件。插件出问题时不会改用内置模型：选词和组句按词库顺序，联想和翻译不显示。
- **上文**：光标前最多多少个字交给这一项的模型，0–1024，0 是不发送。默认选词 128、组句 128、联想 256、翻译 32。语音没有上文。

**已安装的模型**：第一行是“知意内置”，下面是插件，显示名称、功能和正在用于哪些项。

- **导入…**：选插件的 zip。只复制和检查，不会运行。
- 第一次选用插件时，会显示它要运行的命令，请你确认。**插件是以你的账户权限运行的程序，可能联网或读写文件，只确认你信任的。**
  插件的文件有任何改动后，都要重新确认。语音插件会收到录音，要再单独确认一次。
- 再导入同名的插件就是更新。**删除**后进回收站，用到它的项改回内置模型。
- 列表里显示“（缺失）”时，点“修复”改用内置模型，或关掉这个功能。
- **重新加载**、**打开插件文件夹**、**打开插件数据文件夹**。

插件会收到什么，见 [隐私说明](privacy.md)。

### 翻译和语音

这两项的内置模型要先下载才能选：翻译模型在“学习”页，语音模型在“语音输入”页。功能关着时也能选，选择会记住，但插件收不到任何东西。

## 高级

两项都默认开，见 [U 模式和 V 模式](uv-mode.md)：

- **U 模式输入**：先打 `u`，再按笔画或部件的读音输入不认识的字；`uu` 开头输入符号。
- **V 模式输入**：先打 `v`，输入中文数字、金额、日期、时间、算式和字符编码。

双拼和五笔下按 Shift+U、Shift+V。

## 实验室

还在试的功能，默认都关。

**让 AI 调设置（MCP）**：让支持 MCP 的 AI 软件查看和修改知意的设置。“复制命令”和“复制 JSON”给出要填到 AI 软件里的内容；
“方法”逐个决定 AI 能做什么；“最近的改动”列出它改过的设置。见 [让 AI 调设置](settings-mcp.md)。

**高级模型**：在本机运行的语言模型，打的字不离开这台电脑。点卡片进入它的页面：

- 打开开关时，还没下载就先下载（约 710 MB）；取消或失败时开关自动关上，“模型”一行写着原因。
- “模型”一行可以下载、检查更新和卸载。取消时已下载的部分会留着，下次接着用。也可以从离线包下载页下载后“从文件导入”，导入不会打开开关。
- “运行在”选显卡或 CPU。下载、更新、换设备和打开开关后会测一次速度；所选的设备用不了时，开关自动关上。
- “功能”列出用到它的功能，每个有自己的开关。

**混输**：“功能”里的一项。打开后，切换语言的键多轮到一个“混输”，排在最后，任务栏右键菜单里也有。拼音、英文、数字打在同一行里，按 Tab 转成整句：
`3dian kaihui, ba PPT fagei wo` → 3点开会，把 PPT 发给我。转换后光标在句子最后，直接接着打就行；要改前面的词，用 ← 移过去，或按 Home 到第一个词。
英文、公式和代码也可以打，夹在中文里或单独一行都行，括号和空格照你打的留着：`ba sum (x+y) gaicheng sum (x-y)` → 把 sum (x+y) 改成 sum (x-y)。

| 键 | 转换前 | 转换后 |
|---|---|---|
| Tab | 转成整句 | 没有作用；词列表打开时换到下一个词 |
| Enter | 照样上屏打的字母 | 上屏句子 |
| 空格 | 打一个空格 | 上屏句子 |
| ← → | 移动光标 | 换到前后的词组，最后一个词组再按 → 回到句子最后；词列表打开时在词之间移动，可以翻页 |
| ↓ | 没有作用 | 列出这个词组的其他词（光标在句子最后时是最后一个词组），用数字、空格或 Enter 选；横排时再按一次 ↓ 展开成几行 |
| ↑ | 没有作用 | 改这个词组的字母；词列表打开时先关掉它 |
| Esc | 清空，Shift + 退格 恢复 | 变回字母；词列表打开时先退回上一步，再关掉它 |

改字母时光标在上面那行字母里，← → Home End 可以走到别的词组。Tab、Enter 或 ↓ 完成，只重新转换改过的词组，其余不变；Esc 取消。例如 `dahaihaiyaoduojiu` 转成“大海还要多久”，按 ↑ 把 `dahai` 改成 `dagai`，再按 Tab，得到“大概还要多久”。

词列表和平时打这几个字母时的候选一样，顺序也一样。没有要的词时可以分几次选：`beijing` 先选“北”，列表接着给出 `jing` 的字。退格或 Esc 退回一步；直接按 Enter 或接着打字，剩下的保持显示的样子。

展开后移动、翻行、选词和收起的按键与鼠标操作，和 [横排展开更多候选](candidate-window.md#横排展开更多候选issue-69) 相同。其他键关掉词列表，照常输入。

转换时，模型会参考读音对得上的你自己的词和内置词库里 4 个字以上的词，一共最多 10 个。你自己的词是自定义词表里的词（导入的词表里很常用的词除外，例如“我的”），以及内置词库里没有的、你造的词和学到的新词（例如名字；从句子里学到的半截，例如“来我”，不算）。

下面有虚线的词是模型不太确定的，有实线的是你选过的。模型还没载入或来不及时，先给出不用它的句子。
选完一个词，整句重新分成词组，例如“其”和选好的“实”合成“其实”。选过的词不会被拆开，模型也不会再改它。上屏后和平时打字一样学习。

点 › 进入它的设置：简体用全拼或双拼，要不要英文，繁体用拼音、注音或粤拼，中英文之间加不加空格，横排时按 ↓ 要不要展开更多词。双拼方案、注音键盘和字形跟着“语言与输入”。

用切换输入方式的键（Ctrl + 空格）在混输里换简体、英文和繁体：英文看上面的开关，简体和繁体看“语言与输入”里的勾选。
换到英文后整行都按英文读，标点是键盘上的英文标点，适合代码、公式和英文句子；`he can` 这样也是拼音的词不会变成汉字。单词的拼写照你打的，↓ 列出的词和平时打英文时一样，可以在那里改拼错的词。
打到一半也可以换，已经打的字母留着，已经转换的重新转换。重启后还是上次用的那个。任务栏图标上，简体是“混”，英文和繁体是下面有一条线的“英”和“繁”。

**改错**：“功能”里的一项。选中文字按快捷键（默认 Ctrl+Alt+G），没选中时改光标前的一句。窗口里标出每一处改动，按数字键取消或恢复一处；也可以用 ← → 选到一处，按空格取消或恢复它。回车替换，Esc 关闭。在 Chrome、Edge 这类 Chromium 程序里，改错会把整段按纯文本写回，加粗、颜色等格式可能丢失。
先去掉口头语再改错字。你加的词和自定义词表里的词不会被改；导入的词表里很常用的词（例如“我的”）除外。¥、€、表情、假名和代码里的 `!=`、`&&` 这类符号也照原样留着。模型也看这段文字前面的 128 个字和后面的 64 个字，只作参考，不改它们；还有和文字里某一处同音的你自己的词，最多 5 个。

**记忆**：“功能”里的一项。写下名字、工作这类内容，转换、改错、选词和联想时会参考。点 › 进入它的页面，在那里添加、编辑、删除和搜索，改动立即生效：

- 全局记忆最多 5 条，每次都参考；其他记忆在读音对得上时才用。一次最多用 10 条（找出来的最多 8 条），一共最多 1000 条，每条最多 256 个字。
- “自动记忆”决定模型从你用混输打的字里能做什么：“只读”（默认，只参考，不改）、“可新增”，或“可新增、修改和删除”。全局记忆它都不动；“最近的自动改动”列出它改过什么。
- 见 [隐私说明](privacy.md#记忆默认关闭与本计划无关)。

**高级选词**：“功能”里的一项，“按上文选词”打开时有效。候选词先照平时的顺序出来，高级模型算完后和选词模型各占一半重新排。它也看光标后的 16 个字，和候选里你自己的词（最多 5 个，见上面的“混输”）。速成、倉頡和行列只排单个字，词留在原位；导入的码表不用它。

**高级联想**：“功能”里的一项，“打完一个词后显示联想”打开时有效，只用于中文。它也看光标后的 16 个字；刚打出你自己的词的开头（至少 2 个字）时，剩下的部分也会出现。上屏后最多等 0.2 秒，来不及就用平时的列表。打开“记忆”时，用到的记忆里的词也会出现。

## 个人主页

按天统计的打字数和模型帮了多少忙。只有数字，不记打的内容，见 [隐私说明](privacy.md#个人主页统计默认开启与本计划无关)。右上角选时间范围。

- 打字数（汉字加英文词）、单日最多、模型帮到、最长连续、当前连续；
- 打字活动：一年的热力图；
- 内置模型一张卡片：选对率、帮到、采用率和速度。模型更新后接着以前的数字算，显示现在的名字；
- 其他模型：翻译、语音和用过的插件各一张卡片，默认折叠，点标题展开；
- 洞察：最常用的输入方式、各语言占比等。

关掉统计或清除数字在“隐私”页。

## 隐私

- **加入用户体验改进计划**（默认关）：记录版本、设置和出错情况等基本信息，不含输入内容。
- **允许收集您的输入信息**（默认关）：还会记录输入内容、光标前的文字、使用统计和所用的程序。勾选时会先确认，并同时勾上前一项。
- **记录个人主页统计**（默认开）：给“个人主页”用，只有数字。“清除统计”删除全部数字。
- **诊断日志**（默认关）：记录处理得慢或出错的按键，**含输入的编码**，排查问题时才需要打开。
- **打开日志文件夹**、**删除所有记录**（体验改进计划的记录和诊断日志）。

所有记录都只保存在本机。取消勾选后停止记录，已有的保留。每一项具体记什么，见 [隐私说明](privacy.md)。

## 更新

- **有新版本时提醒我**（默认开）：打开设置时检查新版本，可以立即更新、稍后提醒或跳过这个版本。检查时只从 GitHub 和魔搭下载版本信息，不发送你的数据。
- **检查更新**：也检查已下载的模型和语言包。
- **立即更新**：下载并校验安装包，再启动安装程序（需要管理员确认）。已经打开的程序重新打开后才会用上新版本。

## 关于

版本号、许可证，官网、项目主页、CxxIME 和语言包词表的链接，QQ 交流群的群号（点一下复制），以及注音、粤拼词库的数据来源。

---

## 配置文件

所有设置都存在配置文件里，有些少用的只能在这里改。

- `%USERPROFILE%\zhiyi\default.json`：你的设置，设置程序保存的就是它。改过数据位置时在 `<所选文件夹>\zhiyi\` 里。在设置里保存后马上生效。直接改这个文件时，要在设置里保存一次，或者重启输入法才生效；改动不会被之后的保存覆盖，但文件必须是正确的 JSON。
- 程序目录下的 `data\default.json`：一部分出厂默认值，不要改。你的文件里没有的字段用这里的值；这里也没有的，用程序内置的默认值，见下面各表。

下面用点号表示层级：`engine.page_size` 是 `engine` 里的 `page_size`。带 * 的只能在配置文件里改。

### 打字

| 字段 | 默认 | 说明 |
|------|------|------|
| `engine.input_style` | `full` | 简体现在用的方式：`full`、`wubi`、`shuangpin` 或 `table:<id>` |
| `engine.page_size` | 7 | 每页候选数，3–10 |
| `engine.candidate_learning` | true | 自学习 |
| `engine.emoji_candidates` | true | 表情和符号候选 |
| `engine.slash_symbols` | true | 斜杠键打开符号输入 |
| `engine.fuzzy_presets` | `[]` | 自己保存的模糊音方案：`[{"name": "我的", "groups": ["z_zh", "en_eng"]}]` |
| `engine.shown_sentences` * | 5 | 短拼音第一页最多几条整句，1–12，见 [候选排序](candidate-ordering.md) |
| `engine.long_input_syllables` * | 4 | 从几个音节起算长输入：第一页只放 1 条整句，第 2 条足够接近时才放。0 = 不区分，最大 30 |
| `engine.unfinished_sentence_gap` * | 1.5 | 上一项里“足够接近”的分数差，最后一个音节没打完时也用它。0–20，0 = 只放 1 条，越大越常放 2 条 |
| `engine.unfinished_prefix_sentence` * | true | 最后一个音节没打完时，也给出已打完部分的整句 |
| `engine.typo_composer_weight` * | 18 | 拼音纠错的门槛，0–100，越大纠得越少 |
| `advanced.later_page_segments` * | true | 长拼音从第二页起列出从头开始的词和单字 |
| `advanced.u_mode` / `advanced.v_mode` | true | U 模式、V 模式 |
| `phrases.enable` / `builtin_date` / `builtin_time` / `builtin_week` | true | 快捷短语，日期、时间、星期 |
| `punctuation.auto_pair` | false | 成对符号自动补全 |
| `punctuation.keys` / `punctuation.zh_hant.keys` / `punctuation.en.keys` | | 三种语言的标点表里改过的键，见 [自定义标点](punctuation.md) |

### 英文和中英混输

| 字段 | 默认 | 说明 |
|------|------|------|
| `english.word_mode` | true | 英文现在用的方式：true 打单词，false 只打字母 |
| `english.min_input` * | 3 | 中文模式下从几个字母起给出英文单词 |
| `english.position_in_pinyin` * | 1 | 输入也能读成拼音时，英文单词前面留几个候选：1 = 排在第 2 位 |
| `english.sentence_weight` * | 0.01 | 整句混输里英文词的权重，越大越容易出英文 |
| `english.sentence_progress_margin` / `sentence_ambiguous_position` / `sentence_max_paths` / `sentence_deadline_ms` * | 6.9 / 2 / 4 / 8 | 整句混输：没打完音节时英文要领先多少分、分数接近时英文句子放第几位、保留几个英文句子、每次按键最多算几毫秒 |
| `learning.space_languages` * | `["en", "ko", "fr", "de", "es", "ru"]` | 哪些语言的词后面可以自动加空格 |

### 注音、粤拼和繁体

| 字段 | 默认 | 说明 |
|------|------|------|
| `zhuyin.tone_relax` * | true | 按打的声调找不到候选时，不按声调过滤 |
| `zhuyin.space_tone_demote` / `space_tone_penalty` * | 3 / 2.0 | 空格结束的音节当一声：不读一声的候选往后挪几位、模型打分时减多少。0 = 不处理 |
| `zhuyin.pick_max_syllables` / `pick_char_limit` * | 4 / 60 | 光标处选字时，词最长几个字（1–10）、一个音节最多列几个字（9–500） |
| `jyutping.lazy_penalty` / `colloquial_boost` * | 1.5 / 0.8 | 懒音读法减的分、口语优先时口语词加的分，0–100 |
| `zh_hant.extension_extra_chars` * | 1 | 繁体的拼音类方式里，候选最多比打的音节多几个字。-1 = 不限，最大 20 |

### 辅助码

各种方式的开关和方案在 `methods` 里。下面几项对所有方式有效，见 [辅助码](aux-code.md)。

| 字段 | 默认 | 说明 |
|------|------|------|
| `advanced.aux_direct_slots` * | 2 | 直接辅助码的候选最多几个，0–3 |
| `advanced.aux_direct_max_keys` * | 15 | 直接辅助码最多处理几个键，0 = 不限 |
| `advanced.aux_direct_budget_ms` * | 8 | 直接辅助码每次按键最多算几毫秒，0–100 |
| `advanced.aux_sentence_max_keys` / `aux_sentence_two_max_keys` * | 25 / 16 | 句中直接辅助码：有一个（3–64）、两个（0–64）辅码字母时最多几个键 |

### 形码码表

见 [形码码表](shape-tables.md)。

| 字段 | 默认 | 说明 |
|------|------|------|
| `tables.import_max_entries` / `import_max_bad_ratio` * | 1000000 / 0.05 | 条数超过、或读不出的行占比超过时，不导入 |
| `tables.import_utf8_bad_ratio` * | 0.01 | 坏行占比低于它时仍按 UTF-8 读，否则试 GB18030 和 Big5 |
| `tables.import_full_code_share` * | 0.95 | 多少比例的编码不超过几码，就按几码的表设置自动上屏 |
| `tables.pinyin_lookup_candidates` * | 100 | 临时拼音最多列几个候选，1–1000 |
| `tables.auto_word_min_chars` / `auto_word_max_chars` * | 2 / 4 | 自动造词的字数，2–16 |

### 候选框和界面

| 字段 | 默认 | 说明 |
|------|------|------|
| `style.font_point` | 14 | 字号 |
| `style.font_face` * | Microsoft YaHei UI | 字体 |
| `style.layout` | `vertical` | `vertical` 竖排，`horizontal` 横排 |
| `style.pinyin_in_candidates` | false | 在候选框内显示拼音 |
| `style.expand_on_down` | true | 横排时按 ↓ 展开更多候选 |
| `style.render_backend` * | `d2d` | 绘制方式：`d2d` 或 `gdi` |
| `style.candidate_backdrop` * | `auto` | 毛玻璃的背景：`auto`、`blur`、`system`、`accent`、`opaque`，后面可以加浓度，如 `blur:60`，见 [候选框](candidate-window.md) |
| `layout.*` * | | 候选框的边距、间距和圆角；皮肤自己写了的以皮肤为准 |
| `theme` | `moon_light` | 候选框的深浅配色 |
| `skin` | 空 | 正在用的皮肤的文件夹名，空 = 内置外观 |
| `theme_follow_system` | false | 候选框跟随系统的浅色 / 深色 |
| `skin_light` / `skin_dark` | 空 | 跟随系统时两种模式各用的皮肤 |
| `ui.language` | `auto` | 界面语言：`auto`、`zh-CN`、`zh-TW`、`en-US` |
| `ui.settings_theme` | `system` | 设置窗口的主题：`system`、`light`、`dark` |

### 按键

| 字段 | 默认 | 说明 |
|------|------|------|
| `shortcuts.ascii_toggle` / `english_style` / `punct_toggle` / `shape_toggle` | 见 [按键](#按键) | 切换语言、输入方式、标点、全角的组合键，如 `Ctrl+Space`；`disabled` = 不用 |
| `shortcuts.voice_input` | `disabled` | 语音输入的组合键 |
| `shortcuts.correct` | `Ctrl+Alt+G` | 改错的组合键，只在改错打开时有用 |
| `shortcuts.page_up` / `page_down` | `-` / `=` | 翻页键，空 = 不使用 |
| `shortcuts.hold_ms` * | 400 | 按住多少毫秒算长按，100–2000 |
| `ascii_composer.switch_key` | | 单独轻按 Shift、Ctrl、Alt、Caps Lock 时做什么，见 [组合输入](ascii-composer.md) |

### 学习模式和翻译

| 字段 | 默认 | 说明 |
|------|------|------|
| `learning.chinese_target` / `english_target` | 空 | 中文、英文候选翻成什么语言：`en` `zh` `ja` `ko` `fr` `de` `es` `ru`；空 = 不翻译 |
| `learning.digits_type_translation` | false | 数字键直接打出翻译 |
| `learning.translator` | false | 用内置翻译模型 |
| `learning.translator_device` | 空 | 在哪里运行：显卡名称或 `cpu` |
| `learning.translator_min_gpu_memory_mb` * | 1000 | 显卡至少有多少 MB 显存才列出来 |
| `learning.translator_idle_seconds` * | 60 | 多少秒不用就卸载模型 |
| `learning.translator_pos_min_probability` / `translator_pos_max_labels` * | 0.4 / 3 | 译文前的词性：把握至少多大（0–1）才显示、最多几个（0–5） |

### 语音输入的字段

| 字段 | 默认 | 说明 |
|------|------|------|
| `voice.enable` | false | 开启语音输入 |
| `voice.model` | `sensevoice` | `sensevoice` 或 `qwen3-asr` |
| `voice.device` | 空 | 空 = CPU，或显卡名称 |
| `voice.min_gpu_memory_mb` * | 1000 | 显卡至少有多少 MB 显存才列出来 |
| `voice.language` | `auto` | `auto`、`zh`、`en`、`yue` |
| `voice.itn` | true | 数字和日期写成阿拉伯数字 |
| `voice.key_mode` | `tap` | `tap` 点按两次，`hold` 长按 |
| `voice.auto_stop_ms` * | 2000 | 点按时，停顿多少毫秒自动结束，500–10000；0 = 不自动结束 |
| `voice.max_seconds` * | 60 | 一次最长录多少秒，5–300 |

### 推荐模型

一般不用改。“分数”都是概率的自然对数。

| 字段 | 默认 | 说明 |
|------|------|------|
| `laya.rank` / `laya.compose` / `laya.next_words` | true | 按上文选词、按上文组长句、显示联想 |
| `laya.promote_position` | 1 | 推荐的词放第几位：1 或 2 |
| `laya.exact_pinyin_first` | false | 只把拼音完全对上的候选提到首位 |
| `laya.unfinished_penalty` * | 3.0 | 上一项关着时，拼音没打全的词减的分，0–100，0 = 不减 |
| `laya.english` * | true | 英文单词补全也按上文排序 |
| `context.rank` / `compose` / `next` / `translate` | 128 / 128 / 256 / 32 | 每一项的上文字数，0–1024。内置模型只用得上其中的一部分：选词和联想约 170 字，组句约 200 字，翻译最多 120 字 |
| `laya.context_memory_seconds` * | 60 | 读不到输入框文字的程序里，用刚打过的字当上文，多少秒没打字就清空。0 = 一直保留 |
| `laya.threads` * | 4 | 用几个 CPU 线程 |
| `laya.cache` * | true | 把处理好的模型存在本机，启动更快、更省内存 |
| `laya.context_cache` * | true | 上文只算一次，后面的按键接着用 |
| `laya.max_candidates` * | 0 | 模型看前几个候选，0 = 每页候选数的 2 倍 |
| `laya.min_candidates` * | 2 | 至少几个候选才让模型选 |
| `laya.rank_prior_weight` / `english_rank_prior_weight` * | 0 / 0.2 | 候选原来的名次占多少权重（中文 / 英文） |
| `laya.sentence_score_weight` / `sentence_min_chars` * | 1.0 / 4 | 至少几个字的整句参与选词时，加上词库组句的分数 × 权重 |
| `laya.ngram` / `laya.ngram_hant` * | `ngram/zh.ngram` / `ngram/zh-Hant.ngram` | 简体、繁体的词语 n-gram 文件 |
| `laya.ngram_weight` / `ngram_weight_hant` * | 1.0 / 0.5 | 选词时 n-gram 的权重 |
| `laya.ngram_without_context` * | true | 没有上文时也用 n-gram |
| `laya.continuation` * | true | 长拼音由模型参与组句 |
| `laya.continuation_min_syllables` / `continuation_paths` / `continuation_delay_ms` * | 4 / 4 / 100 | 从几个音节起由模型组句、最多试几种切分、停止打字多少毫秒后开始 |
| `laya.compose_in_aux` * | true | 打辅助码时也由模型组句 |
| `laya.compose_beam` / `compose_sentences` * | 8 / 8 | 组句时同时保留几条路径、每种切分留几句，1–64 |
| `laya.compose_lm_weight` / `compose_lm_weight_hant` * | 0.5 / 0.3 | 组句重排时语言模型的权重（简体 / 繁体） |
| `laya.model_sentences` * | 16 | 模型自己写的整句留几句，0–256；0 = 不用 |
| `laya.model_sentence_margin` / `model_sentence_ngram_weight` * | 2.0 / 1.0 | 模型写的整句比第一个候选高多少分才放到首位；比较时 n-gram 的权重 |
| `laya.next_min_probability` / `next_relative_probability` * | 0.001 / 0.05 | 联想词的概率门槛：绝对值，和相对这一页最好的词的比例，取较小的 |
| `laya.next_min_chars` / `next_max_chars` * | 1 / 4 | 中文联想词最少、最多几个字 |
| `laya.next_marks_per_page` * | 1 | 联想每页最多几个标点，0–10 |
| `laya.next_ngram_weight` / `next_ngram_pool` / `next_beam` * | 0.75 / 10 / 12 | 中文联想里 n-gram 的权重、取它的前几个词；搜索的宽度（1–32） |

`laya.continuation_weight`、`laya.continuation_rerank` 和 `laya.decoder_*` 只对以前的模型有效，现在的内置模型不用。

### 插件

| 字段 | 默认 | 说明 |
|------|------|------|
| `plugins.rank` / `compose` / `next` / `translate` / `voice` | 空 | 每一项用哪个插件（文件夹名），空 = 内置模型 |
| `plugins.translate_paused` / `voice_paused` | 空 | 翻译、语音关着时记住的插件 |
| `plugins.enable` | false | 有任何一项选了插件时为 true，由设置程序写 |
| `plugins.generation` | 0 | 由设置程序写，用来通知后台重启插件 |

### 隐私、更新和其他

| 字段 | 默认 | 说明 |
|------|------|------|
| `privacy.experience_program` / `collect_input` | false | 用户体验改进计划的两项 |
| `profile.enabled` | true | 个人主页统计 |
| `profile.keep_days` / `flush_seconds` * | 400 / 60 | 保留最近多少天（1–3660）、最多隔多少秒写一次盘（5–3600） |
| `profile.latency_bounds_ms` * | `[2, 5, 10, 20, 50, 100, 200, 500]` | 模型耗时统计的分段，改了以后旧的耗时数字作废 |
| `diagnostics.trace_mode` | `off` | 诊断日志：`off`、`error`、`normal`、`verbose`；“隐私”页的开关写 `normal`，见 [日志与追踪](observability.md) |
| `update.notify` | true | 有新版本时提醒我 |
| `startup.autostart` | true | 开机时自动启动 |
| `playground.mcp.enable` | false | 让 AI 调设置 |
| `playground.mcp.methods.<方法>` | | 每个方法的开关，见 [让 AI 调设置](settings-mcp.md#方法) |
| `playground.mcp.history_count` / `history_shown` / `changes_per_reply` * | 200 / 5 / 20 | 改动记录保留几次、先显示几条、每次再取几条 |
| `playground.mcp.settings_per_reply` / `changes_per_call` * | 60 / 20 | AI 一次最多列、改几项设置 |
| `playground.mcp.calls_per_minute` / `writes_per_minute` * | 120 / 60 | 每分钟最多调用、修改几次 |
| `playground.mcp.name_max_chars` * | 40 | AI 软件的名字最多留几个字 |
| `playground.uni.enable` | false | 高级模型 |
| `playground.uni.device` | 空 | 高级模型运行在哪：显卡的标识或 `cpu` |
| `playground.uni.cpu_threads` * | 4 | 在 CPU 上用几个线程（1–64，最多为逻辑处理器的一半） |
| `playground.uni.idle_seconds` * | 300 | 多少秒不用就退出模型（10–86400） |
| `playground.uni.min_gpu_memory_mb` * | 1500 | 显存不到这么多 MB 的显卡不列出 |
| `playground.uni.mixed.before_chars` / `after_chars` / `user_words` * | 512 / 128 / 10 | 混输：交给模型的光标前、后的字数，你自己的词的个数 |
| `playground.uni.common_word` * | 5000 | 导入的词表里的词，在内置词库里的词频到这个数就是常用词，不算你自己的词：不告诉模型，改错可以改；“我的词表”里的不受限制 |
| `playground.uni.mixed.dictionary_words` * | 5 | 混输：读音对得上的内置词库长词（4 个字以上），最多告诉模型几个（0–10）；连你自己的词一共最多 10 个 |
| `playground.uni.mixed.note_chars` * | 300 | 混输：按读音找到的记忆一共最多交给模型多少字（0–2560），全局记忆另算；越多，按 Tab 后等得越久 |
| `playground.uni.mixed.max_keys` * | 256 | 混输：一行最多打多少个键（16–256） |
| `playground.uni.mixed.timeout_ms` / `late_ms` * | 3000 / 60000 | 混输：等模型多少毫秒；模型还在载入时，多久以内的结果还会换上 |
| `playground.uni.mixed.note_ms` / `note_text_chars` * | 2000 / 128 | 混输：上文至少这么多字时，带着找到的记忆先等多少毫秒，没等到就不带它们再问一次；太慢时，之后上文这么长或更长都不再带 |
| `playground.uni.mixed.unsure` / `unsure_no_context` / `max_marks` * | 0.7 / 0.6 / 3 | 混输：把握低于多少画虚线（有上文、没有上文），一句最多画几处 |
| `playground.uni.mixed.english_bias` / `unknown_english` / `unknown_english_letter` * | -1 / -3 / -1.2 | 混输：一段字母当作英文的分数；词表里没有的词，起始分和每个字母的分 |
| `playground.uni.mixed.tie_band` / `tie_max` * | 1 / 3 | 混输：双拼和英文的分数差多少以内时两种读法都让模型试，一行最多几段（0–3） |
| `playground.uni.mixed.tie_ms` * | 500 | 混输：这些试读一共最多用几毫秒；模型写第一句就超过这个时间时不试（0–60000） |
| `playground.uni.mixed.fuzzy_cost` * | 2 | 混输：模糊音打开时，把一个音节换成勾选的另一种读音要扣多少分（0–20）；越小越容易换 |
| `playground.uni.mixed.changed_ms` * | 1200 | 混输：模型改过的词标出多少毫秒 |
| `playground.uni.correct.enable` | false | 改错 |
| `playground.uni.correct.max_chars` / `sentence_chars` * | 1000 / 256 | 选中的文字最多多少字（1–1000）；没选中时往光标前读多少字找这一句（16–1000） |
| `playground.uni.correct.before_chars` / `after_chars` * | 128 / 64 | 看要改的文字前面、后面多少个字（0–128），0 = 不看。前面的从一句的开头算起，整理时不看；一段停在句末或行末时才看后面的 |
| `playground.uni.correct.piece_chars` / `piece_timeout_ms` * | 128 / 10000 | 一次交给模型多少字（16–128，没有汉字时加倍）；一段最多等多少毫秒 |
| `playground.uni.correct.tidy_shorter` / `max_change_chars` / `max_changed_ratio` * | 2 / 4 / 0.3 | 整理后至少短几个字才用整理的结果（删掉的里还要有口头语、说了两遍的或改口）；改错一处最多几个字；改动超过这个比例就都不要（0 = 不看） |
| `playground.uni.correct.note_min_score` * | 8 | 用一段文字的读音去找记忆时最低的分数 |
| `playground.uni.correct.user_words` * | 5 | 读音和文字里某一处相同的你自己的词，最多告诉模型几个（0–10） |
| `playground.uni.correct.message_ms` * | 2000 | “没有要改的”等提示显示多少毫秒 |
| `playground.uni.memory.enable` | false | 记忆 |
| `playground.uni.memory.model_access` | read | 自动记忆：模型对记忆能做什么。`read` 只读，`add` 可新增，`edit` 可新增、修改和删除 |
| `playground.uni.memory.notes_per_prompt` / `prompt_chars` * | 10 / 2000 | 记忆：一次交给模型几条（全局的也算）、一共多少字；放不下时先去掉最不相关的 |
| `playground.uni.memory.found_per_prompt` * | 8 | 记忆：其中找出来的（不是全局的）最多几条（0–10） |
| `playground.uni.memory.min_score` / `k1` / `b` / `min_count` * | 5 / 1.2 / 0.75 / 1000 | 记忆：按打的键找时最低的分数、BM25 的两个参数、记忆不到多少条时按这么多条算 |
| `playground.uni.memory.max_notes` / `note_chars` * | 1000 / 256 | 记忆：最多几条（1–10000）、每条最多几个字 |
| `playground.uni.memory.max_global` / `global_chars` * | 5 / 1000 | 全局记忆：最多几条、一共多少字 |
| `playground.uni.memory.change_count` * | 50 | 自动记忆：留最近多少次改动 |
| `playground.uni.memory.auto_shown` * | 8 | 自动记忆：给模型看几条已有的记忆（0–8） |
| `playground.uni.memory.auto_idle_seconds` * | 30 | 自动记忆：停下多少秒后整理 |
| `playground.uni.memory.auto_min_chars` / `auto_max_chars` * | 10 / 512 | 自动记忆：少于多少字不整理、最多留多少字 |
| `playground.uni.memory.auto_max_tokens` / `auto_timeout_ms` * | 256 / 20000 | 自动记忆：模型最多写多少、最多等多少毫秒 |
| `playground.uni.memory.sure_add` / `sure_change` / `sure_delete` * | -1 / -0.7 / -1 | 自动记忆：把握（一条改动里最低的对数概率）低于多少时不新增、不更新、不删除 |
| `playground.uni.choice.enable` | false | 高级选词，`laya.rank` 开着时有效 |
| `playground.uni.choice.weight` * | 0.5 | 高级模型的分数占几成（0–1），其余是选词模型或插件的 |
| `playground.uni.choice.context_chars` / `after_chars` * | 256 / 16 | 看光标前（0–512）、光标后（0–128）多少个字 |
| `playground.uni.choice.user_words` * | 5 | 候选里你自己的词，最多告诉模型几个（0–10） |
| `playground.uni.choice.timeout_ms` / `slow_ms` * | 2000 / 400 | 一次最多等多少毫秒（100–10000，高级联想也用）；设备比 `slow_ms` 慢时设置页不建议打开 |
| `playground.uni.predict.enable` | false | 高级联想，`laya.next_words` 开着时有效 |
| `playground.uni.predict.weight` / `context_chars` / `after_chars` * | 0.5 / 512 / 16 | 占几成；看光标前（0–512）、光标后（0–128）多少个字 |
| `playground.uni.predict.pool` / `note_words` * | 30 / 40 | 联想模型提出几个词来打分（1–32）；最多再加几个记忆里的词（0–50） |
| `playground.uni.predict.user_words` * | 3 | 开头刚打出来的你自己的词，最多告诉模型几个（0–10） |
| `playground.uni.predict.note_text_chars` / `note_min_score` * | 64 / 5 | 用光标前多少个字的读音去找记忆（0–512）、最低的分数 |
| `playground.uni.predict.wait_ms` * | 200 | 上屏后最多等多少毫秒（0–1000），过了就用联想模型自己的列表 |
| `advanced.source2_ime_fix` * | true | CS2、Dota 2 等游戏里由游戏显示拼音和候选，见 [候选框](candidate-window.md#source-2-游戏issue-94) |
| `advanced.server_reply_timeout_ms` * | 2000 | 打字时最多等后台服务多少毫秒，200–10000。等的时候程序也停着 |

### 语言与每种输入方式的设置（`languages`、`methods`）

`languages` 决定轮换哪些语言和方式：

| 字段 | 说明 |
|---|---|
| `languages.cycle` | 勾选的语言，按轮换的顺序：`zh_hans`（简体）、`en`（英文）、`zh_hant`（繁体）、`mixed`（混输，总在最后，高级模型打开时才能用）。默认 `zh_hans`、`en` |
| `languages.<语言>.methods` | 这种语言勾选的方式，按轮换的顺序 |
| `languages.<语言>.order` | 设置里列出方式的顺序，包括没勾的 |
| `languages.zh_hant.input_style` | 繁体现在用的方式。简体和英文的在 `engine.input_style` 和 `english.word_mode` |
| `languages.zh_hant.variant` | 字形：`auto`、`generic`、`tw`、`hk`。`auto` 时注音用台湾、粤拼用香港，其他方式用 `auto_variant` |
| `languages.zh_hant.auto_variant` | 安装时按 Windows 的地区写的默认字形 |
| `languages.mixed.input_style` | 混输现在打哪一个：`zh_hans`、`en`、`zh_hant` |

`methods.<语言>.<方式>` 是每种方式自己的设置，例如 `methods.zh_hans.full.fuzzy_groups`。方式的 id：

- 简体：`full`、`shuangpin`、`wubi`；英文：`words`、`letters`；
- 繁体：`full`、`shuangpin`、`zhuyin`、`jyutping`、`wubi`、`table:cangjie5`、`table:cangjie3`、`table:quick3`、`table:array30`；
- 导入的码表：`table:<id>`。它们登记在顶层的 `shape_tables` 里，请用设置程序导入，不要手工添加。

拼音方式（`full`、`shuangpin`）：

| 字段 | 默认 | 说明 |
|---|---|---|
| `shuangpin_scheme`（只有双拼） | `xiaohe_shuangpin` | `microsoft_shuangpin`、`xiaohe_shuangpin`、`ziranma_shuangpin`、`sogou_shuangpin`、`abc_shuangpin`、`shoudao_shuangpin` 或 `custom:<id>` |
| `fuzzy_pinyin` / `fuzzy_groups` | true / `[]` | 模糊音的总开关和勾选的组：`z_zh` `c_ch` `s_sh` `n_l` `l_r` `f_h` `an_ang` `en_eng` `in_ing` `wang_huang` |
| `aux_code` | false | 辅助码选字 |
| `aux_code_scheme` | `components` | `components` 部件首字母、`wubi` 五笔 86、`strokes` 笔画、`user` 我的码表，或 `custom:<id>` |
| `aux_code_key` | `` ` `` | 引导键：`` ` `` 或 `/` |
| `aux_code_match` | `last` | 看哪个字：`last` 最后一个，`any` 任意一个 |
| `aux_code_show` | false | 单字候选后显示辅助码 |
| `aux_direct` / `aux_direct_sentence`（只有双拼） | false | 直接辅助码、句中直接辅助码 |
| `aux_gather_key`（只有双拼） | `/` | 聚拢键：`/`、`` ` `` 或 `,`，不能和引导键相同 |
| `tab_key` | `cycle` | `cycle` 切换候选，`lock` 锁定前面的字 |
| `shift_letter` | `english` | `english` 开始打英文，`capital` 直接打出大写字母 |
| `mixed_in_chinese` / `mixed_in_sentence` | true / false | 候选里出英文单词、中英混输（整句） |
| `mixed_space` | true | 中英之间加空格 |

英文的 `words`：`correction`（拼写纠错）、`auto_space`（自动添加空格），都默认 true。

注音 `zhuyin`：

| 字段 | 默认 | 可选 |
|---|---|---|
| `layout` | `dachen` | `dachen`、`eten`、`eten26`、`hsu`、`ibm`、`pinyin` |
| `mode` | `sentence` | `sentence` 整句式、`char` 逐字式 |
| `tone` | `optional` | `optional` 可以不打、`required` 一定要打 |
| `initials_only` | true | 只打声母 |
| `select_from` | `before` | 选字从 `before` 光标前、`after` 光标后 |
| `space` | `select` | `select` 选字、`commit` 上屏 |
| `esc` | `clear` | `clear` 清空整段、`close` 只关候选窗 |
| `tab_break` | false | Tab 断词 |

粤拼 `jyutping`：`initials_only`（true）、`lazy`（懒音容错，true）、`lazy_pairs`（`n_l` `ng_zero` `gw_g` `kw_k` `ng_n` `k_t` `ng_m`，默认全有）、
`colloquial_first`（粤语口语优先，false），以及上面的 `tab_key` 和 `shift_letter`。

混输 `methods.mixed`：`hans`（简体的方式，`full` 或 `shuangpin`，默认 `full`）、`en`（可以换到英文，true）、`hant`（繁体的方式，`full`、`zhuyin` 或 `jyutping`，默认 `zhuyin`）、
`space`（中英文之间加空格，true）、`expand_on_down`（横排时按 ↓ 展开更多词，true）。

码表（`wubi`、`table:<id>`）。内置五笔 86 的默认值如下，其他码表没写的项用码表文件自己的选项：

| 字段 | 默认 | 说明 |
|---|---|---|
| `name` | 空 | 显示的名字，只有导入的码表能改 |
| `max_code_len` | 4 | 最长码长，2–6 |
| `auto_commit_unique` | true | 满码唯一自动上屏 |
| `commit_on_overflow` | true | 满码后顶屏 |
| `commit_before_empty_code` | false | 空码前顶屏：再加一码就没有候选时，先上屏第一个候选 |
| `empty_code` | `hint` | 空码时：`clear` 清空、`hint` 提示、`keep` 保留 |
| `select_keys` | `digits` | `digits` 数字、`space_digits` 空格选第一个、`custom` 自定义 |
| `select_keys_custom` | 空 | 自定义的选字键，最多 10 个，不能和编码用的键重复 |
| `short_code_first` | true | 简码优先 |
| `words` | `words` | `words` 出词、`chars` 只出单字 |
| `code_hint` | false | 编码提示 |
| `pinyin_lookup` / `pinyin_lookup_key` | true / `` ` `` | 临时拼音和它的引导键 |

### 以前版本的字段

旧的配置文件可以直接用，读取时自动换算，保存时写成新的格式。

- 文件里没有 `methods` 时，各种方式的设置取以前的字段：`engine.shuangpin_scheme`、`engine.fuzzy_pinyin`、`engine.fuzzy_groups`、`engine.wubi_*`、
  `engine.auto_space`、`advanced.aux_code*`、`advanced.aux_direct`、`english.correction`、`english.mixed_*`。有了 `methods` 以后，改这些字段不起作用。
- `laya.enable` 换算成 `laya.rank` 和 `laya.compose`；`plugins.context_chars`、`laya.context_chars`、`learning.translator_context_chars` 换算成 `context.*`。
- 语言、标点和全角的状态存在数据文件夹的 `input_state.json` 里，`initial_state` 不再写入。

## 设置程序的命令行参数

| 参数 | 说明 |
|------|------|
| `--page <页>` | 打开后直接显示某一页：`input`、`general`、`skin`、`keys`、`dictionary`、`wordlists`、`phrases`、`voice`、`learning`、`models`、`advanced`、`playground`、`profile`、`privacy`、`update`、`about`（顺序同左边的列表） |
| `--panel dictionary` | 打开后直接显示“词库”页 |
| `--data <目录>` | 指定出厂数据目录，开发调试用 |
