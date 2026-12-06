# Skins

**English** | [中文](skins.md)

A skin changes how the **candidate window** looks: colors, spacing, font, a background picture, a
picture for the selected candidate, an icon on the preedit line, a shadow and small pictures around
the window. A skin is data only (one JSON file and a few pictures); it contains no code. The
settings window, the taskbar menu, the voice input overlay and the font size are not affected.

## Using a skin

1. Put the skin's folder into your skins folder, `%USERPROFILE%\zhiyi\skins\`
   (`<data location>\zhiyi\skins\` if you chose another data location). The folder holds a
   `skin.json`; its name is the skin's id.
2. In Settings, on the General page, pick it under Appearance > Skin and click Apply. "Open skins
   folder" opens that folder; click "Refresh" after adding a skin.

- The Light / Dark choice keeps working: a skin with a dark version uses it when Dark is chosen.
- Where a skin gives spacing and sizes, they win over yours; the font size stays your setting.
- "None" goes back to the built-in theme.
- Backups do not include the skins folder: copy it yourself when moving to another computer. When
  the chosen skin is missing, the built-in theme is used.
- Pictures in a skin may be under copyright; check where they come from before sharing or using them.

## Making a skin

The command line tool `zhiyi-skin.exe` is installed next to `zhiyi-server.exe`. The install folder
changes with each version; find it in PowerShell like this:

```powershell
$zhiyi = (Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\ZhiyiIME').InstallLocation
& "$zhiyi\zhiyi-skin.exe" help
```

| Command | What it does |
| --- | --- |
| `new <path or id> [--template basic\|figure]` | New skin from a template. A bare id goes into your skins folder; write `.\id` for the current folder |
| `validate <folder> [--json] [--strict]` | Check `skin.json` and the pictures |
| `preview <folder> [--out dir] [--dpi 100,150,200]` | Draw the window offscreen in many states (default `<folder>\.preview`) |
| `apply <folder or id>` | Use the skin; a folder from elsewhere is copied in first |
| `reset` | Back to the built-in theme |
| `list` | Installed skins, `*` marks the one in use |
| `where` | Your skins folder |

Exit codes: 0 fine (warnings allowed), 1 warnings with `--strict`, 2 error. Only `apply`, `reset`
and `new` with a bare id change your data; the other commands work on any folder. `apply` needs
the input method's background service to be running. When it replaces an earlier copy of a skin
with the same id, the replaced files are kept in `skins\.<id>.previous\` (then `.<id>.previous-2`, `-3`, ...; an earlier backup is never overwritten).

The loop is **edit → `validate` → `preview` → look → `apply`**. The preview uses the input method's
own drawing code and default settings (default font size); it does not need the input method to run
and changes no setting:

- `sheet.png`: all states (horizontal, hover, long preedit, page 2, recommended, vertical, preedit
  only, window above the caret, dark), a row per state and a column per scale;
- `<state>@<percent>.png`: single transparent pictures; `document.png`: the window over a stand-in
  document, the yellow band being the line you type on;
- `layout.json`: where the box, the window, the caret and every decoration are, and why a decoration
  is hidden.

The `AGENTS.md` in each template is written for AI coding agents: let the agent work in the skin's
folder. Material for skin and plugin authors (format, templates, agent skills) is also in
[zhiyi_ime_SDKs](https://github.com/dd1000001000/zhiyi_ime_SDKs).

## skin.json

UTF-8, at most 64 KB. The machine-readable format:
[data/skins/spec/skin.v1.json-schema.json](../data/skins/spec/skin.v1.json-schema.json).
Unknown keys give a warning and are ignored. Lengths are in DIP (pixels at 100 % scale).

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
  },
  "variants": { "dark": { "base": "moon_dark",
                          "candidate": { "colors": { "background": "#2A241D", "text": "#F0E6D6" } } } }
}
```

### Top level

| Key | Meaning |
| --- | --- |
| `schema_version` | Required, `1` |
| `name` | Required, at most 40 characters |
| `name_en`, `version`, `author`, `description`, `license`, `$schema` | Optional |
| `base` | The built-in theme that supplies colors you do not give: `moon_light` (default) or `moon_dark` |
| `candidate` | The look of the candidate window (below) |
| `variants.dark` | `{ "base", "candidate" }`, used when the theme is dark |

Merge order: `candidate` → `variants.dark.candidate` (dark only) → `candidate.layouts.horizontal` /
`vertical` (by candidate layout). Objects merge key by key, other values and arrays replace, `null`
removes (back to the default). The dark version inherits the light colors it does not override, so
give all of them.

### candidate

- `font`: `{ "family": "name", "fallback": ["other", …] }`, the first installed one; the size stays.
- `colors`: `#RGB`, `#RRGGBB`, `#RRGGBBAA` or `transparent`.
  - Box: `background`, `border`
  - Candidates: `text`, `label` (numbers), `comment` (comments and translations)
  - Selected: `highlight_background`, `highlight_text`, `highlight_label`, `highlight_comment`
  - Preedit line: `preedit_text`, `preedit_separator`, `preedit_caret`,
    `preedit_active_background`, `preedit_active_border`
  - Other: `hover_background`, `divider`, `page_arrow`, `placeholder_text`, `recommend_start`,
    `recommend_end` (the gradient of the recommended candidate)
- `geometry` (what you leave out follows the user's layout): `corner_radius` 0–32, `border_width`
  0–4, `padding` {x, y} 0–300, `preedit_gap` 0–40, `candidate_gap` / `row_gap` / `label_gap` 0–60,
  `highlight_padding` {x, y} 0–24, `highlight_corner_radius` 0–16, `min_width` 0–2000, `max_width`
  0–4000 (0: automatic).
- `background_image`: `{ src, scale, slice, opacity }`. `slice` is the nine-slice
  `[top, right, bottom, left]` in image pixels; `scale` is image pixels per DIP (1–4; 2 for art
  drawn at twice the size). Also give an opaque `colors.background` close to the picture: some
  places draw colors only. With opacity 1 no background color is painted under the picture.
- `highlight_image`: `{ src, scale, slice }`, for the selected candidate.
- `preedit_icon`: `{ src, scale, width, height, gap }`, left of the preedit line (at most 64 DIP).
- `shadow`: `{ color, blur 0–32, offset [x, y] (±16) }`.
- `decorations`: pictures around the box, at most 8 (below).

### Decorations

| Key | Meaning |
| --- | --- |
| `id`, `src` | Required |
| `scale`, `width`, `height` | One of width and height keeps the ratio; both: contained in that size |
| `anchor` | A point of the box: `top-left` `top` `top-right` (default) `left` `center` `right` `bottom-left` `bottom` `bottom-right` |
| `pivot` | The point of the picture put on the anchor; default the outer opposite (`top-right` gives `bottom-right`: the picture sits above the box) |
| `offset` | `[x, y]`, ±1000; a decoration may reach at most 800 beyond the box. The decorations of one layout may take at most 1000×1000 together (width × height, summed) |
| `layer` | `top` (default, over the box) or `back` (behind it) |
| `opacity` | 0–1 |
| `layouts` | A subset of `["horizontal", "vertical"]` |
| `placements` | A subset of `["below_caret", "above_caret"]`: shown when the window is below / above the caret |
| `caret_overlap` | `hide` (default): not drawn when it would cover the line being typed; `keep`: drawn anyway |

**Note**: the candidate window is usually **below** the line being typed, so a decoration above the
box (the default) would cover that line and is not shown then. Put the picture beside or below the
box, or give two positions with `placements` as the `figure` template does. When there is no
reliable caret position, decorations are hidden. They never take clicks and never move the window.

### Pictures and limits

PNG or RGB JPEG (no CMYK or grayscale JPEG), each at most 4 MB and 2048×2048, at most 16 picture
files and 32 MB decoded per skin. `validate`, `preview`, `apply` and the input method decode every
picture: one that cannot be decoded is an error. Paths are relative inside the skin folder (letters, digits,
`._@-`, `/` separators); no `..`, drive letters or links.

## Behavior

- With a background picture or a translucent background color the window is drawn with per-pixel
  alpha and its text is grayscale antialiased (not ClearType).
- High contrast mode uses no skin colors, pictures, shadow or decorations (the system colors are
  used); the skin's sizes and font still apply. Without hardware drawing (GDI) only colors and sizes are used,
  and so is the case for a candidate window an application's own process shows.
- After you change the skin in use, any saving of the settings (or `zhiyi-skin apply`) reads it
  again. While its files have errors, the version read before stays in use until restart; then the
  built-in theme is used.
- The result of loading is written to `%LOCALAPPDATA%\zhiyi\skin_status.json`
  (`<data location>\zhiyi\local\` with a chosen data location); the General page of Settings shows
  problems.
- If the input method's process ended while the skin's pictures were being decoded or first drawn,
  only its colors and sizes are used after the next start (in an opaque box; colors that were meant
  to lie on a picture give way to the theme's); changing the pictures or choosing the skin again
  tries once more.
