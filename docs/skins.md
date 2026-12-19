# 皮肤

[English](skins.en.md) | **中文**

皮肤改变**候选框**的外观：颜色、间距、字体、背景图、选中项的图、编码行图标、阴影，以及框周围的小图片。
皮肤只是数据（一个 JSON 文件和几张图片），里面没有任何可执行的代码。设置窗口、任务栏菜单、语音浮窗和
字号不受皮肤影响。

## 使用皮肤

打开设置的“皮肤”页：

1. 点“导入…”，选择一个 `.zip` 皮肤包。导入时会先检查，有错误的皮肤不会装进去；皮肤
   放进用户皮肤文件夹 `%USERPROFILE%\zhiyi\skins\`（选了别的数据位置时是 `<数据位置>\zhiyi\skins\`），
   文件夹名就是皮肤的 id（小写字母、数字和 `. _ -`，最多 64 个字符；`con` 这样的设备名也不行，
   得到的是同一条“文件夹名只能用……”的提示）。已有同名皮肤时可以选择替换（旧的进回收站）或另存为新名字；
   只有真正的皮肤（名字一模一样、里面有 `skin.json` 的文件夹）会被替换，仅仅大小写不同的文件夹、
   链接或没有 `skin.json` 的文件夹不会被动，导入的皮肤改用新的 id。
2. 在列表里选中皮肤，点“使用”（或双击），候选框马上换上这个皮肤，不用再点“应用”。打开列表上面的
   “跟随系统的浅色 / 深色”时，“使用”换成“浅色时用”“深色时用”，见下面。
3. “重命名”改的是皮肤在列表里显示的名字，不改皮肤文件；“删除”把皮肤文件夹移到回收站；“刷新”重新读取
   列表（直接往皮肤文件夹里放了文件夹后用它）；“打开皮肤文件夹”打开上面的文件夹。

- 列表最前面的“知意浅色”和“知意深色”是内置外观，不能重命名或删除。选它们就回到内置主题。
- 皮肤只有一种外观：选中皮肤后候选框就是它的样子，没有“浅色 / 深色”之分。需要深色的皮肤，请做一个
  `base` 为 `moon_dark` 的皮肤（选中皮肤时，候选框的浅色 / 深色模式会随它的 `base`，语音浮窗等跟着一致）。
- 想随 Windows 的浅色 / 深色模式换皮肤：打开列表上面的“跟随系统的浅色 / 深色”（默认关），选中一个皮肤，
  点“浅色时用”或“深色时用”（`skin_light`、`skin_dark`）。默认浅色时用知意浅色、深色时用知意深色；列表用
  “浅色时”“深色时”标签标出两种模式各用哪个。系统切换模式时候选框跟着换。关掉开关时，候选框保持当前模式
  用的那个皮肤。
- “常规”页的“浅色 / 深色”只管设置窗口自己，不影响候选框。
- 皮肤给了间距等尺寸时，以皮肤为准；字号仍按你的设置。
- “词库”页的导出带上自己装的皮肤（`skins` 里的皮肤文件夹）；导入时本机已有同名皮肤的保留本机的。
  找不到所选皮肤时用内置主题。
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
| `apply <文件夹、id、@light 或 @dark>` | 启用；皮肤文件夹以外的会先复制进去；`@light` / `@dark` 是内置的浅色 / 深色 |
| `import <zip 或文件夹> [--id id] [--replace\|--rename]` | 检查后装进用户皮肤文件夹（zip、皮肤文件夹或 `skin.json` 都行）。id 已存在时默认失败并给出建议的新 id；`--replace` 把旧的移到回收站，`--rename` 自动换一个 id |
| `remove <id> [--reset]` | 把自己的皮肤移到回收站；正在使用的要加 `--reset`（先恢复内置外观） |
| `rename <id> <名称>` | 改皮肤在设置里显示的名称（不改 `skin.json`） |
| `reset [--light\|--dark]` | 恢复内置外观；不写时保持当前的浅色 / 深色 |
| `list [--json]` | 列出两个内置外观和已有皮肤，`*` 是正在用的 |
| `where` | 显示用户皮肤文件夹 |

退出码：0 正常（可以有警告），1 加了 `--strict` 且有警告，2 出错。只有 `apply`、`import`、`remove`、
`rename`、`reset` 和只写 id 的 `new` 会改动你的数据；其余命令可以对任意文件夹使用。`import` 只收
`skin.json`、PNG / JPEG 图片和短的说明文字（`.md`、`.txt`），其他文件（比如 zip 里的 `.exe`）不会写到
磁盘上，会告诉你忽略了几个。`remove` 和 `import --replace` 只把文件夹移到回收站，不会永久删除；而且只处理真正的皮肤：名字和 id
完全一致（大小写也一样）、不是链接、里面有 `skin.json` 的文件夹。自己建的 `Paper` 文件夹不会被
`remove paper` 动到（设置里的“删除”也一样）。`apply` 需要输入法后台服务正在运行。覆盖以前复制过的
同名皮肤时，被替换的文件保存在 `skins\.<id>.previous\`（以后依次是 `.<id>.previous-2`、`-3`…，不覆盖旧备份）。

制作过程是：**改文件 → `validate` → `preview` → 看图 → `apply`**。预览用的是输入法自己的绘制代码和
默认设置（默认字号），不需要启动输入法，也不改动任何设置：

- `sheet.png`：全部状态的拼图（横排、鼠标悬停、长编码、翻页、推荐项、竖排、只有编码、窗口在光标上方），
  每行一种状态，每列一个缩放比例；`base` 为 `moon_dark` 的皮肤放在深色示意文档上；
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
  }
}
```

### 顶层

| 键 | 说明 |
| --- | --- |
| `schema_version` | 必填，`1` |
| `name` | 必填，最多 40 个字符 |
| `name_en`、`version`、`author`、`description`、`license`、`$schema` | 可选 |
| `base` | 没给的颜色取自哪个内置主题：`moon_light`（默认）或 `moon_dark`。选中皮肤时，候选框的浅色 / 深色模式也设为它。取的是 1.8.0 以前这两个主题的颜色（之后内置外观改成了毛玻璃，皮肤不受影响，画出来和以前一样） |
| `glass` | 可选，`true` 时候选框放到系统模糊的背景上（Windows 10 1803 起的普通模糊，和内置外观一样；窗口按皮肤 `geometry.corner_radius` 的圆角裁剪，没写时按你的布局设置），`colors.background` 的不透明度就是盖在上面的那层颜色有多浓（不透明时浅色用 70%、深色用 75%）。透明效果关闭、高对比度、远程桌面、省电模式下没有毛玻璃，皮肤照原样画。默认 `false` |
| `candidate` | 候选框的外观（下面） |

合并顺序：`candidate` → `candidate.layouts.horizontal` / `vertical`（按候选排列）。对象逐键合并，其他值和
数组整个替换，`null` 表示去掉（回到默认）。

一个皮肤只有一种外观，没有浅色 / 深色版本：以前的 `variants` 键现在只给警告（“variants 已不再支持，
已忽略”）。想要浅色和深色两种，做两个皮肤，深色的写 `"base": "moon_dark"` 并把用到的颜色给全，再按
“使用皮肤”一节让它们随系统切换。

### candidate

- `font`：`{ "family": "字体名", "fallback": ["备选", …] }`，用第一个已安装的；字号不变。字体名要短于 32 个字符
  （Windows GDI 的限制）：更长的名字一律当作“没装”，只会得到“没有安装其中任何一个字体”的警告。比如
  “Bahnschrift SemiBold SemiCondensed”（34 个字符）不行，要写 GDI 截成的 31 个字符的名字
  “Bahnschrift SemiBold SemiConden”（“字体”设置里看到的也是这个名字）。
- `colors`：`#RGB`、`#RRGGBB`、`#RRGGBBAA` 或 `transparent`。**透明度写在最后**（`#RRGGBBAA`），不是 Android 的
  `#AARRGGBB`：`#80FF0000` 在这里是完全透明（透明度 `00`），什么也看不到。文字或背景用的颜色（`background`、
  `text`、`label`、`comment`、`preedit_text`、`highlight_*`、`hover_background` 等）写成透明度 `00` 时
  `validate` 会警告；真想要透明请写 `transparent`。`validate` 不检查文字和背景的对比度：每个颜色组合请在
  `preview` 的图里看一遍（深浅不同的背景上，文字都要读得清）。
  - 框：`background`、`border`
  - 候选：`text`、`label`（序号）、`comment`（注释和翻译）
  - 选中项：`highlight_background`、`highlight_text`、`highlight_label`、`highlight_comment`
  - 编码行：`preedit_text`、`preedit_separator`、`preedit_caret`。旧字段 `preedit_active_background` 和
    `preedit_active_border` 仍可读取，编码行不再画活动段底色和边框。
  - 其他：`hover_background`（鼠标悬停）、`divider`、`page_arrow`、`placeholder_text`、
    `recommend_start`、`recommend_end`（推荐项的星星、底色和渐变；请用皮肤的主色，别留默认的蓝紫）
- `geometry`（不给的项按你的布局设置）：`corner_radius` 0–32、`border_width` 0–4、
  `padding` {x, y} 0–300、`preedit_gap` 0–40、`candidate_gap` / `row_gap` / `label_gap` 0–60、
  `highlight_padding` {x, y} 0–24、`highlight_corner_radius` 0–16、`min_width` 0–2000、
  `max_width` 0–4000（0 为自动）。`row_gap` 是竖排的行距，也是横排按 ↓ 展开的候选面板里各行的行距。
- `expanded`：横排按 ↓ 展开的候选面板（#69），只有 `cell_min_width` 一项（0–400 DIP，格子的最小宽度；
  格子总能放下序号和三个汉字，不写或 0 就是这个宽度）。竖排没有这个面板，所以写在 `layouts.horizontal` 里，例如
  `"layouts": {"horizontal": {"expanded": {"cell_min_width": 72}}}`。面板的颜色、圆角等都跟横排候选框一样。
- `background_image`：`{ src, scale, slice, opacity }`。`slice` 是九宫格 `[上, 右, 下, 左]`，单位是
  图片像素，相对的两边加起来不能超过图片大小（192 像素宽的图，左右各 96 是最大的合法值，各 100 会报
  “切片超出图片大小”）；**不写 `slice` 就是把整张图拉伸铺满候选框**，四个角也跟着变形（`validate` 会警告）。
  `scale` 是每个 DIP 对应的图片像素数（1–4，按两倍大小画的图写 2）；不写或写错 `scale` 没有任何提示，
  只是图按像素原样画，边框比设计的粗几倍。请同时给一个接近图片的不透明 `colors.background`：部分场合只画颜色。
  图片的画法（做图和调参时要知道）见下面的“图片的细节”。
- `highlight_image`：`{ src, scale, slice }`，选中项的图；选中项同时是推荐项时也用这张图（推荐用图上的
  淡色底和星星表示）。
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
| `offset` | `[x, y]`，±1000；装饰最多伸出框外 800。同一布局里所有装饰的**面积之和**（每个的宽 × 高，单位 DIP²）不超过 1000×1000 = 100 万：三个 600×600 的装饰会在第三个报错，两个不会。给的 `width`/`height` 是“放进去”的大小，图片保持比例：正方形的图写 700×500 实际是 500×500 |
| `layer` | `top`（默认，盖在框上）或 `back`（框后面） |
| `opacity` | 0–1 |
| `layouts` | `["horizontal", "vertical"]` 的子集 |
| `placements` | `["below_caret", "above_caret"]` 的子集：窗口在光标下方 / 上方时显示 |
| `caret_overlap` | `hide`（默认）：会挡住正在输入的那一行时不显示；`keep`：照常显示 |

**装饰默认不挡正在输入的那一行。** 不写 `caret_overlap`（或写 `hide`）时，会挡住那一行的装饰不画。
候选框通常在那一行的**下方**，所以按默认锚点放在框上方的装饰这时不显示。“挡住那一行”只比较上下位置：
只要装饰的上下范围碰到输入行（再各留 2 像素）就不显示，**不看左右**，即使它离光标很远，也等于整条
屏幕宽的一条带（放在框侧面但上下范围碰到输入行的装饰也一样会被隐藏）。
把图片放在框的侧面或下面：`figure` 模板让人物站在框的右侧、和框底对齐（`anchor` 为 `bottom-right`、
`pivot` 为 `bottom-left`、`offset` 为 `[4, 0]`，高 56 DIP，比框矮），窗口在光标下方或上方时都显示，
也都不挡输入行。要挡住输入行必须明确写出来：`caret_overlap: keep` 让装饰照常显示，比如让人物“站”在
框的上沿（`anchor` 为 `top-right`、`pivot` 为 `bottom-right`、`offset` 为 `[-12, 6]`），它的脚会压住
输入行的右端。`placements` 可以给“窗口在光标上方”另一个位置。拿不到
可靠的光标位置时，装饰一律不显示。装饰不会被点到，也不改变候选框的位置，也不会为了躲开屏幕边缘而翻到
另一侧或挪位置：碰到屏幕边缘的装饰只是被**切掉**屏幕外的部分，整个都在屏幕外时才不显示
（`layout.json` 里的原因是 `off_screen`）。

### 图片的细节

- **圆角和边框盖在图上。** 背景图先按 `corner_radius` 裁成圆角，`border_width` 的边框线再画在图的上面。
  从模板建的皮肤带着 `corner_radius` 10、`border_width` 1 和模糊 12 的阴影，不改就一直在；没写
  `geometry` 的项则按用户自己的布局设置，可能也有圆角和边框。结果是图的四角被切掉、边上多一条浅线。
  要完整地显示图（比如带缺口的边框），把 `corner_radius` 和 `border_width` 都写成 0。
- **不透明度小于 1 时，图的透明部分被 `colors.background` 填上**（没写就用 `base` 主题的底色），整个框
  就变成不透明的、看起来更“实”（不是更透）。图片不透明度为 1 时图片下面不画背景色，图的透明部分
  能透出桌面。
- **阴影跟着背景图的轮廓走**：用框里显示的那张图的透明度（九宫格拉伸后；`opacity` 小于 1 时叠在
  `colors.background` 上；四角按 `corner_radius` 裁过），按 `offset` 移动再模糊。不透明度在一半以上的
  部分算作框本身：投下完整的阴影，阴影也不会从它下面透出来（和半透明的背景色一样）；更透明的部分投下的
  阴影更淡，直到没有。图上的缺口或镂空后面没有矩形阴影：透出的是桌面，以及图自己边缘的阴影。没有背景图
  时，阴影是候选框的圆角矩形。
- **翻页箭头算在内容里**：竖排候选框的 `< >` 箭头是候选下面单独的一行，整条 `padding.y` 都留在它下面
  （横排时箭头在候选那一行的末尾）。`padding` 和图的边框宽度（`slice` 除以 `scale`）互不相干：`padding`
  每一边都要不小于边框宽度，再加上 `highlight_padding`（选中项的底色比文字多出这么多），否则选中项和
  文字会压在图的边框上。模板的默认内边距（12 / 10）通常比较厚的边框小，请自己加大。
- **颜色要照顾整张图。** 文字颜色是固定的一种：图上深浅差别大的地方，总有一部分读不清。每个颜色组合用
  `preview` 在深浅不同的示意文档上看；选中项、编码行、翻页箭头也要看。
- **PNG 用非预乘的透明度**（普通的“直通”alpha）。透明像素底下的 RGB 值最好和相邻边缘的颜色一致：全黑的
  RGB 会在半透明边缘出现暗边。`validate` 不检查这些，也不会提醒装饰是不透明的 PNG 或 JPEG（JPEG 没有
  透明度，会画成一个矩形）。
- **按 EXIF 方向转正**（1–8，JPEG 的 EXIF 段或 PNG 的 `eXIf` 数据块）：图片按看图软件那样正着画，宽和高
  处处都按转过之后的算（`slice`、装饰本身的大小、`validate`、`preview`、大小限制）。ICC 配置和 gAMA 被
  忽略。APNG 只画第一帧。
- 同时给了 `width` 和 / 或 `height` 时，装饰和 `preedit_icon` 不再用 `scale`（大小只由给的宽、高和图片
  的比例决定）。
- `candidate.layouts.<排列>` 要放在 `candidate` 里面，写在最外层是不认识的键；它里面的 `decorations`
  **整个替换**列表，所以每一项都要有完整的 `id`、`src`，只写 `offset` 会报“需要图片路径”。

### 图片和限制

PNG 或 RGB 的 JPEG（不支持 CMYK、灰度 JPEG），每个不超过 4 MB、2048×2048，一个皮肤最多 16 个图片文件、
解码后合计 32 MB。`validate`、`preview`、`apply`、`import`（包括设置里的导入）和输入法都会把每张用到的
图片读完整：PNG 检查每个数据块的校验和，并把像素数据完整解压、核对大小；JPEG 检查段和扫描数据完整、
以结束标记收尾（扫描数据本身不逐个解码）。被截断或损坏的图片是错误，会指出图片的路径。
超过 4 MB 的文件即使没被 `skin.json` 用到也会让导入失败，错误里有文件名。
`.webp`、`.gif` 之类的路径得到的是“图片路径只能是……（.png/.jpg/.jpeg）”这条路径格式的错误，
不是图片类型的错误；图片总数、总大小这类合计错误没有 JSON 位置。
路径是皮肤文件夹内的相对路径（字母、数字、`._@-`，用 `/` 分隔），不能用 `..`、盘符
和链接。

## 行为说明

- 有背景图或半透明背景色时，候选框用逐像素透明窗口绘制，文字是灰度抗锯齿（不是 ClearType）。
- 高对比度模式下不用皮肤的颜色、图片、阴影和装饰（用系统颜色），皮肤的尺寸和字体仍然生效。图形加速不可用（改用 GDI 绘制）时只用颜色和尺寸；由应用进程自己显示的
  候选框同样只用颜色和尺寸。
- 修改正在使用的皮肤后，任意一次设置保存（或 `zhiyi-skin apply`）会重新读取。文件有错误时，本次运行中
  继续用上一次读到的版本；重启后用内置主题。
- 读取结果写在 `%LOCALAPPDATA%\zhiyi\skin_status.json`（选了数据位置时在 `<数据位置>\zhiyi\local\`），
  设置的“皮肤”页会显示问题。
- 如果输入法进程在解码或第一次画出皮肤图片的过程中结束了，下次启动后只用皮肤的颜色和尺寸（框是不透明的；
  原本要压在图片上的配色改用主题的颜色）；改动图片或重新选择皮肤后会再试。
