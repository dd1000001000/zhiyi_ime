# Auxiliary codes

After the pinyin, press the **lead key** and type a few **shape-code** letters of the character you want: the candidates whose character has a code starting with those letters move to the front, and the other candidates with that reading follow in their usual order. Nothing is removed. It helps with syllables that have many characters (`ji`, `yi`, `zhang`) without paging.

Off by default; on the Languages & input page of Settings click full pinyin (or shuangpin), turn on "Aux codes" in its panel and choose the scheme under "Shape code" just below it; the lead key, "Which character", "Show the code after single-character candidates" and "My code table" are there too (since 1.9 each pinyin method has its own, settings `methods.<language>.<method>.aux_code*`; 1.8 had them on the General and Advanced pages as `advanced.aux_code*`). 中文：[辅助码](aux-code.md).

## Typing

```
zhang`gc    张 first (parts: 弓 g + 长 c, one of its initials g/c)
zhang`lz    章 first (立 l + 早 z)
zhang`xt    张 (Wubi 86: xtay; the first two or three keys work too)
ma`mz       马 (a single-part character: its initial m + its first stroke, turning z)
```

- The **lead key** is the backtick key `` ` `` by default, or the slash key `/`. Every letter after it is an aux code.
- **Uppercase letters work too**: right after the pinyin, hold Shift and type the code letters (uppercase), e.g. Xiaohe `uiR` = shi + aux r. The matching candidates come first, and page 1 ends with the sentence with the letter itself (e.g. 是R) for when you want the letter. The lead key and lowercase letters are the unambiguous way.
- Full pinyin (including abbreviations) and all six built-in shuangpin schemes all work the same, e.g. Xiaohe `vh`, lead key, `gc` gives 张.
- Words and long sentences work too: by default the **last character** is looked at (`shijian`mr` puts 时间 first: 间 = 门 + 日); a setting looks at **any character of the word** instead.
- After the lead key, the first three automatically composed sentences for each reading take priority. Once you type an aux code, the IME filters matches before ranking them. More matching sentences fill any remaining slots. Learned and pinned sentences are exempt.
- The aux letters are shown after the pinyin (the composition reads `zhang`gc`).
- A matching candidate shows the aux letters you typed in parentheses, only those, in the case you typed them: `shiR` gives 是(R) 时(R), `` shi`r `` gives 是(r); a word shows the letters alone, `shijianMR` gives 时间(MR). A candidate that already shows a fuzzy-pinyin reading keeps one pair of parentheses, the reading first: 是(shi · R) (when both do not fit, the aux letters alone). Candidates that do not match, the sentence with the letters themselves (是R) and the state where nothing matches show no aux letters (with "show the code after single-character candidates" on, such single characters still show their first code).

## Keys

| Key | What it does |
|---|---|
| Space, number keys | Commit a candidate (when something matches, the first one is a match) |
| Backspace | Delete the last aux letter; once they are gone, the next one deletes the lead key and you are back in plain pinyin |
| Enter | Commit the letters as typed (lead key and aux letters included, e.g. `zhang`gc`) |
| Esc | Cancel the whole input |
| `;`, `'`, the lead key again | Do nothing inside aux codes |

**When nothing matches**, the list stays (in its usual order) but greys, and Space, number keys and punctuation **commit nothing**, so a mistyped code never commits a wrong character; press Backspace and fix it. Enter still commits the typed letters, and clicking a candidate commits it.

While this is on, the lead key no longer commits `·` (backtick) or `/` while you type; outside of typing nothing changes.

## Shape codes

The switch and the scheme are in each pinyin method's panel on the Languages & input page of Settings (the "Aux codes" switch; once it is on, the "Shape code" row below it: the list and "Import..."; the chosen scheme opens its own block right below: code length, code keys, description and example, source and its manage buttons), with the lead key, which character, showing the code and my code table in that block too. Choose one under "Shape code":

| Scheme | Code | Examples |
|---|---|---|
| Initials of the parts (default) | the initials of the first and the last part's reading, 2 letters | 张 = 弓 + 长 = `gc` / `gz`; 名 = 夕 + 口 = `xk`; 春 = 龹 + 日 = `jr` |
| Wubi 86 | the full Wubi code; its first one, two or three keys work too | 张 = `xtay`; 章 = `ujj` |
| Strokes | the first 8 strokes: h horizontal, s vertical, p left-falling, n dot, z turning | 张 = `zhzphzn` |
| My code table | your own table `aux_user.tsv` (below) | |

Rules of the parts scheme:

- A part with several readings takes the initial of any of them (长 is `c` or `z`).
- **Single-part characters** (not split further, or made of single strokes only): the reading's initial plus the first stroke, put first. 马 = `mz`, 门 = `mn`, 一 = `yh`, 口 = `ks`.
- A character has at most 4 codes.

## The shape data

The shape data of the three built-in schemes comes with the installer (since 2026-12-08); nothing is downloaded. Each scheme is a scheme pack (`components.scheme.json` + `components.chars.tsv` + `components.LICENSE.txt`, the same for wubi and strokes, about 1.3 MB in all) in the program's `data\auxcode\` folder, updated with the program by the installer. Tick "Aux codes" and it works, fully offline.

- The line under the aux scheme in the panel shows the scheme's state: a built-in scheme "comes with the program"; an imported scheme shows its own state (ready / files changed / failed to load / files not there); "My code table" shows whether `aux_user.tsv` is there.
- When the built-in data is missing or broken (an incomplete install), that line says so; reinstall Zhiyi IME.
- Data an older version downloaded into `%USERPROFILE%\zhiyi\auxcode\` (`state.json`, `aux_chars.v<N>.tsv`, `licenses\` and the packs) is no longer used (the program's own data comes first); it is harmless and can be deleted by hand. Your own `aux_user*.tsv` in that folder keep working.
- A built-in scheme's block has "Code table" and "Export…": it shows the code table and exports it as a scheme pack (to make a scheme of your own from it and import that), but cannot delete it.

## My code table

Put your own tables into the `auxcode` folder ("Open folder" on the card); they are used with no other switch and read again a few seconds after a change:

| File | Use |
|---|---|
| `aux_user.tsv` | A scheme of its own, "My code table": used alone when it is the chosen shape code |
| `aux_user.components.tsv`, `aux_user.wubi.tsv`, `aux_user.strokes.tsv` | Codes added to that built-in scheme, after the built-in ones; `-code` takes this built-in code of the character away |

Format: UTF-8 (with or without a BOM), one character a line, `char<TAB>code1,code2`; a code is 1 to 6 letters a-z; lines starting with `#` are comments:

```
# my table
张	gc,zh
章	-wz,lz
```

Lines that do not parse are skipped; the card shows "N characters read, M lines skipped". We do not ship outside tables (Ziranma, Xiaohe shape codes and the like); use only tables you have the right to use.

## Settings

| Setting | Key | Default |
|---|---|---|
| Aux codes (the main switch: when off, "Show the code…" does nothing either) | `advanced.aux_code` | off |
| Shape code | `advanced.aux_code_scheme`: `components` `wubi` `strokes` `user`, or an imported `custom:<id>` | `components` |
| Lead key | `advanced.aux_code_key`: `` ` `` or `/` | `` ` `` |
| Which character | `advanced.aux_code_match`: `last` the last character, `any` any character | `last` |
| Show the code after single-character candidates | `advanced.aux_code_show`: a character's first code after it, also without aux codes typed | off |

Since 1.9 the settings window writes each pinyin method's own copy: `methods.<language>.<method>.` plus the name above without `advanced.` (such as `methods.zh_hans.full.aux_code_key`). The `advanced.*` keys above are 1.8's: while the config file has no `methods`, every method reads them.

- The lead key is a **physical key**: on German, French, Japanese and other keyboards it is the key where the US keyboard has the backtick or the slash; Settings shows the character it types on the current keyboard.
- "Shuangpin: code right after the syllables" was dropped on 2026-12-08 in favour of the uppercase letters above; `advanced.aux_code_direct` in a settings file is ignored and not written back.

## Uppercase letters

While typing pinyin, shuangpin or Wubi, Shift + a letter types an **uppercase letter**, a segment of its own (the composition reads `ni'hao'W`):

- **Aux codes off**: an uppercase letter is always the letter itself. The first candidate converts everything and keeps the letter (你好W); the others cover the first part only. Picking 你好 keeps composing, and then `W` offers only "W". Lowercase after the letter converts as usual: `nihaoWshijie` gives 你好W世界.
- **Aux codes on**: uppercase letters right after the code are first an aux code (matching candidates first; when nothing matches the list greys and Space commits nothing, as above), and page 1 ends with the sentence with the letter itself. An uppercase letter in the middle (`nihaoWshijie`) is still the letter itself.
- Enter commits the letters as typed, case kept. Shift + a letter outside of typing works as before.

## Sources

The shape data is generated by `data/tools/build_aux_data.py` in the repository: part splits from 漢語拆字字典 (kfcd/chaizi, CC BY 3.0), strokes from rime-stroke (LGPL-3.0), part readings from mozillazg/pinyin-data (MIT), Wubi from rime-wubi86-jidian (Apache-2.0), and the characters, frequencies and common readings from rime-ice (GPL-3.0); see `THIRD_PARTY_NOTICES.txt`.
