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
   later edits. `& $skin reset` goes back to the built-in theme.

Check in the preview: text and comments readable on every background (also the selected, hovered
and recommended candidates, in both light and dark), nothing covering text or the page arrows,
long candidates and the vertical layout, and no picture over the line being typed (the yellow band).

## What a skin can change (candidate window only)

- `font` (`family`, `fallback`): an installed font. The font **size** is the user's setting.
- `colors`: background, border, text, label, comment, the preedit line, the selected, hovered and
  recommended candidate, divider, page arrows, placeholder.
- `geometry` (DIP): corner radius, border width, padding, gaps, highlight padding and radius,
  minimum and maximum width.
- Pictures: `background_image` and `highlight_image` (nine-slice), `preedit_icon`, up to 8
  `decorations` around the box; and a `shadow`.
- `variants.dark` (used when the user's theme is dark) and `candidate.layouts.horizontal` /
  `vertical`. They are merged over `candidate`: objects merge, other values replace, `null` removes.

## What it cannot change

The settings window, the taskbar menu and indicator, the voice input overlay, the font size, the
candidate order and anything about behavior. No animation, no scripts, no network.

## Rules that are easy to get wrong

- `schema_version` is 1. The full format: the `$schema` in `skin.json`, and docs/skins.md in
  https://github.com/dd1000001000/zhiyi_ime.
- Colors are `#RGB`, `#RRGGBB`, `#RRGGBBAA` or `transparent`.
- The dark variant inherits every color you do not override: give all of them.
- Pictures: PNG or RGB JPEG inside this folder, relative paths with `/`, at most 4 MB and
  2048x2048 each, 16 files and 32 MB decoded in total. `scale` is source pixels per DIP (2 for art
  drawn at twice the size); `slice` is `[top, right, bottom, left]` in source pixels.
- The decorations of one layout may take at most 1000x1000 DIP together (width x height, summed).
- With `background_image`, also give an opaque `colors.background` close to the picture: some
  places draw colors only.
- A `background_image` or a translucent background makes the text grayscale instead of ClearType.
- Decorations are hidden when they would cover the line being typed. The window is usually BELOW
  that line, so a picture on top of the box (the default anchor) then never shows. Put it beside or
  below the box, and use `placements` to give another position for `above_caret`.
- High contrast mode shows no skin colors or pictures, by design (sizes and font still apply).
- Only use pictures the user may use; say where they come from in `author` and `license`.

## This template: a picture beside the box

`assets/figure.png` is a placeholder of flat shapes (128x128, `scale` 2, so 64x64 DIP) that shows
where a figure goes. Replace it with the user's artwork: a transparent PNG, drawn at twice the size
it should have, then set `height` (DIP). Crop empty margins, or adjust `offset` for them.

Two decorations use the same picture: `figure-below` hangs under the right end of the box (window
below the typed line, the usual case) and `figure-above` sits on top of it (window above the line,
near the bottom of the screen). Keep both, so the figure is visible either way.
