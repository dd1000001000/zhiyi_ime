# U 模式和 V 模式

先打 `v`，可以输入中文数字、日期、时间和算式的结果。先打 `u`，可以用笔画或部件打不认识的字。

## 怎么进入

- **全拼**：直接打 `u` 或 `v`。没有音节以它们开头，所以不冲突；`lv`、`nv` 里的 v 仍是 ü。
- **双拼、五笔和其他码表**：按 **Shift+U** 或 **Shift+V**。
- 注音和粤拼没有这两个模式。

删掉开头的 u 或 v 就退出，Esc 取消，回车上屏打的字母原样。两个开关在设置的“高级”页：“U 模式输入”“V 模式输入”，默认都开。

## V 模式

数字和符号都是输入，所以候选用 **a、b、c…** 选，空格选高亮的那个。打代码（`vu…`、`vgb…`）或函数名时，字母是输入，候选用空格选。

| 输入 | 候选 |
|---|---|
| `v123` | 一百二十三、壹佰贰拾叁、一二三、壹贰叁、一百二十三元、壹佰贰拾叁元整、CXXIII |
| `v123.45` | 一百二十三元四角五分、壹佰贰拾叁元肆角伍分、一百二十三点四五 …… |
| `v2026.10.31`（用 `-`、`/` 也行） | 2026年10月31日、二〇二六年十月三十一日、大写的日期、农历二〇二六年九月廿二、星期六 |
| `v10.31` | 10月31日、十月三十一日、大写的日期，然后是数字的写法 |
| `v12:34` | 十二时三十四分、12时34分、十二分三十四秒、12分34秒；`v8:05:09` 带秒 |
| `v1+2*3` | 7、1+2*3=7 |
| `vu6d3e` | 派（Unicode 码位） |
| `vgbc5c9` | 派（GB 18030 编码） |

- 数字最多按 16 位读，更长的只出逐位的写法。金额最多到分。罗马数字到 3999。
- 农历用 Windows 自带的日历，1903 以前的 Windows 10 不出农历。
- 算式可以用 `+ - * / ^`、括号、`!`（阶乘）、`%`（百分之）和常数 `pi`、`e`。除以 0 这类算不出的不出结果。
- 函数：`sqrt cbrt abs sin cos tan cot asin acos atan ln log lg exp floor ceil round`；可以有多个数的 `sum avg max min var stdev`；`pow(底, 指数)`、`log(底, x)`。三角函数按角度算，`sin(30)` 是 0.5；`var`、`stdev` 是样本方差和样本标准差。

## U 模式

候选后面写着读音，用数字键选。

- **笔画**：`h` 横、`s` 竖、`p` 撇、`n` 捺（点）、`z` 折，按笔顺打前几笔：`uspnp` 出“少”。
- **拆字**：按顺序打各部件的读音：`umumu` 出“林”“相”，`umumumu` 出“森”，`ushuishuishui` 出“淼”。
  偏旁按名称读：氵 shui、扌 shou、亻 ren、艹 cao、讠 yan、钅 jin、忄 xin、纟 si、阝 fu 或 er、刂 dao、礻 shi、衤 yi、犭 quan、辶 chuo、宀 mian、冖 mi、疒 bing、攵 wen、灬 huo 等。
- **混合**：部件也可以用它的前几笔代替：`uqips` 是“气”加一个以 丿丨 开头的部件，出“氚”“氘”。部件之间可以用 `'` 隔开。
- **符号**：`uu` 加缩写，和 `/` 菜单一样：`uudw` 单位、`uubd` 标点、`uusx` 数学、`uujt` 箭头、`uubq` 表情、`uuts` 特殊符号、`uuxh` 序号、`uuzm` 希腊字母。只打 `uu` 列出所有类别。

关掉“斜杠键打开符号输入”（“常规”页）后，也用 `uu` 打开符号菜单；双拼和五笔按 Shift+U 再按 `u`。

## 和其他功能

- 在全拼里打以 u、v 开头的英文单词（`very`、`user`、`update`），单词仍然会出现在前面。
- 字母词的读法打全时（`upan` → U盘，`vzhan` → V站），字母词排在最前面。
- 选中的结果不记入学习，字母词和平常的词一样会学习。
- 繁体下，V 模式的结果转成繁体（壹佰贰拾叁 → 壹佰貳拾叁），U 模式的结果不转。
- 以 u、v 开头的[快捷短语](custom-phrases.md)，在全拼里打不出来。

## 数据来源

U 模式的字表 `data/uv_chars.tsv` 由 `data/tools/build_uv_data.py` 生成：

- 笔画来自 [rime-stroke](https://github.com/rime/rime-stroke)（LGPL-3.0）；
- 拆字来自[汉语拆字字典](https://github.com/kfcd/chaizi)（CC BY 3.0）；
- 读音来自 [pinyin-data](https://github.com/mozillazg/pinyin-data)（MIT），偏旁名称由脚本补上；
- 字频来自拼音词库的单字。

许可证见 `THIRD_PARTY_NOTICES.txt`。

## 开发者

- `engine/include/cxxime/uv_mode.h`：两个模式的转换和查询，实现在 `v_mode.cc` 和 `u_mode.cc`。
- `engine/src/uv_mode_processor.cc`：按键。组合方式是 `CompositionScheme::kUvMode`。
- `engine/src/engine.cc` 的 `uv_mode_trigger`、`translate_uv_mode`：进入模式、出候选和翻页。
