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

## Aux codes inside a sentence

After an aux code you can go on with the pinyin without committing first (#96). The code belongs to the character of the syllable before it, and only characters with that code come there:

```
zhen`jsxian            针线 (针 = js)
zhen`jzzi              镇子
wo`sgmen`rm            我们, a code for both characters
vf`jsxm                针线 (Xiaohe shuangpin)
zhen`j`zi              镇子: the code is not full, the lead key again ends it
```

- **When a code ends**: when it has the scheme's full length (2 letters for the built-in components scheme, 8 for strokes); or when no character's code goes on with the next letter, which then starts the next syllable; or when you press the lead key again. With Wubi, strokes, your own table and imported schemes without a fixed length, a code that is not full usually needs the lead key again.
- A sentence can have several codes, and one more at its end. Words, sentences, candidates for a part of the input and the sentences the model writes all keep to them; what does not match is not listed. Full pinyin and every shuangpin scheme, Simplified and Traditional alike.
- A code inside a sentence always belongs to the one character before it, whatever "Which character" is set to.
- Picking the first words keeps the codes after them. Only the pinyin is learned, as without codes.
- With codes inside, no English words, emoji, custom phrases or dates are listed and the pinyin is not corrected.
- Uppercase letters (Shift) inside a sentence stay letters; only at the end are they an aux code.
- The shuangpin gather key works inside a sentence too: `vfjs/xm` (see [Shuangpin direct aux codes](#shuangpin-direct-aux-codes)).

## Correcting one character afterwards

When a character of the finished sentence is wrong, move the cursor into its pinyin (or right after it), press the lead key and type its code (#96):

```
tabumianzaixiang gives 他不免在想, the cursor in ta, `n      ta`nbumianzaixiang, 她不免在想
```

- The cursor need not be at the syllable's end; at the very front the code is the first character's. The highlighted candidate tells where each character's pinyin ends.
- `Ctrl+Left` and `Ctrl+Right` go one character back or on (in every pinyin method, also without aux codes); with nothing being typed the program gets them as usual.
- The code ends when it is full, with the lead key again, or with a letter no code goes on with. The cursor is then back at the end: go on typing, or press Space.
- A code the character already has is replaced.
- **While you correct, only that character changes**: in the candidates for the whole sentence the other characters stay as in the highlighted sentence when the lead key was pressed. So each wrong character needs its own correction. Candidates for the first few characters are not limited and can be picked as usual.
- **When you type on, only the corrected characters stay**: once you type more pinyin (or delete some), a corrected character remains the very one on screen, not another with the same code; the other characters are free again and are composed anew with the new letters, as in ordinary typing. Several corrected characters all stay. They also stay when Backspace deletes the letters typed after them; Backspace into a character's code lets that one go.
- While the last syllable is unfinished (`gu` giving 瓜) the last character is not fixed. When no sentence has both the code and the other characters, the others may change; when no sentence can hold a corrected character (its pinyin was changed, say), only the code counts.
- Backspace right after goes back into the code; with its letters and the lead key gone, the sentence is what it was, the old code included.
- With the cursor at the end the code is the last character's, as before, and when you type on any character with that code may stand there. The gather key works at the end only.
- A part locked with Tab (the "Tab key" setting) has to be let go with Backspace first. Codes are locked with their characters and come back with them.

## Keys

| Key | What it does |
|---|---|
| Space, number keys | Commit a candidate (when something matches, the first one is a match) |
| Letters | After a full code the next letter starts the next syllable (with Shift too, read as lower case) |
| Backspace | Delete the letter before the cursor, of a code inside the sentence too; once a code's letters are gone, the next one deletes the lead key and you are back in plain pinyin |
| `←`, Home | Move the cursor back into the pinyin; the code stays. The lead key then [corrects the character there](#correcting-one-character-afterwards) |
| `Ctrl+Left`, `Ctrl+Right` | Go one character back or on in the pinyin |
| Enter | Commit the letters as typed (lead key and aux letters included, e.g. `zhang`gc`) |
| Esc | Cancel the whole input |
| The lead key again | Ends the code, so you can go on with the pinyin; does nothing before the first code letter |
| `;`, `'` | Do nothing inside aux codes |

**When nothing matches**, the list stays (in its usual order) but greys, and Space, number keys and punctuation **commit nothing**, so a mistyped code never commits a wrong character; press Backspace and fix it. Enter still commits the typed letters, and clicking a candidate commits it. The same when no character has a code inside the sentence: the text from the last code on takes the error colour, and only the parts before the code that fails are listed (greyed).

While this is on, the lead key no longer commits `·` (backtick) or `/` while you type; outside of typing nothing changes.

## Shuangpin direct aux codes

Shuangpin only (#93), off by default. When on, aux codes work without the lead key. The examples below are Xiaohe shuangpin with the Xiaohe shape aux codes (the imported Xiaohe shape table: 镇 = jb, 针 = ju):

```
vfj        Xiaohe vf = zhen, the extra j is an aux code: the usual first candidate stays, 镇(j) and 针(j) come 2nd and 3rd
vfjb/      two letters, then the gather key: vf + aux jb, only the matching characters first (镇)
wovfjb/    after a sentence too: the last syllable takes the two letters (我镇)
```

- **One letter**: with an odd number of keys the last letter is also read as an aux code (the keys before it as shuangpin). The usual reading's first candidate stays first; the aux reading's best 1-2 candidates (characters or words) go 2nd and 3rd; the rest as before, so plain typing keeps its first candidate. Picking one of them takes all the keys. Only the last letter: for a syllable inside a sentence use the lead key, the gather key, or [direct aux codes in sentences](#direct-aux-codes-in-sentences) below.
- **Two letters + gather key**: the gather key is the slash `/` by default, the backtick `` ` `` when the lead key is `/`; it can also be the comma `,`, and is never the lead key. It needs two letters (the code) and at least two shuangpin keys before them; then it works as the lead key does: matches first, greyed and Space commits nothing when none match. Backspace puts the two letters back into the code, Enter commits what was typed (`vfjb/`), more letters are the next syllable (`vfjb/zi`). Anywhere else the key does what it did.
- **The comma as the gather key**: it gathers only in the places above; elsewhere it commits and types a comma as always. But a comma after four or more keys of ordinary shuangpin (two syllables) gathers too; when nothing matches, the list greys and Backspace goes back. After a gathered code with matches, and after an aux code typed with the lead key, a comma commits the candidate and types a comma.
- A custom phrase's code may end in the gather key (`jmzz/`): it is offered when the gather key is pressed after `jmzz`, before the matching characters, and never for `jmzz` alone. The phrase file always writes `/`, whichever key is set ([custom phrases](custom-phrases.md#以聚拢键结尾的编码), in Chinese).
- `;` is never an aux letter (a final in Microsoft and Sogou shuangpin); an input that already has the lead key or uppercase aux letters gets no direct reading.
- The aux scheme chosen in Settings is used. Two-letter schemes (Xiaohe shape, Ziranma aux and others, added with "Import…") work best; the built-in components scheme works too; Wubi and strokes have codes of any length and are not recommended.
- The extra reading on each odd key takes at most `advanced.aux_direct_budget_ms` ms (8); past it that key shows the usual page. Past `advanced.aux_direct_max_keys` keys (15) there is no extra reading (long sentences rarely finish it in time and rarely change the page).

### Direct aux codes in sentences

A switch of its own below "Direct aux codes" (#96, `advanced.aux_direct_sentence`), off by default; it needs both "Aux codes" and "Direct aux codes" on. When on, an aux letter may also follow a syllable's shuangpin inside the sentence, with no marker. The examples are Xiaohe shuangpin with the components scheme:

```
vfjxm      vf + aux j, xm: 针线(j)
wosmf      wo + aux s, mf: 我们(s)
wosmfr     one letter for each of two characters: 我们(sr)
```

- **The first candidate never changes**: the keys are read as plain shuangpin first, and that reading's first candidate stays first. The aux readings only take places 2 and 3 (as many as `advanced.aux_direct_slots`), with the letters read as aux codes in brackets.
- **One letter** (an odd number of keys): up to 25 keys, 12 syllables (`advanced.aux_sentence_max_keys`); this also applies to a letter at the very end, instead of 15.
- **Two letters** (an even number of keys): each after a different syllable, the second possibly at the end; up to 16 keys, 7 syllables (`advanced.aux_sentence_two_max_keys`, 0 = two letters are not read). An even number of keys is also what plain full syllables have, so in short sentences an aux reading may show up in places 2 and 3 when you meant none.
- **No rare characters**: with a letter inside the sentence the aux readings only use common characters (level 1 of the 通用规范汉字表, 3500; for Traditional the common characters of Big5); otherwise plain typing would bring rare ones up in places 2 and 3. Words you picked before, added or pinned are not limited. For a rare character use the lead key or the gather key.
- Three or more letters, or two for the same character, are not read without a marker: use the lead key or the gather key.
- An input that already has codes from the lead key or the gather key, or uppercase letters, gets no such reading.
- Picking an aux reading takes all the keys and learns the same as picking that word without codes.
- It shares the time per key of the one-letter reading, `advanced.aux_direct_budget_ms`; past it, what has been read so far is used.

## Importing a code table

"Import..." beside "Shape code" takes a scheme pack `.zip` and, since 1.9 (#91), a plain code table file too, such as the public Ziranma, Xiaohe, Moqi, Wubi-first-two or Cangjie aux tables. The format is found by itself:

| Format | Example |
|---|---|
| `char=code` (one code a line; a character may have several lines) | `张=gi` |
| `char<Tab>code`; the column after the codes that is neither codes nor numbers is kept as the split hint; a column of the character's pinyin is not taken as a code | `张	gi	弓长` |
| `char code` (a space between) | `张 gi gc` |
| code first: `code=char`, `code<Tab>char`, `code char`; several characters may follow, split by spaces or tabs (joined ones are a word and not imported) | `gi	张	弡` |
| a Rime `.dict.yaml`: the header from `---` to `...` is skipped, then as above; the code may also be `pinyin;aux` or `shuangpin[aux` (the character tables of Wanxiang, Moqi and Moran); with several schemes after the `;` the import asks which | `张	zhāng;gi` / `张	vh[gi` |
| a CSV, one scheme a column, cells `[split ]code` (such as Wanxiang's `aux_code.csv`, or just two columns `char,code`; the header row may be missing); with several columns the import asks which | `#,万象,墨奇,自然码` / `张,弓长 gi,弓长 gi,弓长gi` |

- Several codes of a character may be on one line, split by commas, spaces, `/` or `｜`, or in a column each.
- Encodings: UTF-8 (BOM or not), UTF-16, GBK / GB18030, Big5, found by themselves. Lines starting with `#` and blank lines are skipped.
- A code is 1 to 24 letters a-z (upper case is lowered); a character's codes are merged in file order, 16 at most; a code that is the start of another code of the same character (`阿=e` beside `阿=ek`) is dropped, since typing its letters still matches the longer one.
- Skipped lines: the first column is not one Chinese character (a word, a radical, broken text), or there is no valid code; the message after the import gives the characters read, the lines skipped and an example. A file with more skipped lines than the share in `tables.import_max_bad_ratio` (default 0.05), or with no code at all, is not imported, and the message lists the formats that are.
- When a line that is read has a code or a character that is not recognized (the `l1` of `张=lz,l1`), or a character has more than 16 codes, the message after the import says how many were left out.
- When the codes start with the character's reading (full pinyin or one of the six built-in shuangpin schemes, such as Xiaohe's `张	vhgi` = vh + gi), the reading is taken off and the aux code after it kept, and the message says so; characters with only a reading are not imported. When more codes than the share in `tables.import_max_bad_ratio` do not start with it, it is not clear which part is the aux code and the file is not imported; nor is a table of readings only.
- Sogou-style phrase tables (`code,position=text`, such as `weiehh,1=隈`) are refused: their codes carry the pinyin, so they are not aux-code tables.
- The result is an ordinary aux-code scheme pack (`scheme.json` + `chars.tsv`) kept with the imported packs (`schemes\aux_code\<id>\`): its id and name come from the file name (a name with Chinese characters adds a short number to the id, so that 小鹤 v1 and 自然码 v1 do not clash; the id is `aux-` and a number when the name has no Latin letters or digits; a file with several schemes adds the column number to the id and the column name to the name), and the scheme's block shows the original file and format as its source. A name already taken asks, as for a pack, to replace it or keep both. To change codes, use "Open folder" and edit `chars.tsv`, or export, edit and import again.
- Zhiyi does not ship these tables; import only tables you have the right to use.

## Shape codes

The switch and the scheme are in each pinyin method's panel on the Languages & input page of Settings (the "Aux codes" switch; once it is on, the "Shape code" row below it: the list and "Import..."; the chosen scheme opens its own block right below: code length, code keys, description and example, source and its manage buttons), with the lead key, which character, showing the code and my code table in that block too. Choose one under "Shape code":

| Scheme | Code | Examples |
|---|---|---|
| Initials of the parts (default) | the initials of the first and the last part's reading, 2 letters | 张 = 弓 + 长 = `gc` / `gz`; 名 = 夕 + 口 = `xk`; 春 = 龹 + 日 = `jr` |
| Wubi 86 | the full Wubi code; its first one, two or three keys work too | 张 = `xtay`; 章 = `ujj` |
| Strokes | the first 8 strokes: h horizontal, s vertical, p left-falling, n dot, z turning | 张 = `zhzphzn` |
| My code table | your own table `aux_user.tsv` (below) | |
| Imported schemes | aux-code scheme packs or code table files added with "Import..." (`custom:<id>`; see "Importing a code table" below and the scheme pack docs, `schemes.md`, in Chinese) | |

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

Format: UTF-8 (with or without a BOM), one character a line, `char<TAB>code1,code2` (a line without a tab may also be `char=code` or `char code`); a code is 1 to 6 letters a-z; lines starting with `#` are comments. The "My code table" row in Settings shows the file name, the format and an example; "Format" opens this section:

```
# my table
张	gc,zh
章	-wz,lz
```

Lines that do not parse are skipped; the card shows "N characters read, M lines skipped" and why; a file that is not UTF-8 cannot be read at all, and the card says that too. We do not ship outside tables (Ziranma, Xiaohe shape codes and the like); use only tables you have the right to use.

## Settings

| Setting | Key | Default |
|---|---|---|
| Aux codes (the main switch: when off, "Show the code…" does nothing either) | `advanced.aux_code` | off |
| Shape code | `advanced.aux_code_scheme`: `components` `wubi` `strokes` `user`, or an imported `custom:<id>` | `components` |
| Lead key | `advanced.aux_code_key`: `` ` `` or `/` | `` ` `` |
| Which character | `advanced.aux_code_match`: `last` the last character, `any` any character | `last` |
| Show the code after single-character candidates | `advanced.aux_code_show`: a character's first code after it, also without aux codes typed | off |
| Direct aux codes (shuangpin only) | `advanced.aux_direct` | off |
| Direct aux codes in sentences (shuangpin only, needs direct aux codes) | `advanced.aux_direct_sentence` | off |
| Gather key (shuangpin only) | `advanced.aux_gather_key`: `/`, `` ` `` or `,`, never the lead key (the other one then) | `/` |
| (not in Settings) candidates put in for one letter | `advanced.aux_direct_slots`: 0-3 | 2 |
| (not in Settings) time of the one-letter reading per key | `advanced.aux_direct_budget_ms`: ms, 0-100, 0 = the key's own deadline only | 8 |
| (not in Settings) most keys for the one-letter reading | `advanced.aux_direct_max_keys`: no reading past it, 0 = no limit | 15 |
| (not in Settings) most keys with one aux letter in a sentence | `advanced.aux_sentence_max_keys`: 3-64 | 25 |
| (not in Settings) most keys with two aux letters in a sentence | `advanced.aux_sentence_two_max_keys`: 0-64, 0 = two letters are not read | 16 |
| (not in Settings) the model writes sentences with the codes | `laya.compose_in_aux`: when off, the model writes no sentence while there is an aux code | on |

Since 1.9 the settings window writes each pinyin method's own copy: `methods.<language>.<method>.` plus the name above without `advanced.` (such as `methods.zh_hans.full.aux_code_key`). The `advanced.*` keys above are 1.8's: while the config file has no `methods`, every method reads them.

- The lead key is a **physical key**: on German, French, Japanese and other keyboards it is the key where the US keyboard has the backtick or the slash; Settings shows the character it types on the current keyboard.
- The 1.8 development builds' "Shuangpin: code right after the syllables" (`advanced.aux_code_direct`) is gone: ignored when read, not written back. Today's direct aux codes are "Shuangpin direct aux codes" above, key `aux_direct`.

## Uppercase letters

While typing pinyin, shuangpin or Wubi, Shift + a letter types an **uppercase letter**, a segment of its own (the composition reads `ni'hao'W`):

- **Aux codes off**: an uppercase letter is always the letter itself. The first candidate converts everything and keeps the letter (你好W); the others cover the first part only. Picking 你好 keeps composing, and then `W` offers only "W". Lowercase after the letter converts as usual: `nihaoWshijie` gives 你好W世界.
- **Aux codes on**: uppercase letters right after the code are first an aux code (matching candidates first; when nothing matches the list greys and Space commits nothing, as above), and page 1 ends with the sentence with the letter itself. An uppercase letter in the middle (`nihaoWshijie`) is still the letter itself.
- Enter commits the letters as typed, case kept. Shift + a letter outside of typing works as before.

## Sources

The shape data is generated by `data/tools/build_aux_data.py` in the repository: part splits from 漢語拆字字典 (kfcd/chaizi, CC BY 3.0), strokes from rime-stroke (LGPL-3.0), part readings from mozillazg/pinyin-data (MIT), Wubi from rime-wubi86-jidian (Apache-2.0), and the characters, frequencies and common readings from rime-ice (GPL-3.0); see `THIRD_PARTY_NOTICES.txt`.
