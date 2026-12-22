# 输入方案包

知意输入法的双拼方案和辅助码方案用同一种格式写：一个文件夹（或打成 zip），里面一个 `scheme.json` 清单，辅助码方案另有一个 `chars.tsv` 码表。内置的六种双拼也是这样写的（安装目录 `data\schemes\shuangpin\<id>\scheme.json`），可以照着改。

## 包的样子

```
my_shuangpin\              ← 文件夹名 = id
  scheme.json              ← 清单 + 双拼键位（双拼只有这一个文件）
  LICENSE.txt              ← 可选

my_aux\
  scheme.json              ← 清单 + 辅码参数
  chars.tsv                ← 字 → 码
  LICENSE.txt              ← 可选
```

- **id**：小写字母、数字开头，之后可以有小写字母、数字、`.`、`_`、`-`，最长 64 个字符，不能以 `.` 结尾。清单里的 `id` 要和文件夹名相同。
- 导入的方案和内置方案分开：配置里内置方案写 id 本身（`xiaohe_shuangpin`），导入的写 `custom:<id>`。导入的方案可以和内置的同名，不会盖住内置的。
- 其他文件一律忽略。

## 先自己试一下

设置程序导入方案时（“语言与输入”页全拼、双拼面板里方案下拉旁的“导入…”）会检查方案包，逐条列出错误和警告。导入成功后，新方案会在点“导入…”的那个面板的下拉里选上（按“应用”保存），其他输入方式保持原来的方案；包里是另一类方案时，选上的是同一面板里那一类的下拉（比如在双拼方案旁导入了辅码方案，就选在这个双拼面板的“形码方案”里）；面板没有那一类的下拉（在全拼面板导入双拼方案）时，选上的是简体双拼的方案；那个面板的辅助码选字关着时，导入的辅码方案不选上（提示里会说），打开后再在“形码方案”里选。选中的方案会在下拉下面展开它自己的一块，列出清单里写的东西（双拼：零声母、ü、例子；辅码：码长、码元、说明、例子、拆分提示）和来源、检查结果，以及“重新检查”“重新导入…”“导出…”“打开文件夹”“删除…”；这些只显示，不能在设置里改。安装目录里还带有命令行工具
`zhiyi-scheme.exe`（和 `zhiyi-server.exe` 在一起）。安装目录随版本变化，PowerShell 里可以这样找到它并检查一个方案包：

```powershell
$zhiyi = (Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\ZhiyiIME').InstallLocation
& "$zhiyi\zhiyi-scheme.exe" validate D:\my_shuangpin
```

| 命令 | 作用 |
| --- | --- |
| `validate <方案文件夹> [--syllables <文件>]` | 检查 `scheme.json`（辅助码方案连 `chars.tsv` 一起）；没有错误时退出码是 0 |
| `compile <方案文件夹> --syllables <文件> --output <文件>` | 把双拼方案编译成输入法在内存里用的拼写表（`.spellings.bin`） |

`--syllables` 是音节表：一个 `.spellings.bin`（全拼拼写表），或每行一个音节的文本文件。`validate` 不写时用安装目录下的
`data\pinyin.spellings.bin`。

双拼方案会按输入法实际用的音节编译一遍，所以撞码、码太长这些问题在这里就能看到。

## 放到哪里

最简单的是在设置程序的“语言与输入”页，双拼或全拼的面板里点双拼方案或辅助码方案旁边的“导入…”，选方案的 zip：检查通过后方案装进去，并在下拉框里选中，按“应用”后生效。辅助码方案旁的“导入…”也能直接选码表文件（`字=码`、`字<Tab>码`、Rime `.dict.yaml`、CSV 等，#91），它先转换成这样一个辅码方案包（`scheme.json` 的 `converted_from` 记着原文件和格式）再照样检查、安装，格式见 [辅助码 · 导入码表](aux-code.md#导入码表)。同 id 的导入方案已经有了时会先问：替换它（旧的移到回收站），或者两个都留着（新的改叫 `<id>-2`、`<id>-3`…，名字后面加“ (2)”），或者不导入。

也可以手动放：导入的双拼方案放在 `%USERPROFILE%\zhiyi\schemes\shuangpin\<id>\`，辅助码方案放在 `schemes\aux_code\<id>\`（改过数据文件夹的，就是那个文件夹下的 `schemes\...`），然后在配置文件里写：

```json
{"engine": {"shuangpin_scheme": "custom:my_shuangpin"}, "advanced": {"aux_code_scheme": "custom:my_aux"}}
```

- 托盘菜单显示方案的短名（`short_name` / `short_name_en`，没写就用 `name`）。
- 方案读不出来（文件坏了、被删了、有错误）时，双拼改用小鹤双拼，辅助码暂时不起作用，配置不动；下一次打字时候选窗第一个候选后面会提示一次“方案读取失败”。设置页的下拉框里这个方案显示成“找不到：…”，不去动它的话保存时照原样写回。修好文件后再改一次任何设置，就会重新读。
- 改了 `scheme.json` 也一样：下一次设置变化时重新读。
- 在设置程序的方案管理里删除一个导入的方案时（“语言与输入”页方案那一块里的“删除…”，或“全部方案…”打开的总表），只要有一种输入方式还在用它（配置里有 `methods` 时，每种语言的全拼、双拼各有自己的 `methods.<语言>.<方式>.shuangpin_scheme` / `aux_code_scheme`，见[设置指南](settings-guide.md#语言与每种输入方式的设置languagesmethods)），它就算“正在用”：删除后所有用它的方式（连同老字段）一起改回默认方案（小鹤双拼 / 部件首字母），并立即写进配置。

## 清单的公共字段

| 字段 | 必填 | 说明 |
|---|---|---|
| `schema_version` | 是 | 现在是 `1`。比输入法认识的大时不读（“这个方案需要新版知意”） |
| `kind` | 是 | `shuangpin` 或 `aux_code` |
| `id` | 是 | 见上 |
| `name` / `name_en` | `name` 必填 | 中文名 1～40 字、英文名 1～80 字；没写 `name_en` 用 `name` |
| `short_name` / `short_name_en` | 否 | 托盘菜单用，1～8 / 1～16 字 |
| `version`、`author` | 否 | 只显示 |
| `license` | 否 | SPDX 表达式或文字，最长 80 字 |
| `source_url` | 否 | 只能是 `https://` |
| `description` / `description_en` | 否 | 最长 400 字 |
| `shuangpin` | kind 为 shuangpin 时必填 | 见下 |
| `aux_code` | kind 为 aux_code 时必填 | 见下 |

- 名字里的控制字符和不可见字符（含双向文字控制符）会被去掉。
- 不认识的字段给警告并忽略。`scheme.json` 最大 256 KB。
- 导入的方案检查得宽：能用的部分照用，问题写成警告；内置方案检查得严。双拼方案缺码的音节不超过 5% 时也能导入：零声母音节按规则补上码，其余的打不出来，警告里分开列出并写明要补哪个韵母。

## 双拼 `shuangpin`

| 字段 | 必填 | 说明 |
|---|---|---|
| `alphabet` | 是 | 用到的键：a–z，可以再加 `;`，不重复 |
| `initials` | 写了 `finals` 时 zh、ch、sh 必写 | 声母 → 一个键。单字母声母没写的就是它自己（`b` → `b`） |
| `finals` | 否（不写时 `syllables` 要覆盖全部音节） | 韵母 → 一个键，或几个键的数组（`"ue": ["t", "v"]`）。`a e i o u v` 没写的是它自己；`van`、`vn`、`ve` 没写的用 `uan`、`un`、`ue` 的键 |
| `zero_initial` | 否 | 零声母音节的规则，见下 |
| `zero_initials` | 否 | 零声母音节 → 码或码的数组，逐条写；比 `zero_initial` 优先 |
| `final_aliases_by_initial` | 否 | 某个声母后韵母换个写法再编码。不写时 j、q、x、y 后的 `u`、`uan`、`ue`、`un` 也能用 ü 的写法（`v`、`van`、`ve`、`vn`）；写 `{}` 表示不要 |
| `syllables` | 否 | 例外音节 → 码或数组，整个替换算出来的码 |
| `expected_collisions` | 否 | 码 → 音节数组，声明有意让几个音节共用一个码 |
| `example` | 否 | `{"text": "你好", "keys": "nihc"}`，检查时会核对能不能打出来 |

`zero_initial` 的写法：

| `mode` | 规则 | 例子 |
|---|---|---|
| `explicit` | 不生成，全靠 `zero_initials`（默认） | — |
| `double_first` | 单字母韵母双击；两个字母的韵母：本身，加上首字母 + 韵母的键；三个字母：首字母 + 韵母的键 | 小鹤、自然码 |
| `first_plus_final` | 首字母 + 韵母的键 | 拼音加加 |
| `fixed_key` | 固定键（`"key": "o"`）+ 韵母的键 | 智能ABC |

- 可以组合：`{"mode": "fixed_key", "key": "o", "also": "first_plus_final"}` 两套码都生成。
- `"keep_literal": true`：两个字母的零声母音节另外保留本身作码（ai → ai）。
- er：`finals` 里有 `er` 时，码 = 首键 + `finals.er`；没有时 `double_first`、`first_plus_final` 下是 `er`，`fixed_key` 下要在 `zero_initials` 里写。

编码规则：在 `syllables` 里的用它的码；零声母音节按上面的规则；其余取最长的声母，余下是韵母，码 = 声母键 + 韵母键。每个码 1～2 个键，都在 `alphabet` 里，不能以 `;` 开头。模糊音按输入法固定的规则自动生成，不用写。

例子（小鹤双拼，节选）：

```json
{
  "schema_version": 1,
  "kind": "shuangpin",
  "id": "my_xiaohe",
  "name": "我的小鹤",
  "short_name": "我的小鹤",
  "shuangpin": {
    "alphabet": "abcdefghijklmnopqrstuvwxyz",
    "initials": {"zh": "v", "ch": "i", "sh": "u"},
    "finals": {"ai": "d", "an": "j", "ang": "h", "ao": "c", "ei": "w", "en": "f", "eng": "g",
               "ia": "x", "ian": "m", "iang": "l", "iao": "n", "ie": "p", "in": "b", "ing": "k",
               "iong": "s", "iu": "q", "ong": "s", "ou": "z", "ua": "x", "uai": "k", "uan": "r",
               "uang": "l", "ue": "t", "ui": "v", "un": "y", "uo": "o"},
    "zero_initial": {"mode": "double_first"},
    "example": {"text": "你好", "keys": "nihc"}
  }
}
```

## 辅助码 `aux_code`

| 字段 | 必填 | 说明 |
|---|---|---|
| `alphabet` | 是 | 码用到的字母（a–z 的一部分），如笔画 `hspnz` |
| `max_code_len` | 是 | 1～24；码比它长时截短 |
| `data` | 是 | 只能是 `chars.tsv` |
| `root_initial_keys` | 否 | 字根按哪种声母键，如 `{"zh": "v", "ch": "i", "sh": "u"}` |
| `match` | 否 | 只有 `prefix`：打出的字母是码的开头就算命中 |
| `suggested_match` | 否 | `last` 或 `any`，只在设置里提示 |
| `example` | 否 | 示例文字，如 `"张 = gc（弓 + 长）"` |
| `hint_column` | 否 | `chars.tsv` 第三列是拆分提示 |

`chars.tsv`（UTF-8，`#` 开头是注释）：

```
# 字<TAB>码1,码2[<TAB>提示]
张	gz,gc	弓长
长	zp,cp
```

- 第一列是一个汉字；兼容汉字会折成统一汉字并给警告。
- 同一个字写几行会合并，先出现的码在前；每个字最多 16 个码。

内置的三种辅码（部件首字母、五笔 86、笔画）也是这种包（许可 GPL-3.0，数据来自雾凇拼音等，见 [辅助码](aux-code.md) 的数据来源），随安装包提供，放在安装目录的 `data\auxcode\`，文件名是平的：`components.scheme.json`、`components.chars.tsv`、`components.LICENSE.txt`（五笔、笔画同样）。导入的辅码方案（`custom:<id>`）输入法直接读它文件夹里的 `chars.tsv`。

自己补的码照旧写在辅码文件夹里：内置方案写 `aux_user.<id>.tsv`（如 `aux_user.components.tsv`），导入的方案写 `aux_user.custom_<id>.tsv`。

## 相关

- [辅助码](aux-code.md)
- [设置说明](settings-guide.md)
