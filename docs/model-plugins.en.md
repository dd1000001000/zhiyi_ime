# Model plugins

[中文](model-plugins.md)

A plugin is a program you install yourself. It can replace Zhiyi's built-in models for:

| Used for | Capability | What it does |
|---|---|---|
| Word choice | `rank` | puts candidate words and English word completions in order |
| Sentences | `compose` | scores the whole sentences for long pinyin, or writes them itself |
| Next words | `next` | suggests the words likely to follow |
| Translation | `translate` | translates candidates in learning mode that the language pack lacks, or all of them with "Translate everything with the model" on |
| Voice | `voice` | recognizes the recordings of voice input |
| Mixed typing | `convert` | writes a whole line of pinyin and English as text |
| Correct text | `correct` | sets a piece of text right |
| Automatic notes | `remember` | finds what is worth noting in what was typed |
| Advanced word choice, advanced next words | `rank`, `next` | the same as word choice and next words |

The last four rows belong to Settings > Playground > Advanced model and need Zhiyi 1.9.4 or newer.

> **Read this first.** A plugin receives what you type, the candidates, the text around the caret, your notes or your recordings (see
> [Privacy](privacy.en.md)). It runs with your account's rights and may use the network and read and write files. Zhiyi does not
> review third-party plugins and cannot promise anything for them. Only run plugins you trust.

SDK, examples and a checking tool: <https://github.com/dd1000001000/zhiyi_ime_SDKs>. For a chat service such as DeepSeek or Ollama, start from
`plugins/examples/openai-compatible` there.

## Using a plugin

Plugins are imported and chosen in Settings > Models. Those for the advanced model are chosen in Settings > Playground > Advanced model, in the
model row of each function.

1. **Import**: click "Import…" and choose the plugin's .zip file. Importing only checks and copies files; nothing is run.
2. **Choose**: under "Which model to use", pick the plugin in one or more rows and click "Apply". The first time, a dialog shows the
   command it will run; read it before you agree. A voice plugin needs a second confirmation, because it gets your recordings.
3. **Update**: import a .zip of the same name again and choose "Replace (update)". The old folder goes to the Recycle Bin; if files
   differ, you are asked to confirm again.
4. **Delete**: select the plugin and click "Delete". The plugin and its data folder go to the Recycle Bin, and what used it goes back to
   the built-in model. If there is no built-in translation or voice model to use, that feature is turned off.

The rows are independent: each uses either the built-in model or one plugin. Worth knowing:

- **What a plugin serves no longer uses the built-in model.** When the plugin gives no answer, word choice and English completions
  follow the dictionary and word frequency, sentences keep the default composer's order, and next words, translation and voice give
  nothing. Exception: Jyutping does not use word-choice and sentence plugins and keeps the built-in model.
- **Advanced word choice and next words come on top.** They count half, the model of that row on the Models page the other half. So there is no need to
  choose one plugin in both places; if you do, it is asked only once.
- **An advanced function with a plugin does not need the built-in advanced model downloaded**, nor a certain graphics card. When the plugin gives no
  answer, mixed typing keeps the sentence Zhiyi composed itself, and nothing is corrected or noted.
- **The switch of each feature still counts.** Those for word choice, sentences and next words are on the General page, for
  translation on the Learning page, for voice on the Voice input page. While it is off, the plugin is not called.
- **With "Type only what I say" on** (Voice input page, off by default), a voice plugin gets the sound only after the user has finished, with other
  voices muted. This goes for `"stream"` plugins too, so they show no text while the user speaks. It needs the speaker model and a voice sample:
  without them the plugin gets the recording as if the switch were off. If the muting fails, it gets the whole recording at the end.
- **"Context"** is how many characters before the caret go to the plugin at most; you can also send none. With 64 or more, and enough text there, the plugin
  gets three quarters to all of that number, for the reason given under [Protocol 0](#protocol-0). An old number in the config file that is not one of
  the choices goes down to the nearest one; 1–31 becomes 0. The built-in models always use the default
  numbers, which cannot be changed. Correction has a fixed number and automatic notes no context, see [Privacy](privacy.en.md#model-plugins-off-by-default-not-part-of-this-program).
- **You see when a plugin has a problem**: typing goes on, and the candidate window shows a line "⚠ plugin name: reason", such as a wrong key, no
  connection or out of credit. It goes with the next proper answer. For automatic notes it is in Settings only.
- While the chosen plugin is not on this computer, the built-in model is used and Settings says so; once the plugin is imported and confirmed again, it
  serves again. A plugin that is there but cannot be used is not replaced by the built-in model. For translation and voice, "Fix" goes back to a built-in model.

### Confirmation

A confirmation covers the whole plugin folder: when any file is added, removed, renamed or changed, or the program's path changes, you
are asked again. Only folders named `__pycache__` do not count. It holds on this computer only. An exported backup has neither the
plugins nor their data, because they may hold keys. On another computer import the same plugin again and click "Reload" to confirm it: what had it
chosen uses it again.

Zhiyi checks the folder before each start of the plugin, which takes a little longer with a big model. If files change while the plugin
runs, it keeps running, and the next reload or restart of Zhiyi asks for the confirmation.

### Where files are

| Place | Contents |
|---|---|
| `%USERPROFILE%\zhiyi\plugins\<id>\` | the plugin itself. You can also put a folder here yourself and click "Reload" |
| `%LOCALAPPDATA%\zhiyi\plugin-data\<id>\` | what the plugin saves, and its log `plugin.log`. Changes here need no new confirmation |
| `%LOCALAPPDATA%\zhiyi\plugin_consent.json`, `plugin_status.json` | confirmations, status |

With another data location they are under `<data location>\zhiyi\` and `<data location>\zhiyi\local\`. "Open plugins folder" and "Open
plugin data folder" open them.

The list shows each plugin's state, last error, number of requests and times. After changing a plugin's files click "Reload".

## Writing a plugin

A plugin is a separate program that `zhiyi-server.exe` starts. It exchanges JSON-RPC 2.0 messages over standard input and output, so any
language will do. The protocol is version 0 and may change incompatibly.

Below are the manifest, how a plugin is run, and the protocol. For `translate` and `voice` see
`protocol.en.md` in the SDK.

`plugin.json` must be directly at the top level of the .zip. The plugin's id comes from the name of the .zip file: lower-case letters,
digits, `.`, `_` and `-`, starting with a letter or digit, 64 characters at most. The folder may not hold links (junctions, symbolic
links).

### plugin.json

```json
{
  "protocol": 0,
  "name": "My model",
  "version": "0.1.0",
  "description": "optional",
  "command": ["python", "main.py"],
  "capabilities": ["next", "rank", "compose"],
  "generate": false,
  "env": {"MY_MODEL": "model.gguf"}
}
```

| Field | Meaning |
|---|---|
| `protocol` | required, the integer 0 |
| `name`, `version` | required strings (256 and 64 bytes at most) |
| `description` | optional (2048 bytes at most) |
| `command` | required array of strings (64 at most); the first is a `.exe` or an interpreter's name |
| `capabilities` | required: one or more of the capabilities above. A name it does not know is skipped; 1.9.3 and older refuse the whole plugin for it, so one with `convert`, `correct` or `remember` needs 1.9.4 |
| `cloud` | optional, default `false`. `true`: the plugin sends what is typed over the network, and the confirmation dialog says so (from 1.9.4) |
| `generate` | optional, default `false`. `true`: the plugin writes sentences itself, so ask it even when the default composer made only one |
| `voice` | required with the `voice` capability; at least `"mode"`: `"final"` (the whole recording at the end) or `"stream"` (while speaking). For the rest see the SDK |
| `translate` | used with the `translate` capability: the languages it supports and so on, see the SDK |
| `env` | optional environment variables to add or override (64 at most) |
| `combine` | retired: still accepted, without effect. New plugins do not write it |

The file is UTF-8, 64 KB at most. When `command` and `env` together are over 2000 characters, the dialog cannot show them whole, and the
plugin cannot be used.

`command[0]` is resolved to an absolute path when the user confirms:

- with `\` or `/` it is a path; a relative one starts at the plugin's folder;
- a bare `xxx.exe` is looked for in the plugin's folder, then in `PATH`;
- a bare name (such as `python`) is looked for in `PATH`, never in Zhiyi's install folder or the current folder;
- `.bat`, `.cmd` and `.ps1` cannot be started directly: name the interpreter's `.exe`.

### How it runs

- The working folder is the plugin's folder. There is no window, and the priority is below normal. The plugin and its child processes end
  when the background service does.
- The environment is the service's plus `PYTHONUTF8=1`, `PYTHONUNBUFFERED=1`, `PYTHONPYCACHEPREFIX=<data folder>\pycache` and `env`.
- **Standard output carries protocol messages only.** Log to standard error; it is kept as `plugin.log` in the data folder (about 1 MB
  at most).
- **Do not write into the plugin's own folder**: the user would have to confirm again. Put caches, logs and downloaded models into the
  data folder, whose path is `data_dir` in `initialize`.

| When | What happens |
|---|---|
| First needed | the plugin is started; it must answer `initialize` within 120 seconds |
| 10 minutes without a request | it is stopped |
| A `next`, `rank` or `compose` request waits and nothing is answered for 60 seconds | it counts as hung and is ended |
| `convert`, `correct` or `remember` is not answered within 30 seconds | the request is cancelled; three in a row restart the plugin |
| Stopping | `shutdown` is sent and standard input closed; still running about 2 seconds later, it is ended |
| A crash, a hang or an over-long line | it is restarted after a few seconds; three failures within 10 minutes turn it off until the user clicks "Reload" |

A slow answer is not an error, it only shows later; if the user has typed on meanwhile, it is not used.

## Protocol 0

- Each message is one UTF-8 JSON object on one line, ended by `\n` (`\r\n` accepted). A line is 1 MB at most, nesting 64 levels at most.
- At most one request per capability is with the plugin at a time. Answers with a stale `id` and notifications from the plugin are ignored.
- `NaN`, `Infinity` and numbers outside the double range count as `null`.
- When `context` is full, its first quarter goes at once, and then its start stays until it is full again (not with a number below 64). So write a prompt
  as fixed instructions, then `context`, then the rest: only then is a service's prefix cache of use. See 4.7 of the SDK's `protocol.en.md`.
- An answer that is not valid UTF-8 is void, and the same request is sent again at most twice. An `initialize` answer is not asked for
  again: the start has failed.

### initialize

```json
{"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocol":0,"client":{"name":"zhiyi","version":"<Zhiyi version>"},"capabilities":["rank"],"data_dir":"C:\\Users\\me\\AppData\\Local\\zhiyi\\plugin-data\\my-model"}}
{"jsonrpc":"2.0","id":1,"result":{"protocol":0}}
```

`capabilities` is what the user lets this plugin do: offered by the manifest and chosen in Settings. `data_dir` is a folder the plugin may
write in; Zhiyi makes it. An `error`, or a `protocol` other than 0, is a failed start.

`features` lists the further messages in use. It is there only when the plugin is chosen for translation, voice, mixed typing, correction or automatic
notes:

| Name | Sent with | Meaning |
|---|---|---|
| `cancel` | any of `translate`, `voice`, `convert`, `correct`, `remember` | Zhiyi sends a `cancel` notification for a request it no longer needs |
| `voice.progress` | `translate` or `voice` | while a recording is recognized, the plugin may send `voice.progress` notifications to say it is still at work |

### next (next words)

Called after a word is committed.

```json
{"jsonrpc":"2.0","id":2,"method":"next","params":{"lang":"en","context":"Thank you for ","count":5}}
{"jsonrpc":"2.0","id":2,"result":{"words":[{"text":"your","p":0.31},{"text":"the"}]}}
```

- `lang` is `"zh"` or `"en"`; Traditional Chinese is `"zh"` too. `context` is the text before the caret, with `\n` for line breaks. It may
  have several lines: continue only the end of the last one. It is no longer than the number the user picked (256 by default). `count` is how many words at most (1–10: the candidates per page for next words, 10 for advanced next words).
- `words` are best first. `p` is the probability (0 to 1), left out when unknown; words under `laya.next_min_probability` are dropped.
- Also dropped: words over 32 UTF-16 units, with control characters or bidirectional controls, with nothing but blanks or invisible
  characters, and repeated ones.
- Next words are shown only once the plugin answers, so answer quickly. An empty list, `null`, an error or a timeout means no next words
  this time.
- For advanced next words there is also `after`: the text behind the caret, 16 characters by default, `""` when there is none. Give a `p` with every
  word. The list waits 0.2 seconds; a later answer is filled in if that page has not been touched.

### rank (word choice)

Puts the **words** on the first page in a new order; it never makes new words. It is used for full pinyin, shuangpin, Zhuyin, Wubi and
other code tables, and for English word completion; not for Jyutping.

It is not called with fewer than two words to compare, nor when the first candidate covering the whole code is a composed sentence
(that is `compose`'s job).

```json
{"jsonrpc":"2.0","id":3,"method":"rank","params":{"scheme":"pinyin","input":"gongshi","pinyin":"gong'shi","context":"这道题要用",
  "candidates":[{"text":"公司","kind":"word"},{"text":"公式","kind":"word"},{"text":"攻势","kind":"word"}]}}
{"jsonrpc":"2.0","id":3,"result":{"scores":[-3.1,-0.2,null]}}
```

The request:

- `scheme` is `"pinyin"` (full pinyin, shuangpin, Zhuyin), `"wubi"` (Wubi and other code tables) or `"english"`. In the code tables of
  Simplified Chinese only a word whose code is exactly `input` can go first (any word when none has it); with a single such word, or a
  word on the page the user picked before, the plugin is not called.
- `input` is the typed code. `pinyin` is the full pinyin of the first candidate covering the whole code, syllables separated by `'`; it is
  empty for `wubi` and absent for `english`.
- `context` has at most the number of characters the user picked (128 by default); its line breaks may be `\r\n` or `\r`.
- `candidates` are those covering the whole code, without words the user pinned, in the order of the dictionary and word frequency.
  `kind` is `"word"`; tolerate other values.

The answer:

- `scores` has one entry per candidate, higher is better (logits or ln p); `null` means no opinion on that candidate. A `null` `result`, or
  a wrong length or type, means no opinion at all, and the order stays.
- Score at least two words. For advanced word choice the scores are averaged with another model's, and a single one says nothing. To pick just one,
  answer `[-5, 0, -5]`.
- For advanced word choice the request also has `after`: the text behind the caret, 16 characters by default, `""` when there is none.
- The candidate with the highest score moves to first place; the others keep their order, and so do ties. When the user has set "Put the
  pick" to Second, it goes second.
- When the user has turned on "Only fully typed words go first" and some candidates spell the input in full, only those can win.
- The default order is shown at once and refreshed by the answer. If the user has typed on, paged or moved the highlight, the answer is not
  used. Space always commits the first candidate shown at that moment.
- The same input, context and candidates are answered from a cache. `null` is kept too, so a passing problem, such as a service that cannot be reached,
  must be an error.

#### English word completion (`scheme` `"english"`)

A word-choice plugin also orders the completions in English word mode; the manifest needs nothing extra for it:

```json
{"jsonrpc":"2.0","id":5,"method":"rank","params":{"scheme":"english","input":"th","context":"Thank you for ","candidates":[{"text":"the","kind":"word"},{"text":"this","kind":"word"},{"text":"that","kind":"word"}]}}
{"jsonrpc":"2.0","id":5,"result":{"scores":[-0.4,-2.9,null]}}
```

- `input` is the typed letters, `candidates` the words Zhiyi lists for them (at least 2, by word frequency).
- **The ordering differs**: every candidate with a score goes in front, best first; those without a score keep their order behind them.
- For a `scheme` your model does not handle (it only knows Chinese, say) answer `{"result": null}`. Never answer `-32601`: that turns off
  all of word choice.

### compose (sentences)

For pinyin input only. Called when a long run of pinyin is typed and the first candidate covering the whole code is a sentence built by the
default composer. The plugin may score these sentences, write sentences itself, or both.

```json
{"jsonrpc":"2.0","id":4,"method":"compose","params":{"scheme":"pinyin","input":"jintiantianqihenhao","pinyin":"jin'tian'tian'qi'hen'hao","context":"周末出门前看了看窗外，",
  "candidates":[{"text":"今天天气很好","kind":"sentence"},{"text":"今天天气很号","kind":"sentence"},{"text":"金天天气很好","kind":"sentence"}]}}
{"jsonrpc":"2.0","id":4,"result":{"scores":[-12.4,-31.0,null],"sentences":[{"text":"今天天气很好啊","score":-9.8},{"text":"今天天气真好","score":-10.2}]}}
```

- `candidates` are the default composer's sentences, based on word frequency, 16 at most. There must be at least 2, or 1 when the manifest
  says `"generate": true`. `context` has at most the number of characters the user picked (128 by default); the other fields are as for `rank`.
- `scores` (optional) scores these sentences by the rules of `rank`; with a wrong length it is ignored.
- `sentences` (optional) are sentences the plugin wrote: 16 read at most, 1 to 64 characters each. **Zhiyi checks that each reads as the
  typed pinyin**: every character must have that syllable as a reading in the dictionary; an unfinished last syllable may be completed;
  fuzzy pinyin counts when it is on; `huar` may be written 花儿. Sentences that do not fit, and repeated ones, are dropped.
- Both use one scale: the sum of the characters' log-probabilities, not normalized by length. All are ordered together, highest first, and
  the first is marked as recommended; sentences without a score come after those with one.
- Of the automatic sentences, up to three per reading stay in front, five in all; the rest move to the end of the list. So give the best one
  the highest score.
- Words and candidates at fixed places (custom phrases, dates, English, emoji) do not move. Refreshing and the cache are as for `rank`.

### convert, correct, remember (the advanced model, Zhiyi 1.9.4)

**convert (mixed typing)** writes a whole line of pinyin and English as text:

```json
{"jsonrpc":"2.0","id":5,"method":"convert","params":{"scheme":"pinyin","script":"hans","input":"wo jin tian  yao qu  Starbucks  kai hui","context":"下午好，","after":""}}
{"jsonrpc":"2.0","id":5,"result":{"text":"我今天要去 Starbucks 开会"}}
```

- `scheme` is `"pinyin"`, `"jyutping"` or `"english"` (nothing Chinese in the line: copy it, do not add, drop or change words); `script` is `"hans"` (write Simplified) or `"hant"` (Traditional).
- In `input` one space separates syllables, two are a space the user typed; a typed tone is a digit behind its syllable; `v` is `ü`; English,
  numbers and symbols stand as typed. 1024 characters at most.
- `context` is the text before the caret, at most the number the user picked (512 by default); `after` has at most 128 characters behind it. `words` (the user's own) and `notes` are absent when there are
  none. All of these are for reference only: do not write them again.
- The answer is one line of 1024 characters at most. With characters too many or too few, or a number lost, it is not used, and the sentence Zhiyi
  composed itself stays.

**correct** sets a piece of text right:

```json
{"jsonrpc":"2.0","id":6,"method":"correct","params":{"script":"hans","text":"我门明天在开会讨论一下。","context":"大家好。","after":"谢谢。"}}
{"jsonrpc":"2.0","id":6,"result":{"text":"我们明天再开会讨论一下。"}}
```

- `text` has at most 1024 characters, `context` and `after` 128 and 64; `words` and `notes` are as above.
- The answer is the whole piece set right, 2048 characters at most, line breaks allowed; `null` when nothing needs changing. How much to change is
  up to the plugin: the user looks at it before the text is replaced.

**remember (automatic notes)** finds what is worth noting in what was typed lately:

```json
{"jsonrpc":"2.0","id":7,"method":"remember","params":{"text":"以后不打羽毛球了，改打网球","notes":[{"id":1,"text":"喜欢打羽毛球"},{"id":2,"text":"我叫小明","locked":true}]}}
{"jsonrpc":"2.0","id":7,"result":{"edits":[{"op":"change","id":1,"text":"喜欢打网球"}]}}
```

- `op` is `"add"`, `"change"` or `"delete"`; 16 are read at most. A note has 4 to 256 characters and no line breaks; a `locked` one may not be touched.
  `null` when there is nothing to note.
- Zhiyi checks each edit and drops the unsuitable ones. Copy what was typed; use `change` only when it mentions the old note, else `add`, and `delete` only when it asks to forget or delete that note.

All three are due after 30 seconds (`playground.uni.own_model.timeout_ms`). Then, or when the answer is no longer needed, Zhiyi sends the notification
`{"jsonrpc":"2.0","method":"cancel","params":{"id":5}}`. The request must still be answered once within 10 seconds, error `-32800` will do; otherwise the
plugin is restarted.

### shutdown and errors

`{"jsonrpc":"2.0","method":"shutdown"}` is a notification and needs no answer.

Report errors with a JSON-RPC `error` object. `-32601` (method not found) means the capability is not offered; it is not asked for again
until a reload. The text of an error is not recorded.

A plugin behind a remote service should use these codes, and the candidate window and Settings say what is wrong: `-32020` the key is missing or wrong, `-32021` the service
cannot be reached, `-32022` the service has no such model, `-32023` out of credit or too many requests.

When an answer for mixed typing, correction or automatic notes is not used, `unused` in `plugin_status.json` has the count and the reason, never what
was typed.

## When a plugin is not called

- in boxes a program marks as password or private; by default nothing is sent there. With "Use plugins in password boxes and incognito windows too"
  on (Settings > General) plugins are called as usual, but without the text around the caret; next words get only the word just committed.
  Advanced word choice needs text before the caret, and correction and automatic notes do not work there, so these three are still not called;
- in programs opened before Zhiyi was updated, until they are reopened;
- for symbol input, U / V mode and the English candidates mixed into Chinese typing;
- for Jyutping (word choice, sentences and advanced word choice); advanced word choice is not used for imported code tables either, and advanced next
  words only for Chinese;
- while you change one word of a sentence (↑ on the first candidate);
- for the candidates that "Direct aux codes in sentences" of shuangpin reads; the built-in model still orders these;
- while the feature's switch is off, or the plugin needs confirmation, cannot be used or is turned off.
