# 皮肤

[English](skins.en.md) | **中文**

皮肤改变**候选框**的外观：颜色、间距、字体、背景图、选中项的图、编码行图标、阴影，以及框周围的小图片。
皮肤只有一个 JSON 文件和几张图片，没有可执行的代码。字号仍按你的设置；设置窗口和任务栏菜单不受皮肤影响。

## 使用皮肤

在“设置 > 皮肤”：

1. 点“导入…”，选一个 `.zip` 皮肤包。有错误的皮肤不会装进去。已有同名皮肤时，可以替换（旧的进回收站），也可以两个都留着。
2. 在列表里选中皮肤，点“使用”或双击，候选框马上换成它，不用点“应用”。

- **回到默认外观**：用列表最前面的“知意浅色”或“知意深色”。
- **随 Windows 的浅色 / 深色模式换**：打开“跟随系统的浅色 / 深色”（默认关），再选中皮肤点“浅色时用”或“深色时用”。
  没选过时，浅色用知意浅色，深色用知意深色。
- 一个皮肤只有一种外观。“常规”页的设置窗口主题只管设置窗口自己。
- 皮肤自带的间距、圆角等尺寸优先于你的设置。
- “重命名…”只改列表里显示的名字；“删除”把皮肤移到回收站；自己往皮肤文件夹里放了皮肤后点“刷新”。
- “词库”页导出的备份带上你装的皮肤；导入时，本机已有的同名皮肤保留本机的。
- 皮肤里的图片可能有版权，分享和使用前请确认来源。

皮肤装在 `%USERPROFILE%\zhiyi\skins\`（改了数据位置时是 `<数据位置>\zhiyi\skins\`），“打开皮肤文件夹”可以直接打开。

## 做一个皮肤

命令行工具 `zhiyi-skin.exe` 和 `zhiyi-server.exe` 装在一起。安装目录随版本变化，在 PowerShell 里这样找到它：

```powershell
$zhiyi = (Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\ZhiyiIME').InstallLocation
& "$zhiyi\zhiyi-skin.exe" help
```

过程是：**从模板新建 → 改文件 → `validate` → `preview` → 看图 → `apply`**。

```powershell
& "$zhiyi\zhiyi-skin.exe" new .\my-skin --template basic
& "$zhiyi\zhiyi-skin.exe" validate .\my-skin
& "$zhiyi\zhiyi-skin.exe" preview .\my-skin
& "$zhiyi\zhiyi-skin.exe" apply .\my-skin
```

模板里的 `AGENTS.md` 是写给 AI 编程助手的说明，让它在皮肤文件夹里工作即可。更多资料在
[zhiyi_ime_SDKs](https://github.com/dd1000001000/zhiyi_ime_SDKs)。

### 预览

`preview` 用知意自己的绘制代码和默认设置画图，不需要知意在运行，也不改动任何设置。结果默认在 `<文件夹>\.preview`：

- `sheet.png`：全部状态的拼图，先看它。每行一种状态，每列一个缩放比例；
- `<状态>@<缩放>.png`：单张透明图；`no-preedit` 是拼音显示在程序里、框里只有候选的样子；
- `document.png`：放在示意文档上的效果，黄色条是正在输入的那一行；
- `layout.json`：框、窗口、光标和每个装饰的位置，以及装饰没显示的原因。

### 命令

| 命令 | 作用 |
| --- | --- |
| `new <路径或 id> [--template basic\|figure]` | 从模板新建。只写 id 时建在用户皮肤文件夹，要建在当前目录写 `.\id` |
| `validate <文件夹或 id> [--json] [--strict]` | 检查 `skin.json` 和图片 |
| `preview <文件夹或 id> [--out 目录] [--dpi 100,150,200] [--strict]` | 画出各种状态的预览图 |
| `apply <文件夹、id、@light 或 @dark> [--strict]` | 启用；皮肤文件夹以外的会先复制进去；`@light` / `@dark` 是内置的浅色 / 深色。需要知意正在运行 |
| `import <zip、文件夹或 skin.json> [--id id] [--replace\|--rename]` | 检查后装进用户皮肤文件夹。id 已存在时默认失败；`--replace` 把旧的移到回收站，`--rename` 自动换一个 id |
| `remove <id> [--reset]` | 把自己的皮肤移到回收站；正在使用的要加 `--reset`，先恢复内置外观 |
| `rename <id> <名称>` | 改在设置里显示的名称，不改 `skin.json` |
| `reset [--light\|--dark]` | 恢复内置外观；不写时保持当前的浅色 / 深色 |
| `list [--json]` | 列出两个内置外观和已有皮肤，`*` 是正在用的 |
| `where` | 显示用户皮肤文件夹 |

退出码：0 正常（可以有警告），1 加了 `--strict` 且有警告，2 出错。

- 皮肤的 id 就是文件夹名：小写字母、数字和 `.`、`_`、`-`，以字母或数字开头，最多 64 个字符，不能用 `con` 这样的设备名。
- `import` 只收 `skin.json`、PNG / JPEG 图片和短的说明文字（`.md`、`.txt`），其他文件不会写到磁盘上。
- `remove` 和 `import --replace` 只动真正的皮肤：名字和 id 完全一致（大小写也一样）、不是链接、里面有 `skin.json` 的文件夹。
- `apply` 覆盖以前复制过的同名皮肤时，被替换的文件留在 `skins\.<id>.previous\`。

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
  }
}
```

### 顶层

| 键 | 说明 |
| --- | --- |
| `schema_version` | 必填，`1` |
| `name` | 必填，最多 40 个字符 |
| `name_en`、`version`、`author`、`description`、`license`、`$schema` | 可选 |
| `base` | 没给的颜色取自哪个基础主题：`moon_light`（默认）或 `moon_dark`。选中皮肤时，候选框和语音条的浅色 / 深色模式也设为它 |
| `glass` | 可选，默认 `false`。`true` 时候选框放在系统模糊的背景上（Windows 10 1803 起），见 [毛玻璃](#毛玻璃) |
| `candidate` | 候选框的外观（下面） |

想要浅色和深色两种，就做两个皮肤，深色的写 `"base": "moon_dark"` 并把用到的颜色给全。

### candidate

`candidate` 里可以有 `layouts.horizontal` 和 `layouts.vertical`，写只对横排或竖排有效的改动。对象逐键合并；其他值和数组整个替换；`null` 表示回到默认。

| 键 | 内容 |
| --- | --- |
| `font` | `{ "family": "字体名", "fallback": ["备选", …] }`，用第一个已安装的。字体名要短于 32 个字符，更长的写“字体”设置里显示的那个截短的名字 |
| `colors` | 颜色，见下 |
| `geometry` | 尺寸，见下；没写的按用户的布局设置 |
| `background_image` | `{ src, scale, slice, opacity }`，背景图 |
| `highlight_image` | `{ src, scale, slice }`，选中项的图 |
| `preedit_icon` | `{ src, scale, width, height, gap }`，编码行左边的小图标，宽高不超过 64；混输的窗口没有编码行，不显示它 |
| `shadow` | `{ color, blur, offset }`，`blur` 0–32，`offset` 是 `[x, y]`，±16 |
| `decorations` | 框周围的图片，最多 8 个，见 [装饰](#装饰) |
| `expanded` | 只写在 `layouts.horizontal` 里：`{ "cell_min_width": 0–400 }`，横排按 ↓ 展开的面板里格子的最小宽度，0 为自动 |

**颜色**写成 `#RGB`、`#RRGGBB`、`#RRGGBBAA` 或 `transparent`。透明度在最后，不是 Android 的 `#AARRGGBB`。

| 用在 | 键 |
| --- | --- |
| 框 | `background`、`border` |
| 候选 | `text`、`label`（序号）、`comment`（注释和翻译） |
| 选中项 | `highlight_background`、`highlight_text`、`highlight_label`、`highlight_comment` |
| 编码行 | `preedit_text`、`preedit_separator`、`preedit_caret` |
| 推荐项 | `recommend_start`、`recommend_end`（星星、底色和渐变） |
| 其他 | `hover_background`（鼠标悬停）、`divider`、`page_arrow`、`placeholder_text` |

`preedit_active_background` 和 `preedit_active_border` 仍可读取，但没有作用。
`validate` 不检查文字和背景的对比度，请在预览图里把每个颜色组合看一遍。

**尺寸**：

| 键 | 范围 |
| --- | --- |
| `corner_radius`、`border_width` | 0–32、0–4 |
| `padding` {x, y} | 0–300 |
| `highlight_padding` {x, y}、`highlight_corner_radius` | 0–24、0–16 |
| `preedit_gap` | 0–40 |
| `candidate_gap`、`row_gap`、`label_gap` | 0–60。`row_gap` 是竖排的行距，也是展开面板的行距 |
| `min_width`、`max_width` | 0–2000、0–4000（0 为自动） |

### 毛玻璃

`"glass": true` 时，`colors.background` 的不透明度决定盖在模糊背景上的颜色有多浓；写成不透明的颜色时，浅色用 70%、深色用 75%。
窗口按 `corner_radius` 的圆角裁剪。关了 Windows 的透明效果、高对比度、远程桌面或省电模式下没有毛玻璃，皮肤照原样画。

### 装饰

| 键 | 说明 |
| --- | --- |
| `id`、`src` | 必填 |
| `scale`、`width`、`height` | 只给宽或高时按比例；两个都给时放进这个大小里，图片保持比例 |
| `anchor` | 框上的点：`top-left` `top` `top-right`（默认）`left` `center` `right` `bottom-left` `bottom` `bottom-right` |
| `pivot` | 图片上哪个点对准 `anchor`；默认是外侧对角，例如 `top-right` 对应 `bottom-right`，图片在框的上方 |
| `offset` | `[x, y]`，±1000 |
| `layer` | `top`（默认，盖在框上）或 `back`（框后面） |
| `opacity` | 0–1 |
| `layouts` | `["horizontal", "vertical"]` 的子集 |
| `placements` | `["below_caret", "above_caret"]` 的子集：窗口在光标下方 / 上方时显示 |
| `caret_overlap` | `hide`（默认）：会挡住正在输入的那一行时不显示；`keep`：照常显示 |

- **默认不挡正在输入的那一行。** 候选框通常在那一行下方，所以放在框上方的装饰默认看不到。判断时只看上下位置，不看左右。
- 最稳妥的位置是框的侧面或下面。`figure` 模板让人物站在框的右侧、和框底对齐：`anchor` 为 `bottom-right`、`pivot` 为 `bottom-left`、
  `offset` 为 `[4, 0]`。
- 想让图片站在框的上沿、压住输入行，要写 `"caret_overlap": "keep"`。
- 拿不到可靠的光标位置时，装饰一律不显示。
- 装饰不会被点到，也不影响候选框的位置。碰到屏幕边缘时，屏幕外的部分被切掉。
- 装饰最多伸出框外 800。同一种排列里，所有装饰的面积（宽 × 高）之和不超过 1000×1000。
- `layouts.<排列>` 里的 `decorations` 整个替换列表，每一项都要写全 `id` 和 `src`。

### 图片

PNG 或 RGB 的 JPEG，每个不超过 4 MB、2048×2048；一个皮肤最多 16 个图片文件，解码后合计 32 MB。
路径是皮肤文件夹内的相对路径，只能用字母、数字、`._@-` 和 `/`，不能有 `..`、盘符和链接。截断或损坏的图片是错误。

- **`scale`** 是每个 DIP 对应的图片像素数（1–4）。按两倍大小画的图写 2；不写的话，图按像素原样画，边框会比设计的粗。
  给了 `width` 或 `height` 的装饰和图标不用 `scale`。
- **`slice`** 是九宫格 `[上, 右, 下, 左]`，单位是图片像素，相对两边之和不能超过图片大小。背景图不写 `slice` 时整张拉伸铺满，四个角会变形。
- **内边距要给够**：`padding` 每一边至少是图的边框宽度（`slice` 除以 `scale`）加上 `highlight_padding`，否则文字会压在图的边框上。
- **圆角和边框线盖在背景图上。** 想完整显示带边框的图，把 `corner_radius` 和 `border_width` 都写成 0。
- **同时给一个接近图片的不透明 `background` 颜色**：有些场合只画颜色，见 [行为说明](#行为说明)。
- 背景图的 `opacity` 小于 1 时，图的透明部分会填上背景色；等于 1 时，透明部分透出桌面。
- 阴影跟着背景图的轮廓走；没有背景图时，是候选框的圆角矩形。
- 图上深浅差别大时，总有一部分文字读不清，请在预览图里多看几种状态。
- PNG 用普通（非预乘）的透明度，透明像素的颜色最好和旁边的边缘一致，否则会有暗边。JPEG 没有透明度，做装饰会是一个矩形。
- 图片按 EXIF 方向转正，宽高按转过之后的算。忽略 ICC 配置；APNG 只画第一帧。

## 行为说明

- 有背景图或半透明背景色时，文字用灰度抗锯齿，不是 ClearType。
- 框的高度跟着内容走，不能设最小高度；想高一些就加大 `padding` 的 `y`。横排开着学习模式时会给翻译多留几行，用不到时候选在里面上下居中，
  高亮不会拉长。
- 高对比度模式下只用皮肤的尺寸和字体，颜色用系统的，不画图片、阴影和装饰。
- 图形加速不可用时，只用皮肤的颜色和尺寸。
- Windows 搜索框、以管理员身份运行的程序等，候选框由程序自己的进程画，皮肤的文件由服务端发给它。所有文件合计超过
  `style.local_skin_max_kb`（默认 8192 KB）的皮肤，在那里只用颜色和尺寸。更新前就打开的程序也是这样，重新打开后才有图片。
- 改了正在使用的皮肤后，保存一次设置，或运行 `zhiyi-skin apply`，就会重新读取。文件有错误时，继续用上一次读到的版本；重启后用内置外观。
  找不到所选的皮肤时也用内置外观。
- 问题显示在“设置 > 皮肤”页，也写在本机数据文件夹的 `skin_status.json`。
- 知意如果在解码或第一次画皮肤图片时异常退出，下次启动只用这个皮肤的颜色和尺寸；改动图片或重新选择皮肤后会再试。
