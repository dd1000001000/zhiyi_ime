# Skins

**English** | [中文](skins.md)

A skin changes the look of the **candidate box**: colours, spacing, fonts, the background picture, the picture of the selected item, an
icon on the input line, the shadow, and small pictures around the box. A skin is one JSON file and a few pictures, without executable
code. The font size still follows your settings; the Settings window and the taskbar menu are not affected.

## Using a skin

In Settings > Skins:

1. Click "Import…" and choose a `.zip` skin package. A skin with errors is not installed. When a skin of that name already exists, you
   can replace it (the old one goes to the Recycle Bin) or keep both.
2. Select the skin in the list and click "Use", or double-click it. The candidate box changes at once; you need not click "Apply".

- **Back to the default look**: use "Zhiyi Light" or "Zhiyi Dark" at the top of the list.
- **Switch with Windows' light / dark mode**: turn on "Follow Windows' light / dark mode" (off by default), then select a skin and click
  "Use in light mode" or "Use in dark mode". Until you choose, light mode uses Zhiyi Light and dark mode Zhiyi Dark.
- A skin has one look only. The Settings window theme on the General page is for the Settings window itself.
- The spacing, corner radius and other sizes in a skin take priority over your settings.
- "Rename…" only changes the name in the list; "Delete" moves the skin to the Recycle Bin; click "Refresh" after you put a skin into the
  skins folder yourself.
- A backup exported on the Dictionary page includes the skins you installed. When it is imported, a skin of the same name already on the
  computer is kept as it is.
- Pictures in a skin may be protected by copyright; check where they come from before you share or use them.

Skins are in `%USERPROFILE%\zhiyi\skins\` (`<data location>\zhiyi\skins\` with another data location); "Open skins folder" opens it.

## Making a skin

The command-line tool `zhiyi-skin.exe` is installed next to `zhiyi-server.exe`. The install folder changes with the version; find it in
PowerShell like this:

```powershell
$zhiyi = (Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\ZhiyiIME').InstallLocation
& "$zhiyi\zhiyi-skin.exe" help
```

The steps: **new from a template → edit the files → `validate` → `preview` → look at the pictures → `apply`**.

```powershell
& "$zhiyi\zhiyi-skin.exe" new .\my-skin --template basic
& "$zhiyi\zhiyi-skin.exe" validate .\my-skin
& "$zhiyi\zhiyi-skin.exe" preview .\my-skin
& "$zhiyi\zhiyi-skin.exe" apply .\my-skin
```

`AGENTS.md` in the template tells an AI coding assistant how to do this; let it work in the skin's folder. There is more in
[zhiyi_ime_SDKs](https://github.com/dd1000001000/zhiyi_ime_SDKs).

### Preview

`preview` draws with Zhiyi's own drawing code and the default settings. Zhiyi need not be running, and no setting is changed. The result
goes to `<folder>\.preview` by default:

- `sheet.png`: all states in one picture; look at this first. One state per row, one scale per column;
- `<state>@<scale>.png`: single pictures with transparency; `no-preedit` is the box with the candidates alone, when the pinyin shows in the
  program;
- `document.png`: the box over a sample document; the yellow bar is the line being typed;
- `layout.json`: positions of the box, the window, the caret and every decoration, and why a decoration is not shown.

### Commands

| Command | What it does |
| --- | --- |
| `new <path or id> [--template basic\|figure]` | make a skin from a template. A bare id is made in your skins folder; write `.\id` for the current folder |
| `validate <folder or id> [--json] [--strict]` | check `skin.json` and the pictures |
| `preview <folder or id> [--out folder] [--dpi 100,150,200] [--strict]` | draw previews of all states |
| `apply <folder, id, @light or @dark> [--strict]` | use it; one outside the skins folder is copied there first; `@light` / `@dark` are the built-in looks. Zhiyi must be running |
| `import <zip, folder or skin.json> [--id id] [--replace\|--rename]` | check it and put it in your skins folder. Fails when the id exists; `--replace` moves the old one to the Recycle Bin, `--rename` picks another id |
| `remove <id> [--reset]` | move your own skin to the Recycle Bin; for the one in use add `--reset`, which goes back to a built-in look first |
| `rename <id> <name>` | change the name shown in Settings, not `skin.json` |
| `reset [--light\|--dark]` | back to a built-in look; without an option it stays light or dark as it is |
| `list [--json]` | list the two built-in looks and the skins, `*` marks the one in use |
| `where` | show your skins folder |

Exit codes: 0 fine (there may be warnings), 1 warnings with `--strict`, 2 an error.

- A skin's id is its folder name: lower-case letters, digits, `.`, `_` and `-`, starting with a letter or digit, 64 characters at most, and
  not a device name such as `con`.
- `import` only takes `skin.json`, PNG / JPEG pictures and short text files (`.md`, `.txt`); nothing else is written to disk.
- `remove` and `import --replace` only touch real skins: a folder whose name is exactly the id (same case), is not a link, and has a
  `skin.json` in it.
- When `apply` replaces a skin of that name copied before, the replaced files stay in `skins\.<id>.previous\`.

## skin.json

UTF-8, 64 KB at most. The machine-readable definition:
[data/skins/spec/skin.v1.json-schema.json](../data/skins/spec/skin.v1.json-schema.json).
Unknown keys only give a warning and are ignored. Lengths are in DIP (pixels at 100% scaling).

```json
{
  "schema_version": 1,
  "name": "Paper and ink",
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

### Top level

| Key | Meaning |
| --- | --- |
| `schema_version` | required, `1` |
| `name` | required, 40 characters at most |
| `name_en`, `version`, `author`, `description`, `license`, `$schema` | optional |
| `base` | the built-in theme that colours not given come from: `moon_light` (default) or `moon_dark`. Choosing the skin also sets the light / dark mode of the candidate box and the voice bar to it |
| `glass` | optional, default `false`. `true` puts the candidate box over a background blurred by Windows (Windows 10 1803 or later), see [Glass](#glass) |
| `candidate` | the look of the candidate box (below) |

For a light and a dark look, make two skins; give the dark one `"base": "moon_dark"` and all the colours it uses.

### candidate

`candidate` may have `layouts.horizontal` and `layouts.vertical` with changes for that layout only. Objects are merged key by key; other
values and arrays are replaced whole; `null` goes back to the default.

| Key | Contents |
| --- | --- |
| `font` | `{ "family": "name", "fallback": ["other", …] }`; the first one installed is used. A name must be shorter than 32 characters; for a longer one write the shortened name that the Windows font settings show |
| `colors` | colours, see below |
| `geometry` | sizes, see below; those not given follow the user's layout settings |
| `background_image` | `{ src, scale, slice, opacity }`, the background picture |
| `highlight_image` | `{ src, scale, slice }`, the picture of the selected item |
| `preedit_icon` | `{ src, scale, width, height, gap }`, a small icon left of the input line, 64 wide and high at most; the window of mixed typing has no input line and does not show it |
| `shadow` | `{ color, blur, offset }`; `blur` 0–32, `offset` is `[x, y]`, ±16 |
| `decorations` | pictures around the box, 8 at most, see [Decorations](#decorations) |
| `expanded` | only in `layouts.horizontal`: `{ "cell_min_width": 0–400 }`, the least width of a cell in the panel that Down opens in the horizontal layout; 0 is automatic |

**Colours** are `#RGB`, `#RRGGBB`, `#RRGGBBAA` or `transparent`. The opacity comes last, not first as in Android's `#AARRGGBB`.

| For | Keys |
| --- | --- |
| The box | `background`, `border` |
| Candidates | `text`, `label` (the number), `comment` (notes and translations) |
| The selected item | `highlight_background`, `highlight_text`, `highlight_label`, `highlight_comment` |
| The input line | `preedit_text`, `preedit_separator`, `preedit_caret` |
| The recommended item | `recommend_start`, `recommend_end` (star, tint and gradient) |
| Other | `hover_background` (under the mouse), `divider`, `page_arrow`, `placeholder_text` |

`preedit_active_background` and `preedit_active_border` are still read but have no effect. `validate` does not check the contrast of text
and background; look at every colour pair in the previews.

**Sizes**:

| Key | Range |
| --- | --- |
| `corner_radius`, `border_width` | 0–32, 0–4 |
| `padding` {x, y} | 0–300 |
| `highlight_padding` {x, y}, `highlight_corner_radius` | 0–24, 0–16 |
| `preedit_gap` | 0–40 |
| `candidate_gap`, `row_gap`, `label_gap` | 0–60. `row_gap` is the space between rows in the vertical layout and in the expanded panel |
| `min_width`, `max_width` | 0–2000, 0–4000 (0 is automatic) |

### Glass

With `"glass": true`, the opacity of `colors.background` says how strong the colour over the blurred background is; an opaque colour is
used at 70% (light) or 75% (dark). The window is cut to the rounded corners of `corner_radius`. There is no glass, and the skin is drawn as
it is, when Windows' transparency effects are off, and in high contrast, remote desktop or battery saver.

### Decorations

| Key | Meaning |
| --- | --- |
| `id`, `src` | required |
| `scale`, `width`, `height` | with only a width or a height the other follows; with both, the picture fits into that size and keeps its proportions |
| `anchor` | a point of the box: `top-left` `top` `top-right` (default) `left` `center` `right` `bottom-left` `bottom` `bottom-right` |
| `pivot` | the point of the picture placed on `anchor`; by default the one facing outward: `top-right` goes with `bottom-right`, the picture above the box |
| `offset` | `[x, y]`, ±1000 |
| `layer` | `top` (default, over the box) or `back` (behind it) |
| `opacity` | 0–1 |
| `layouts` | some of `["horizontal", "vertical"]` |
| `placements` | some of `["below_caret", "above_caret"]`: shown when the window is below / above the caret |
| `caret_overlap` | `hide` (default): not shown when it would cover the line being typed; `keep`: shown all the same |

- **By default nothing covers the line being typed.** The box is usually below that line, so a decoration above the box is not seen by
  default. Only the vertical position counts, not the horizontal one.
- The safest places are beside and below the box. The `figure` template puts a figure at the right of the box, its feet level with the
  bottom: `anchor` `bottom-right`, `pivot` `bottom-left`, `offset` `[4, 0]`.
- For a picture standing on the top edge, over the line being typed, write `"caret_overlap": "keep"`.
- When the caret's position is not known reliably, no decoration is shown.
- Decorations cannot be clicked and do not move the box. At the edge of the screen, the part outside is cut off.
- A decoration reaches 800 beyond the box at most. In one layout, the areas (width × height) of all decorations add up to 1000×1000 at most.
- `decorations` in `layouts.<layout>` replaces the whole list; every item needs its `id` and `src`.

### Pictures

PNG or RGB JPEG, 4 MB and 2048×2048 each at most; 16 picture files per skin at most, 32 MB in all once decoded. Paths are relative and
inside the skin's folder, with letters, digits, `._@-` and `/` only: no `..`, no drive letters, no links. A cut-off or damaged picture is an
error.

- **`scale`** is the picture's pixels per DIP (1–4). Write 2 for a picture drawn at double size; without it, the picture is drawn pixel for
  pixel, with thicker borders than designed. Decorations and icons with a `width` or `height` do not use `scale`.
- **`slice`** is a nine-patch `[top, right, bottom, left]` in picture pixels; opposite sides together may not be larger than the picture.
  Without `slice`, the background picture is stretched whole and its corners are distorted.
- **Leave enough padding**: each side of `padding` should be at least the width of the picture's border (`slice` divided by `scale`) plus
  `highlight_padding`, or the text runs over the border.
- **The rounded corners and the border line are drawn over the background picture.** To show a picture with its own border in full, set
  `corner_radius` and `border_width` to 0.
- **Also give an opaque `background` colour close to the picture**: sometimes only colours are drawn, see [How it behaves](#how-it-behaves).
- With the background picture's `opacity` under 1, its transparent parts are filled with the background colour; at 1, the desktop shows
  through them.
- The shadow follows the outline of the background picture, or the box's rounded rectangle when there is none.
- On a picture with both light and dark areas, some text is always hard to read; look at several states in the previews.
- PNG uses straight (not premultiplied) alpha; give transparent pixels the colour of the edge next to them, or dark fringes appear. JPEG has
  no transparency, so as a decoration it is a rectangle.
- Pictures are turned upright by their EXIF orientation, and sizes count after that. ICC profiles are ignored; of an APNG only the first
  frame is drawn.

## How it behaves

- With a background picture or a translucent background, text uses greyscale smoothing, not ClearType.
- The box is as tall as its contents and has no minimum height; for a taller one use a larger `padding` `y`. In the horizontal layout,
  learning mode keeps lines for translations; when they are not needed the candidates are centred in them and the highlight is not stretched.
- In high contrast mode only the skin's sizes and font are used, with the system's colours and without pictures, shadow and decorations.
- When graphics acceleration is not available, only the skin's colours and sizes are used.
- In the Windows search box, programs run as administrator and the like, the program's own process draws the box, with the skin's files sent
  by the server. A skin whose files add up to more than `style.local_skin_max_kb` (8192 KB by default) has only its colours and sizes there,
  and so do programs opened before the update until they are opened again.
- After you change the skin in use, save the settings once or run `zhiyi-skin apply` to read it again. If the files have errors, the version
  read last stays in use; after a restart it is the built-in look. A chosen skin that cannot be found also gives the built-in look.
- Problems are shown on Settings > Skins and written to `skin_status.json` in the local data folder.
- If Zhiyi crashes while decoding or first drawing a skin's pictures, it uses only the skin's colours and sizes at the next start, and tries
  again after the pictures change or the skin is chosen again.
