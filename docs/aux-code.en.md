# Auxiliary codes

When a syllable has many characters, type a few **shape-code** letters after the pinyin to bring the one you want to the front. Press the **lead key** first (the backtick key `` ` `` by default), then the shape code:

```
zhang`gc    张 first (parts: 弓 g + 长 c)
zhang`lz    章 first (立 l + 早 z)
ma`mz       马 (a single-part character: its initial m + its first stroke, turning z)
```

Candidates whose shape code starts with those letters come first. The others with the same reading follow in their usual order; nothing is removed. It works in full pinyin (abbreviations included) and shuangpin, Simplified and Traditional.

中文：[辅助码](aux-code.md)

## Turning it on

It is off by default. On the "Languages & input" page of Settings, click full pinyin or shuangpin and turn on "Pick characters by auxiliary code". The shape code, the lead key and the other settings appear below it (see [Settings](#settings)). Each pinyin method has its own settings and can use its own shape code.

## Typing

- Every letter after the lead key is shape code. The composition reads `zhang`gc`.
- Words and sentences work too. By default the **last character** is looked at: `shijian`mr` puts 时间 first (间 = 门 + 日). "Which character" can be set to "Any character of the word".
- **Uppercase letters work too**: right after the pinyin, hold Shift and type the shape code, such as Xiaohe shuangpin `uiR` = shi + code r. Page 1 then ends with a candidate that keeps the letter itself (是R), for when you meant the letter. The lead key with lowercase letters has no such ambiguity.
- A matching candidate shows the shape-code letters you typed in parentheses, such as 是(r) or 时间(mr).
- When nothing matches, the candidates turn grey, and Space, number keys and punctuation **commit nothing**, so a mistyped code never commits a wrong character. Press Backspace and fix the code. If you still want a grey candidate, click it.

### Keys

| Key | What it does |
|---|---|
| Space, number keys | Commit a candidate. Left and right Shift or Ctrl also do when set as the keys for the 2nd and 3rd candidate; `;` and `'` do not here |
| Letters | Go on with the shape code; after a full code the next letter starts the next syllable |
| The lead key again | Ends the code, so you can go on with the pinyin; does nothing before the first code letter |
| Backspace | Deletes a code letter; when none is left, the next one deletes the lead key and you are back in plain pinyin |
| `←`, Home | Move the cursor back into the pinyin; the code stays |
| `Ctrl+←`, `Ctrl+→` | Move by one character in the pinyin; works without aux codes too |
| Enter | Commits the letters as typed, lead key and shape code included |
| Esc | Cancels the whole input |
| `;`, `'` | Do nothing while you type a shape code |

With aux codes on, the lead key no longer commits "·" or `/` while you are typing. With nothing being typed it works as usual.

## Aux codes inside a sentence

After a shape code you can go on with the pinyin without committing first. The code belongs to the character before it, and only matching characters come in that place:

```
zhen`jsxian            针线 (针 = js)
zhen`jzzi              镇子
wo`sgmen`rm            我们, a code for both characters
vf`jsxm                针线 (Xiaohe shuangpin)
zhen`j`zi              镇子: the code is not full, the lead key again ends it
```

- **A code ends in one of three ways**: it reaches the scheme's length (2 letters for part initials, 8 for strokes); the next letter fits no character's code, and then starts the next syllable; or you press the lead key again. With Wubi, strokes and your own table, a code that is not full usually needs the lead key again.
- A sentence can have several codes. A code inside it always belongs to the one character before it, whatever "Which character" is set to.
- Picking the first words keeps the codes after them.
- With codes in the input, no English words, emoji, custom phrases or dates are listed, and mistyped pinyin is not corrected.
- Uppercase letters inside a sentence are the letters themselves; only at the end are they a shape code.
- Only the pinyin is learned, as without codes.

## Correcting one character afterwards

When one character of the finished sentence is wrong, move the cursor into its pinyin (or right after it), press the lead key and type its shape code:

```
tabumianzaixiang       他不免在想 is first; move the cursor into ta
ta`nbumianzaixiang     lead key, then n: 她不免在想
```

- The cursor need not be at the end of the syllable. At the very front it is the first character that you correct.
- When the code ends, the cursor goes back to the end: type on, or press Space. A code the character already had is replaced.
- While you correct, only this character changes; the others stay as in the sentence that was highlighted when you pressed the lead key. Correct each wrong character in turn.
- When you type on, the corrected characters stay and the rest is composed anew with the new letters, as usual. Backspace into a character's code lets it go.
- While the last syllable is unfinished, the last character is not fixed. When no sentence can hold both the corrected character and the others, the others change too.
- You can also correct without a code: in full pinyin and shuangpin, press `↑` while the first candidate is highlighted to [change one word of the sentence](settings-guide.md#只改句子里的一个词) (in Chinese). Its word list takes no shape codes; once you have changed a word, the codes typed before are dropped and the characters already shown stay.
- A part locked with Tab ("Tab key" set to "Lock the characters so far") has to be let go first, with Tab again or Backspace.

## Shuangpin direct aux codes

Shuangpin only, off by default. With "Direct aux codes" on, shape codes work without the lead key. A direct code applies only to the syllable it follows, even if "Which character" is set to "Any character of the word". The examples are Xiaohe shuangpin with the Xiaohe shape table (imported; 镇 = jb, 针 = ju):

```
vfj        vf = zhen, the extra j is a shape code: the first candidate stays, 镇(j) and 针(j) come 2nd and 3rd
vfjb/      two code letters and the gather key: only vf + code jb, 镇 first
wovfjb/    after a sentence too, for the last syllable: 我镇
```

- **One letter**: with an odd number of keys, the last letter is also read as a shape code, and the best one or two results take places 2 and 3. The first candidate stays, so ordinary typing is not disturbed.
- **Two letters and the gather key**: the gather key is `/` by default and can be `` ` `` or `,`, but not the lead key. It then works as the lead key does: matches first, all grey when nothing matches. Backspace puts the two letters back; more letters are the next syllable (`vfjb/zi`). Anywhere else the key does what it does without this setting.
- With the comma as the gather key, a comma after two full syllables of ordinary typing gathers too; if nothing matches, the list turns grey and you have to press Backspace first.
- Two-letter schemes (Xiaohe shape, Ziranma aux codes and others, which you import yourself) suit this best. The built-in part initials work too. Wubi and strokes have codes of varying length and are not recommended.
- `;` is never a shape code: it is a final in Microsoft and Sogou shuangpin.
- The code of a custom phrase can also end in the gather key; see [custom phrases](custom-phrases.md#以聚拢键结尾的编码) (in Chinese).

### Direct aux codes in sentences

A separate switch below "Direct aux codes", off by default. With it on, a shape-code letter can also follow a syllable inside the sentence. The examples are Xiaohe shuangpin with part initials:

```
vfjxm      vf + code j, xm: 针线(j)
wosmf      wo + code s, mf: 我们(s)
wosmfr     one letter for each of the two characters: 我们(sr)
```

You can mix a one-letter code with a two-letter code followed by the gather key. With Xiaohe shuangpin, a Xiaohe shape table (事 = al, 实 = bd) and “Words with an aux code first” enabled, both `uiauibd/` (`uia` + `uibd/`) and `uial/uib` (`uial/` + `uib`) can select 事实. Space commits the whole match. Backspace undoes the last code letter or gather key. Enter keeps all the keys, including the slash.

- **The whole sentence decides** which letter is a shape code and which keys are a syllable, however long the sentence is and however many characters have a letter. A letter counts only if it really is in the code of that character.
- **The first candidate does not change.** Readings with a shape code only take places 2 and 3, and the parentheses show which letters were read as code. Only when the keys read otherwise with one of them corrected does the reading with codes come first. To have it in front always, see [the next section](#words-with-an-aux-code-first).
- An even number of keys is also what plain full syllables have, so in short sentences places 2 and 3 may show a word you did not mean.
- **One letter is a hint, not a lock**: among characters with the same sound and the same letter the sentence still chooses. To fix a character, type two code letters and the gather key, or use the lead key; the model does not change it either when it writes the sentence.

### Words with an aux code first

A switch below "Direct aux codes", off by default, for people who are used to typing shape codes: an extra letter is read as a shape code first, and the words with a code come in front. It also allows letters inside a sentence; "Direct aux codes in sentences" need not be on. The examples are Xiaohe shuangpin with the Xiaohe shape table (事 = al, 实 = bd, 针 = ju, 线 = sj):

```
uia        事(a)
vfxms      针线(s)       one letter, after any character
vfjxm      针线(j)
uiauib     事实(ab)      one after each character
```

- **A letter can follow any character, and any number of them**, in a sentence of any length. The best plain reading comes second.
- **A single letter inside the sentence is no longer an initial**, and one left over at the end is a shape code first. So this is not for you if you often type only initials.
- **The whole sentence decides which reading is in front.** Readings with codes stand only slightly behind plain full syllables. When the keys also spell a very common word or sentence in full syllables, that one stays first and the one with codes is second.
- **English words keep their place**: one that came first anyway, such as `forward` or `publish`, stays first, and the words with a code follow it, also after you picked one of them. The exception is a picked word that self-learning puts before the English word anyway, with this switch off too.
- **Two code letters for one character are not read directly**: `uial` and `vfju` are read as plain pinyin. Add the gather key to use both letters: `uial/` gives 事, `vfju/` gives 针. The lead key works too.
- **It follows your choice**, except for those English words: pick the reading that was not first, and it comes first the next time you type the same keys; pick the other one and it changes back. Backspace right after the pick undoes this. Nothing is remembered in private boxes or with "Self-learning" off.
- Without shape codes, once both keys of every syllable are typed, the first candidate hardly ever changes.
- Space and punctuation commit the word shown first. When the model finishes its sentence, only another one that fits the same codes can take its place.
- A word you fixed in first place yourself, and a custom phrase whose code is exactly these keys, still come before it.
- `↑` on such a word does not let you [change one word of the sentence](settings-guide.md#只改句子里的一个词) (in Chinese).

## Uppercase letters

While you type pinyin, shuangpin or Wubi, Shift + a letter types an uppercase letter:

- **Aux codes off**: it is the letter itself. The first candidate of `nihaoW` is 你好W, and you can type on: `nihaoWshijie` gives 你好W世界.
- **Aux codes on**: uppercase letters at the end are first read as a shape code, and page 1 ends with a candidate that keeps them as letters. In the middle they are still the letters themselves.

## Shape codes

| Scheme | Code | Examples |
|---|---|---|
| Part initials (Sogou style), the default | the initials of the first and the last part's reading, 2 letters | 张 = 弓 + 长 = `gc` / `gz`; 名 = 夕 + 口 = `xk`; 春 = 龹 + 日 = `jr` |
| Wubi 86 (the first two keys are enough) | the full Wubi code; its first keys work too | 张 = `xtay`; 章 = `ujj` |
| Strokes (hspnz) | the first 8 strokes: h horizontal, s vertical, p left-falling, n dot, z turning | 张 = `zhzphzn` |
| My code table | your own `aux_user.tsv`, see [My code table](#my-code-table) | |
| Imported schemes | scheme packs or code table files added with "Import..." | |

Rules of the part initials:

- A part with several readings takes the initial of any of them (长 is `c` or `z`).
- Single-part characters (they cannot be split) take the initial of their reading and their first stroke: 马 = `mz`, 门 = `mn`, 一 = `yh`, 口 = `ks`.
- A character has at most 4 codes.

The data of the three built-in schemes comes with the installer. Nothing is downloaded, and it works offline. If Settings says that built-in data is missing, reinstall Zhiyi IME.

The chosen scheme shows its description and buttons below the list: you can view its code table and export it, and an imported scheme can also be imported again or deleted. When a scheme's files cannot be read, aux codes do nothing for the time being and the candidate window says so once.

## Importing a code table

"Import..." beside "Shape code" takes a [scheme pack](schemes.md) (in Chinese) `.zip`, and also a plain code table file, such as the public Ziranma, Xiaohe, Moqi or Cangjie aux-code tables. The format is found by itself:

| Format | Example |
|---|---|
| `char=code`, one a line; a character may have several lines | `张=gi` |
| `char<Tab>code`, with a split hint in a further column if there is one | `张<Tab>gi<Tab>弓长` |
| `char code`, with a space between | `张 gi gc` |
| code first: `code=char`, `code<Tab>char`, `code char`; several characters may follow | `gi<Tab>张<Tab>弡` |
| a Rime `.dict.yaml`; the code may also be `pinyin;aux` or `shuangpin[aux` | `张<Tab>zhāng;gi` |
| a CSV, one scheme a column, cells `[split ]code` | `张,弓长 gi,弓长 gi` |

- When a file has several schemes, the import asks which one.
- Several codes of a character may be on one line, separated by commas, `、`, spaces, `/` or `｜`.
- The text encoding is found by itself: UTF-8, UTF-16, GBK / GB18030, Big5. Blank lines and lines starting with `#` are skipped.
- A code is 1 to 24 letters, upper case read as lower case; a character has at most 16 codes.
- Lines that are not about a single Chinese character (words, radicals) are skipped. The message after the import says how many characters were read and how many lines skipped, with an example.
- A file with more than 5% of its lines skipped, or without any code, is not imported. The share is `tables.import_max_bad_ratio` in the config file.
- When the codes carry the character's reading (such as Xiaohe's `vhgi` = vh + gi), the reading is taken off and the shape code kept. When it is not clear which part is the reading, the file is not imported.
- Sogou-style phrase tables (`code,position=text`) are not shape-code tables and are not imported.
- An imported table becomes an ordinary scheme pack named after the file. If the name is taken, you are asked whether to replace the old one or keep both. To change codes, use "Open folder" and edit `chars.tsv`.
- Zhiyi does not come with third-party tables. Import only tables you have the right to use.

## My code table

Click "Open folder" beside "My code table" (`%USERPROFILE%\zhiyi\auxcode\` by default) and put your own tables there. They are read again within a few seconds after a change, without a restart. All pinyin methods share these files.

| File | Use |
|---|---|
| `aux_user.tsv` | A scheme of its own: used alone when the shape code is "My code table" |
| `aux_user.components.tsv`, `aux_user.wubi.tsv`, `aux_user.strokes.tsv` | Add codes to that built-in scheme; `-code` takes this built-in code of the character away |
| `aux_user.custom_<id>.tsv` | Adds codes to an imported scheme; `<id>` is the scheme's id |

Format: UTF-8, one character a line, `char<Tab>code1,code2`; `char=code` and `char code` work too. A code is 1 to 6 letters. Lines starting with `#` are comments:

```
# my table
张	gc,zh
章	-wz,lz
```

Lines in another format are skipped; Settings shows how many characters were read, how many lines were skipped and why. A file that is not UTF-8 cannot be read at all, and Settings says so too.

## Settings

In each pinyin method's panel on the "Languages & input" page:

| Setting | Choices | Default |
|---|---|---|
| Pick characters by auxiliary code | the main switch; when off, nothing below works | off |
| Shape code | see [Shape codes](#shape-codes) | Part initials |
| Lead key | the backtick key `` ` ``, the slash key `/` | `` ` `` |
| Which character | the last character, any character of the word | the last character |
| Show the code after single-character candidates | shows a character's first code after it, also when no shape code is typed | off |
| Direct aux codes (shuangpin only) | see [Shuangpin direct aux codes](#shuangpin-direct-aux-codes) | off |
| Words with an aux code first (shuangpin only) | needs direct aux codes; see [Words with an aux code first](#words-with-an-aux-code-first) | off |
| Direct aux codes in sentences (shuangpin only) | needs direct aux codes; included, and no longer shown, with "Words with an aux code first" on | off |
| Gather key (shuangpin only) | `/`, `` ` ``, `,`; not the same as the lead key | `/` |

The lead key and the gather key go by their place on the keyboard: on German, French, Japanese and other keyboards it is the key where the US keyboard has that character. Settings shows what the key types on the current keyboard.

These can only be changed in the [config file](settings-guide.md#配置文件) (in Chinese):

| Key | Use | Default |
|---|---|---|
| `advanced.aux_direct_slots` | How many candidates direct aux codes put in, 0-3 | 2 |
| `lattice.aux_letter` / `aux_letter_first` | What a word with direct codes costs, once however many of its characters have a letter; the second is used with "Words with an aux code first" on | 3.0 / 1.0 |
| `advanced.aux_direct_budget_ms` | The most extra milliseconds a key press may take for direct aux codes, 0-100; 0 = no limit of its own. Past it only the ordinary reading is shown | 8 |
| `advanced.aux_direct_max_keys` | With more keys than this, the last letter is no longer read as a shape code; 0 = no limit | 15 |
| `advanced.aux_sentence_max_keys` | Direct aux codes in sentences: the most keys with one letter, 3-64 | 25 |
| `advanced.aux_sentence_two_max_keys` | The most keys with two letters, 0-64; 0 = two letters are not read | 16 |
| `laya.compose_in_aux` | The model still writes sentences when there is a shape code | `true` |

The limits on time and number of keys (`aux_direct_budget_ms`, `aux_direct_max_keys`, `aux_sentence_max_keys`, `aux_sentence_two_max_keys`) apply only with `engine.candidate_order` set to `classic`; the usual candidate search has none.

## Reference

The rules for shuangpin (the whole sentence splits three-key syllables, four keys and a gather key fix a character) follow [Wanxiang Pinyin](https://github.com/amzxyz/rime-wanxiang), Shuishan and Qingjian; the code is Zhiyi's own.

## Sources

The built-in shape-code data is generated by `data/tools/build_aux_data.py`: part splits from 漢語拆字字典 (kfcd/chaizi, CC BY 3.0), strokes from rime-stroke (LGPL-3.0), part readings from mozillazg/pinyin-data (MIT), Wubi from rime-wubi86-jidian (Apache-2.0), and the characters, frequencies and common readings from rime-ice (GPL-3.0). See `THIRD_PARTY_NOTICES.txt`.
