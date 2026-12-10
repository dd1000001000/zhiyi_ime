# Zhiyi IME skin: notes for AI agents (and people)

This folder is one skin for the Zhiyi IME (知意输入法) candidate window: `skin.json` plus pictures.
The folder name is the skin's id (`a-z 0-9 . _ -`). Skins are data only; nothing here runs.
这是知意输入法的一个候选框皮肤。和用户交流时用用户的语言。

## The tool

`zhiyi-skin.exe` is installed next to `zhiyi-server.exe`. The folder changes with each version;
find it like this (PowerShell):

```powershell
$zhiyi = (Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\ZhiyiIME').InstallLocation
$skin = Join-Path $zhiyi 'zhiyi-skin.exe'
& $skin help
```

On a Mac: the macOS version of Zhiyi IME is not released and there is no macOS `zhiyi-skin`. You
can edit `skin.json` and the pictures; a JSON Schema check does not read the pictures or check
every limit; `validate`, `preview` and `apply` need Windows. Say so, and do not report the skin
as checked.

## The loop

Run these in this folder, and repeat until the user is happy.

1. Edit `skin.json` (and the pictures).
2. `& $skin validate .` : exit code 0 means usable; 2 means errors, and the skin would not be used.
   Fix errors and read the warnings. `--json` gives them in a machine-readable form.
3. `& $skin preview .` : draws the candidate window offscreen with the input method's own code into
   `.preview\`. It changes nothing on the computer.
4. **Look at the pictures.** Open `.preview\sheet.png` (all states at 100, 150 and 200 %), then single
   `.preview\<state>@<percent>.png` files for details. `.preview\layout.json` gives the rectangle of
   the box, the window and every decoration, and why a decoration is hidden (`placement`,
   `caret_line`, `no_caret`, `off_screen`).
5. `& $skin apply .` : copies the skin to the user's skins folder and switches the input method to
   it. This changes the user's settings: do it only when the user asked for it. Run it again after
   later edits. `& $skin reset` goes back to the built-in look (`--light` or `--dark` chooses which).
   The user can also import the folder (or a .zip of it) on the 皮肤 / Skin page of the settings
   window.

Check in the preview: text and comments readable on every background (also the selected, hovered
and recommended candidates), nothing covering text or the page arrows,
long candidates and the vertical layout, and no picture over the line being typed (the yellow band).

## What a skin can change (candidate window only)

- `font` (`family`, `fallback`): an installed font. The font **size** is the user's setting.
- `colors`: background, border, text, label, comment, the preedit line, the selected, hovered and
  recommended candidate, divider, page arrows, placeholder.
- `geometry` (DIP): corner radius, border width, padding, gaps, highlight padding and radius,
  minimum and maximum width.
- Pictures: `background_image` and `highlight_image` (nine-slice), `preedit_icon`, up to 8
  `decorations` around the box; and a `shadow`.
- `candidate.layouts.horizontal` / `vertical`: merged over `candidate` for that layout (objects merge,
  other values replace, `null` removes).
- `glass` (top level, `true` / `false`): the box sits on the system's blur, tinted by
  `colors.background` as strongly as its alpha says. `preview` draws it without the blur.

## What it cannot change

The settings window, the taskbar menu and indicator, the voice input overlay, the font size, the
candidate order and anything about behavior. No animation, no scripts, no network.

## Rules that are easy to get wrong

- `schema_version` is 1. The full format: the `$schema` in `skin.json`, and docs/skins.md in
  https://github.com/dd1000001000/zhiyi_ime.
- Colors are `#RGB`, `#RRGGBB`, `#RRGGBBAA` or `transparent`. The alpha comes LAST: `#80FF0000` is
  a fully transparent red here (Android's `#AARRGGBB` order does not apply); `validate` warns about
  a text or background color with alpha `00`. Nothing checks contrast: look at the preview.
- A font family name must be shorter than 32 characters (a Windows limit); a longer one is always
  "not installed". Write the 31-character name Windows shows instead.
- Windows font names (`Microsoft YaHei`, `KaiTi`, `Consolas`) are not macOS fonts. For a skin
  that should also suit the coming macOS version (not released), add Mac families to `fallback`
  after the Windows ones: `PingFang SC`, `Songti SC`, `Kaiti SC`, `Menlo`.
- A skin is ONE look: there is no light/dark variant (a `variants` key is ignored with a warning;
  make a second skin for a second look). `base` (`moon_light` or `moon_dark`) says which built-in
  theme supplies the colors you do not give, and choosing the skin sets the input box's mode to it:
  for a dark skin write `"base": "moon_dark"` and give every color that matters.
- `recommend_start` and `recommend_end` are the gradient of the sparkle and of a recommended
  candidate: derive them from the skin's accent color (the highlight), not the default blue and
  purple. Without `highlight_image` a selected candidate that is also recommended is filled with
  that gradient instead of `highlight_background`: `highlight_text` must read on it too.
- Pictures: PNG or RGB JPEG inside this folder, relative paths with `/`, at most 4 MB and
  2048x2048 each, 16 files and 32 MB decoded in total; every picture is read completely, a cut-off
  or damaged one is an error. `scale` is source pixels per DIP (2 for art drawn at twice the size;
  a missing or wrong `scale` is not reported, the picture just comes out too big); `slice` is
  `[top, right, bottom, left]` in source pixels, and opposite sides together may not exceed the
  picture. Without `slice` the whole background picture is stretched, corners too (a warning).
  When a decoration or `preedit_icon` gives `width` or `height`, its `scale` is not used.
  Write `src` with the file's exact letter case and name the file `skin.json` in lower case:
  Windows does not mind, a case-sensitive file system does.
- EXIF orientation is honoured: a photo is drawn upright and its size is the turned one (`slice`
  too). ICC profiles and gAMA are ignored, so export pictures in sRGB (Display P3 exports and
  macOS screenshots look different). A DPI tag (144 dpi) does nothing: write `scale` 2. An APNG
  shows its first frame. PNG alpha is straight:
  keep the RGB under transparent pixels close to the edge colors, or edges get a dark fringe. A JPEG
  or an opaque PNG decoration is drawn as a rectangle (no warning).
- The decorations of one layout may take at most 1000x1000 DIP together: the AREAS (width x
  height of each) add up to at most one million DIP², so three of 600x600 fail, two do not.
- `candidate.layouts.<layout>` goes inside `candidate`; its `decorations` replace the whole list,
  so every entry needs its own `id` and `src`.
- The box picture is cut to `corner_radius` and the `border_width` line is drawn over it: set both
  to 0 to show a frame picture whole. The shadow follows the picture's outline (its alpha), or the
  rounded rectangle without a picture. With `opacity` below 1 the picture lies on
  `colors.background`, so the box turns opaque.
- The page arrows are part of the content (in a vertical window a row below the candidates, with
  the whole bottom padding below it). Give each side of `padding` at least the picture's frame width
  (`slice` / `scale`) plus `highlight_padding`, or the selected pill and the text overlap the frame.
- With `background_image`, also give an opaque `colors.background` close to the picture: some
  places draw colors only.
- A `background_image` or a translucent background makes the text grayscale instead of ClearType.
- By default a decoration never covers the line being typed: one that would is hidden
  (`caret_overlap` `hide`, the default). Only heights are compared, so the band is as wide as the
  screen. The window is usually BELOW that line, so a picture on top of the box (the default anchor)
  then never shows. Put it beside or below the box (the `figure` template stands beside it). Set
  `caret_overlap` to `keep` only when the user wants a picture over the typed line, such as a figure
  standing on the box's top edge. `placements` gives a decoration another position for
  `above_caret`. A decoration at a screen edge is cut there, never moved or flipped.
- High contrast mode shows no skin colors or pictures, by design (sizes and font still apply).
- Only use pictures the user may use; say where they come from in `author` and `license`.

## This template: a figure standing beside the box

`assets/figure.png` is a placeholder of flat shapes (128x128, `scale` 2, so 64x64 DIP) that shows
where a figure goes. Replace it with the user's artwork: a transparent PNG, drawn at twice the size
it should have, then set `height` (DIP). Crop empty margins, or adjust `offset` for them.

One decoration, `figure`, puts the bottom-left of the picture (`pivot`) on the bottom-right of the
box (`anchor`), 4 DIP to the right, so the figure stands beside the box on the same ground. It keeps
the default `caret_overlap` (`hide`): it never covers the line being typed, and because it is 56 DIP
high, lower than the box, it shows both when the window is below the typed line and when it is
above it, so no `placements` are needed. A taller figure would reach the typed line and be hidden
below it: keep `height` below the box's height (about 80 DIP at the default font size, less with a
smaller font), or move it down with `offset`. Only if the user wants the figure to stand ON the box's top edge, covering the right end
of the typed line, use `anchor` `top-right`, `pivot` `bottom-right`, `offset` `[-12, 6]` and
`caret_overlap` `keep`.
