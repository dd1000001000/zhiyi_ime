# 输入方案包

双拼方案和辅助码方案用同一种格式：一个文件夹（或打成 zip），里面有一个 `scheme.json`，辅助码方案另有一个 `chars.tsv`。本文说明怎么写自己的方案。内置的六种双拼也是这样写的，在安装目录的 `data\schemes\shuangpin\<id>\scheme.json`，可以照着改。

只是想用现成的辅码表，不用自己写方案包，见[辅助码 · 导入码表](aux-code.md#导入码表)。

## 包的样子

```
my_shuangpin\              ← 文件夹名 = id
  scheme.json              ← 双拼只需要这一个文件
  LICENSE.txt              ← 可选

my_aux\
  scheme.json
  chars.tsv                ← 字 → 码
  LICENSE.txt              ← 可选
```

- **id** 以小写字母或数字开头，后面可以有小写字母、数字、`.`、`_`、`-`，最长 64 个字符，不能以 `.` 结尾，也不能是 `con`、`nul` 这类 Windows 设备名。清单里的 `id` 要和文件夹名相同。
- 包里的其他文件不会装入。

## 导入和管理

在设置的“语言与输入”页点“全拼”或“双拼”，在方案下拉框旁点“导入…”，选方案的 zip。检查通过后，方案会在下拉框里选中，按“应用”后生效。这种输入方式的“辅助码选字”关着时，导入的辅助码方案不会自动选上。

已经有同 id 的导入方案时，会问是替换它（旧的移到回收站），还是两个都留着（新的 id 后面加 `-2`、`-3`）。

选中的方案在下拉框下面展开它的说明、来源和检查结果，导入的方案可以在那里重新检查、重新导入、导出、打开文件夹或删除。“全部方案…”列出所有方案。删除正在使用的方案时，用它的输入方式都换回默认方案（小鹤双拼或部件首字母）。

也可以手动放文件，不经过设置：

1. 把文件夹放到 `%USERPROFILE%\zhiyi\schemes\shuangpin\<id>\`，辅助码方案放到 `schemes\aux_code\<id>\`。改过数据文件夹的，是那个文件夹下的 `schemes\`。
2. 在[配置文件](settings-guide.md#语言与每种输入方式的设置languagesmethods)里写上方案。导入的方案写成 `custom:<id>`，内置的直接写 id：

```json
{
  "methods": {
    "zh_hans": {
      "shuangpin": {
        "shuangpin_scheme": "custom:my_shuangpin",
        "aux_code_scheme": "custom:my_aux"
      }
    }
  }
}
```

改了文件之后，辅助码方案几秒内自动重新读入；双拼方案在下一次保存设置时重新读入。

方案读不出来时，双拼暂时用小鹤双拼，辅助码暂时不起作用，候选框会提示一次。配置不会改动。

## 用命令行检查

安装目录里有 `zhiyi-scheme.exe`。在 PowerShell 里这样检查一个方案包：

```powershell
$zhiyi = (Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\ZhiyiIME').InstallLocation
& "$zhiyi\zhiyi-scheme.exe" validate D:\my_shuangpin
```

| 命令 | 作用 |
| --- | --- |
| `validate <方案文件夹> [--builtin] [--syllables <文件>]` | 检查方案；没有错误时退出码是 0 |
| `compile <方案文件夹> --syllables <文件> --output <文件> [--order bundle\|by-syllable] [--builtin]` | 把双拼方案编译成拼写表 `.spellings.bin`，构建词典包时用 |

- 双拼方案会按输入法实际用的音节编译一遍，所以撞码、码太长、有音节打不出来，都能查出来。
- `--syllables` 是音节表：全拼的 `.spellings.bin`，或每行一个音节的文本。`validate` 不写时用安装目录的 `data\pinyin.spellings.bin`。
- `--builtin` 按内置方案的严格标准检查。

## 清单的公共字段

| 字段 | 必填 | 说明 |
|---|---|---|
| `schema_version` | 是 | 现在是 `1`；更大的版本不读，会提示需要新版知意 |
| `kind` | 是 | `shuangpin` 或 `aux_code` |
| `id` | 是 | 见上 |
| `name` / `name_en` | `name` 必填 | 中文名 1～40 字，英文名 1～80 字；没写 `name_en` 就用 `name` |
| `short_name` / `short_name_en` | 否 | 托盘菜单显示的短名，1～8 / 1～16 字；没写就用名字 |
| `version`、`author` | 否 | 只用来显示 |
| `license` | 否 | SPDX 表达式或文字，最长 80 字 |
| `source_url` | 否 | 只能是 `https://` |
| `description` / `description_en` | 否 | 最长 400 字 |
| `shuangpin` / `aux_code` | 写和 `kind` 对应的那一个 | 见下 |

- 不认识的字段会忽略并给出警告。`scheme.json` 最大 256 KB。
- 导入的方案能用的部分照用，问题写成警告。

## 双拼 `shuangpin`

例子（小鹤双拼的键位）：

```json
{
  "schema_version": 1,
  "kind": "shuangpin",
  "id": "my_xiaohe",
  "name": "我的小鹤",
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

| 字段 | 必填 | 说明 |
|---|---|---|
| `alphabet` | 是 | 用到的键：a–z，可以再加 `;`，不重复 |
| `initials` | 写了 `finals` 时必须有 zh、ch、sh | 声母 → 一个键。没写的单字母声母就是它自己 |
| `finals` | 否；不写时 `syllables` 要覆盖全部音节 | 韵母 → 一个键，或几个键的数组（`"ue": ["t", "v"]`）。没写的 `a e i o u v` 是它自己；没写的 `van`、`vn`、`ve` 用 `uan`、`un`、`ue` 的键 |
| `zero_initial` | 否 | 零声母音节的规则，见下 |
| `zero_initials` | 否 | 零声母音节 → 码或码的数组，逐条写；比 `zero_initial` 优先 |
| `final_aliases_by_initial` | 否 | 某个声母后的韵母可以换哪种写法。不写时，j、q、x、y 后的 `u`、`uan`、`ue`、`un` 也能用 ü 的键打；写 `{}` 表示不要 |
| `syllables` | 否 | 例外的音节 → 码或数组，整个替换算出来的码 |
| `expected_collisions` | 否 | 码 → 音节数组，声明有意让几个音节共用一个码 |
| `example` | 否 | 检查时会核对能不能打出来 |

编码规则：`syllables` 里有的音节用那里的码；零声母音节按下面的规则；其余是声母键加韵母键。每个码 1～2 个键，都在 `alphabet` 里，不能以 `;` 开头。模糊音自动生成，不用写。

`zero_initial` 的写法：

| `mode` | 规则 | 例子 |
|---|---|---|
| `explicit`（默认） | 不生成，全靠 `zero_initials` | — |
| `double_first` | 单字母韵母双击；两个字母的韵母用它本身，也可以用首字母加韵母键；三个字母的用首字母加韵母键 | 小鹤、自然码 |
| `first_plus_final` | 首字母加韵母键 | 拼音加加 |
| `fixed_key` | 固定键加韵母键，另写 `"key": "o"` | 智能ABC |

- 可以组合：`{"mode": "fixed_key", "key": "o", "also": "first_plus_final"}` 两套码都生成。
- `"keep_literal": true`：两个字母的零声母音节另外保留本身作码（ai → ai）。
- `er`：`finals` 里有 `er` 时，码是首键加 `finals.er`；没有时，`double_first` 和 `first_plus_final` 用 `er`，`fixed_key` 要在 `zero_initials` 里写。

导入的方案有音节没有码时：零声母音节按规则补上，其余的不超过全部音节的 5% 也能导入，只是打不出来，警告里会列出它们和要补的韵母。超过 5% 不能导入。

## 辅助码 `aux_code`

```json
{
  "schema_version": 1,
  "kind": "aux_code",
  "id": "my_aux",
  "name": "我的辅码",
  "aux_code": {
    "alphabet": "abcdefghijklmnopqrstuvwxyz",
    "max_code_len": 2,
    "data": "chars.tsv",
    "hint_column": true,
    "example": "张 = gc（弓 + 长）"
  }
}
```

| 字段 | 必填 | 说明 |
|---|---|---|
| `alphabet` | 是 | 码用到的字母，a–z 的一部分，如笔画的 `hspnz` |
| `max_code_len` | 是 | 1～24；更长的码会截短 |
| `data` | 是 | 只能是 `chars.tsv` |
| `root_initial_keys` | 否 | 字根的声母用哪个键，如 `{"zh": "v", "ch": "i", "sh": "u"}` |
| `match` | 否 | 只有 `prefix`：打出的字母是码的开头就算符合 |
| `suggested_match` | 否 | `last` 或 `any`，只在设置里提示 |
| `example` | 否 | 示例文字 |
| `hint_column` | 否 | `true` 表示 `chars.tsv` 第三列是拆分提示 |

`chars.tsv` 是 UTF-8 文本，`#` 开头的行是注释：

```
# 字<TAB>码1,码2[<TAB>提示]
张	gz,gc	弓长
长	zp,cp
```

- 第一列是一个汉字。兼容汉字会换成统一汉字并给出警告。
- 同一个字写几行会合并，先出现的码在前。每个字最多 16 个码。

内置的三种辅码也是这种包，在安装目录的 `data\auxcode\`，文件名是 `components.scheme.json`、`components.chars.tsv`、`components.LICENSE.txt`（`wubi`、`strokes` 同理），整个包以 GPL-3.0 发布。

只是想补几个字的码，不用改方案，见[我的码表](aux-code.md#我的码表)。
