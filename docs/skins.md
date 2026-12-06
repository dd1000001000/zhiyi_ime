# 皮肤

[English](skins.en.md) | **中文**

皮肤改变**候选框**的外观：颜色、间距、字体、背景图、选中项的图、编码行图标、阴影，以及框周围的小图片。
皮肤只是数据（一个 JSON 文件和几张图片），里面没有任何可执行的代码。设置窗口、任务栏菜单、语音浮窗和
字号不受皮肤影响。

## 使用皮肤

1. 把皮肤文件夹放进用户皮肤文件夹 `%USERPROFILE%\zhiyi\skins\`（选了别的数据位置时是
   `<数据位置>\zhiyi\skins\`）。文件夹里要有 `skin.json`，文件夹名就是皮肤的 id。
2. 打开设置的“常规”页，在“外观”里的“皮肤”下拉框中选择它，点“应用”。“打开皮肤文件夹”可以打开上面的
   文件夹，放进新皮肤后点“刷新”。

- 浅色 / 深色单选框照常使用：皮肤带深色版本时，选“深色”就用深色版本。
- 皮肤给了间距等尺寸时，以皮肤为准；字号仍按你的设置。
- 选“无”回到内置主题。
- 备份与迁移不包含皮肤文件夹，换电脑时请一起复制 `skins` 文件夹；找不到所选皮肤时用内置主题。
- 皮肤里的图片可能有版权，分享和使用前请确认来源。

## 做一个皮肤

安装目录里带有命令行工具 `zhiyi-skin.exe`（和 `zhiyi-server.exe` 在一起）。安装目录随版本变化，
PowerShell 里可以这样找到它：

```powershell
$zhiyi = (Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\ZhiyiIME').InstallLocation
& "$zhiyi\zhiyi-skin.exe" help
```

| 命令 | 作用 |
| --- | --- |
| `new <路径或 id> [--template basic\|figure]` | 从模板新建。只写 id 时建在用户皮肤文件夹，要建在当前目录写 `.\id` |
| `validate <文件夹> [--json] [--strict]` | 检查 `skin.json` 和图片 |
| `preview <文件夹> [--out 目录] [--dpi 100,150,200]` | 离屏画出各种状态的预览图（默认到 `<文件夹>\.preview`） |
| `apply <文件夹或 id>` | 启用；皮肤文件夹以外的会先复制进去 |
| `reset` | 恢复内置主题 |
| `list` | 列出已有皮肤，`*` 是正在用的 |
| `where` | 显示用户皮肤文件夹 |

退出码：0 正常（可以有警告），1 加了 `--strict` 且有警告，2 出错。只有 `apply`、`reset` 和只写 id 的
`new` 会改动你的数据；其余命令可以对任意文件夹使用。`apply` 需要输入法后台服务正在运行。覆盖以前复制过的
同名皮肤时，被替换的文件保存在 `skins\.<id>.previous\`（以后依次是 `.<id>.previous-2`、`-3`…，不覆盖旧备份）。

制作过程是：**改文件 → `validate` → `preview` → 看图 → `apply`**。预览用的是输入法自己的绘制代码和
默认设置（默认字号），不需要启动输入法，也不改动任何设置：

- `sheet.png`：全部状态的拼图（横排、鼠标悬停、长编码、翻页、推荐项、竖排、只有编码、窗口在光标上方、
  深色），每行一种状态，每列一个缩放比例；
- `<状态>@<缩放>.png`：单张透明图；`document.png`：放在示意文档上的效果，黄色条是正在输入的那一行；
- `layout.json`：框、窗口、光标、每个装饰的位置，以及装饰没显示的原因。

模板里的 `AGENTS.md` 是写给 AI 编程助手的说明：让它在皮肤文件夹里工作即可。皮肤和插件的开发资料
（格式、模板、AI 技能）也放在 [zhiyi_ime_SDKs](https://github.com/dd1000001000/zhiyi_ime_SDKs)。

## skin.json

UTF-8，不超过 64 KB。机器可读的格式定义：
[data/skins/spec/skin.v1.json-schema.json](../data/skins/spec/skin.v1.json-schema.json)。
不认识的键只给警告并忽略。长度单位是 DIP（100% 缩放时的像素）。

```json
{
  "schema_version": 1,
  "name": "纸与墨",
  "base": "moon_light",
  "candidate": {
    "colors": { "background": "#FDF8EE", "text": "#3A3027", "highlight_background": "#B8651B",
                "highlight_text": "#FFFFFF" },
    "geometry": { "corner_radius": 10, "padding": { "x": 12, "y": 10 } },
    "shadow": { "color": "#00000030", "blur": 12, "offset": [0, 3] },
    "layouts": { "vertical": { "geometry": { "min_width": 200 } } }
  },
  "variants": { "dark": { "base": "moon_dark",
                          "candidate": { "colors": { "background": "#2A241D", "text": "#F0E6D6" } } } }
}
```

### 顶层

| 键 | 说明 |
| --- | --- |
| `schema_version` | 必填，`1` |
| `name` | 必填，最多 40 个字符 |
| `name_en`、`version`、`author`、`description`、`license`、`$schema` | 可选 |
| `base` | 没给的颜色取自哪个内置主题：`moon_light`（默认）或 `moon_dark` |
| `candidate` | 候选框的外观（下面） |
| `variants.dark` | `{ "base", "candidate" }`，主题为深色时使用 |

合并顺序：`candidate` → `variants.dark.candidate`（仅深色）→ `candidate.layouts.horizontal` /
`vertical`（按候选排列）。对象逐键合并，其他值和数组整个替换，`null` 表示去掉（回到默认）。
深色版本会继承没有覆盖的浅色颜色，所以做深色版本时颜色要给全。

### candidate

- `font`：`{ "family": "字体名", "fallback": ["备选", …] }`，用第一个已安装的；字号不变。
- `colors`：`#RGB`、`#RRGGBB`、`#RRGGBBAA` 或 `transparent`。
  - 框：`background`、`border`
  - 候选：`text`、`label`（序号）、`comment`（注释和翻译）
  - 选中项：`highlight_background`、`highlight_text`、`highlight_label`、`highlight_comment`
  - 编码行：`preedit_text`、`preedit_separator`、`preedit_caret`、`preedit_active_background`、
    `preedit_active_border`
  - 其他：`hover_background`（鼠标悬停）、`divider`、`page_arrow`、`placeholder_text`、
    `recommend_start`、`recommend_end`（推荐项的渐变）
- `geometry`（不给的项按你的布局设置）：`corner_radius` 0–32、`border_width` 0–4、
  `padding` {x, y} 0–300、`preedit_gap` 0–40、`candidate_gap` / `row_gap` / `label_gap` 0–60、
  `highlight_padding` {x, y} 0–24、`highlight_corner_radius` 0–16、`min_width` 0–2000、
  `max_width` 0–4000（0 为自动）。
- `background_image`：`{ src, scale, slice, opacity }`。`slice` 是九宫格 `[上, 右, 下, 左]`，单位是
  图片像素；`scale` 是每个 DIP 对应的图片像素数（1–4，按两倍大小画的图写 2）。请同时给一个接近图片的
  不透明 `colors.background`：部分场合只画颜色。图片不透明度为 1 时图片下面不画背景色。
- `highlight_image`：`{ src, scale, slice }`，选中项的图。
- `preedit_icon`：`{ src, scale, width, height, gap }`，编码行左边的小图标（不超过 64 DIP）。
- `shadow`：`{ color, blur 0–32, offset [x, y]（±16） }`。
- `decorations`：框周围的图片，最多 8 个（见下）。

### 装饰

| 键 | 说明 |
| --- | --- |
| `id`、`src` | 必填 |
| `scale`、`width`、`height` | 只给宽或高时按比例；两个都给时放进这个大小里 |
| `anchor` | 框上的点：`top-left` `top` `top-right`（默认）`left` `center` `right` `bottom-left` `bottom` `bottom-right` |
| `pivot` | 图片上哪个点对准 `anchor`；默认是外侧对角（如 `top-right` 对应 `bottom-right`，图片在框的上方） |
| `offset` | `[x, y]`，±1000；装饰最多伸出框外 800。同一布局里的装饰加起来（宽 × 高之和）最多 1000×1000 |
| `layer` | `top`（默认，盖在框上）或 `back`（框后面） |
| `opacity` | 0–1 |
| `layouts` | `["horizontal", "vertical"]` 的子集 |
| `placements` | `["below_caret", "above_caret"]` 的子集：窗口在光标下方 / 上方时显示 |
| `caret_overlap` | `hide`（默认）：会挡住正在输入的那一行时不显示；`keep`：照常显示 |

**注意**：候选框通常在正在输入的那一行**下方**，按默认值放在框上方的装饰这时会挡住那一行，因此不显示。
把图片放在框的侧面或下面，或者像 `figure` 模板那样用 `placements` 给两个位置。拿不到可靠的光标位置时，
装饰一律不显示。装饰不会被点到，也不改变候选框的位置。

### 图片和限制

PNG 或 RGB 的 JPEG（不支持 CMYK、灰度 JPEG），每个不超过 4 MB、2048×2048，一个皮肤最多 16 个图片文件、
解码后合计 32 MB。`validate`、`preview`、`apply` 和输入法都会实际解码每张图片，解不开的算错误。
路径是皮肤文件夹内的相对路径（字母、数字、`._@-`，用 `/` 分隔），不能用 `..`、盘符
和链接。

## 行为说明

- 有背景图或半透明背景色时，候选框用逐像素透明窗口绘制，文字是灰度抗锯齿（不是 ClearType）。
- 高对比度模式下不用皮肤的颜色、图片、阴影和装饰（用系统颜色），皮肤的尺寸和字体仍然生效。图形加速不可用（改用 GDI 绘制）时只用颜色和尺寸；由应用进程自己显示的
  候选框同样只用颜色和尺寸。
- 修改正在使用的皮肤后，任意一次设置保存（或 `zhiyi-skin apply`）会重新读取。文件有错误时，本次运行中
  继续用上一次读到的版本；重启后用内置主题。
- 读取结果写在 `%LOCALAPPDATA%\zhiyi\skin_status.json`（选了数据位置时在 `<数据位置>\zhiyi\local\`），
  设置的“常规”页会显示问题。
- 如果输入法进程在解码或第一次画出皮肤图片的过程中结束了，下次启动后只用皮肤的颜色和尺寸（框是不透明的；
  原本要压在图片上的配色改用主题的颜色）；改动图片或重新选择皮肤后会再试。
