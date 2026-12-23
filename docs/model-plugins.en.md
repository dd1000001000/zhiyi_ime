# Model plugins

[中文](model-plugins.md)

A plugin is a program you install yourself. It can replace Zhiyi's built-in models for:

| Used for | Capability | What it does |
|---|---|---|
| Word choice | `rank` | puts candidate words and English word completions in order |
| Sentences | `compose` | scores the whole sentences for long pinyin, or writes them itself |
| Next words | `next` | suggests the words likely to follow |
| Translation | `translate` | translates candidates in learning mode that the language pack lacks |
| Voice | `voice` | recognizes the recordings of voice input |

> **Read this first.** A plugin receives the codes you type, the candidates, the text before the caret or your recordings (see
> [Privacy](privacy.en.md)). It runs with your account's rights and may use the network and read and write files. Zhiyi does not
> review third-party plugins and cannot promise anything for them. Only run plugins you trust.

SDK, examples and a checking tool: <https://github.com/dd1000001000/zhiyi_ime_SDKs>.

## Using a plugin

All of this is in Settings > Models.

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
- **The switch of each feature still counts.** Those for word choice, sentences and next words are on the General page, for
  translation on the Learning page, for voice on the Voice input page. While it is off, the plugin is not called.
- **"Context"** is how many characters before the caret go to that row's model at most (0–1024, 0 sends none).
- When the chosen plugin is gone or cannot be used, its row is marked "(missing)"; "Fix" goes back to a built-in model.

### Confirmation

A confirmation covers the whole plugin folder: when any file is added, removed, renamed or changed, or the program's path changes, you
are asked again. Only folders named `__pycache__` do not count. It holds on this computer only: a backup carries the plugins, but on
another computer you confirm them again.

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

Below are the manifest, how a plugin is run, and the protocol of `next`, `rank` and `compose`. For `translate` and `voice` see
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
| `capabilities` | required: one or more of the five capabilities above. A name it does not know makes the manifest invalid |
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
| Stopping | `shutdown` is sent and standard input closed; still running about 2 seconds later, it is ended |
| A crash, a hang or an over-long line | it is restarted after a few seconds; three failures within 10 minutes turn it off until the user clicks "Reload" |

A slow answer is not an error, it only shows later; if the user has typed on meanwhile, it is not used.

## Protocol 0

- Each message is one UTF-8 JSON object on one line, ended by `\n` (`\r\n` accepted). A line is 1 MB at most, nesting 64 levels at most.
- At most one request per capability is with the plugin at a time. Answers with a stale `id` and notifications from the plugin are ignored.
- `NaN`, `Infinity` and numbers outside the double range count as `null`.
- An answer that is not valid UTF-8 is void, and the same request is sent again at most twice. An `initialize` answer is not asked for
  again: the start has failed.

### initialize

```json
{"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocol":0,"client":{"name":"zhiyi","version":"<Zhiyi version>"},"capabilities":["rank"],"data_dir":"C:\\Users\\me\\AppData\\Local\\zhiyi\\plugin-data\\my-model"}}
{"jsonrpc":"2.0","id":1,"result":{"protocol":0}}
```

`capabilities` is what the user lets this plugin do: offered by the manifest and chosen in Settings. `data_dir` is a folder the plugin may
write in; Zhiyi makes it. An `error`, or a `protocol` other than 0, is a failed start.

### next (next words)

Called after a word is committed.

```json
{"jsonrpc":"2.0","id":2,"method":"next","params":{"lang":"en","context":"Thank you for ","count":5}}
{"jsonrpc":"2.0","id":2,"result":{"words":[{"text":"your","p":0.31},{"text":"the"}]}}
```

- `lang` is `"zh"` or `"en"`; Traditional Chinese is `"zh"` too. `context` is the text before the caret, with `\n` for line breaks, no
  longer than `context.next` (256 by default). `count` is how many words at most (1–10, the candidates per page).
- `words` are best first. `p` is the probability (0 to 1), left out when unknown; words under `laya.next_min_probability` are dropped.
- Also dropped: words over 32 UTF-16 units, with control characters or bidirectional controls, with nothing but blanks or invisible
  characters, and repeated ones.
- Next words are shown only once the plugin answers, so answer quickly. An empty list, `null`, an error or a timeout means no next words
  this time.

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

- `scheme` is `"pinyin"` (full pinyin, shuangpin, Zhuyin), `"wubi"` (Wubi and other code tables) or `"english"`.
- `input` is the typed code. `pinyin` is the full pinyin of the first candidate covering the whole code, syllables separated by `'`; it is
  empty for `wubi` and absent for `english`.
- `context` has at most `context.rank` characters (128 by default); its line breaks may be `\r\n` or `\r`.
- `candidates` are those covering the whole code, without words the user pinned, in the order of the dictionary and word frequency.
  `kind` is `"word"`; tolerate other values.

The answer:

- `scores` has one entry per candidate, higher is better (logits or ln p); `null` means no opinion on that candidate. A `null` `result`, or
  a wrong length or type, means no opinion at all, and the order stays.
- The candidate with the highest score moves to first place; the others keep their order, and so do ties. When the user has set "Put the
  pick" to Second, it goes second.
- When the user has turned on "Only lift exact pinyin matches to the top" and some candidates spell the input in full, only those can win.
- The default order is shown at once and refreshed by the answer. If the user has typed on, paged or moved the highlight, the answer is not
  used. Space always commits the first candidate shown at that moment.
- The same input, context and candidates are answered from a cache.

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
  says `"generate": true`. `context` has at most `context.compose` characters (128 by default); the other fields are as for `rank`.
- `scores` (optional) scores these sentences by the rules of `rank`; with a wrong length it is ignored.
- `sentences` (optional) are sentences the plugin wrote: 16 read at most, 1 to 64 characters each. **Zhiyi checks that each reads as the
  typed pinyin**: every character must have that syllable as a reading in the dictionary; an unfinished last syllable may be completed;
  fuzzy pinyin counts when it is on; `huar` may be written 花儿. Sentences that do not fit, and repeated ones, are dropped.
- Both use one scale: the sum of the characters' log-probabilities, not normalized by length. All are ordered together, highest first, and
  the first is marked as recommended; sentences without a score come after those with one.
- Of the automatic sentences, up to three per reading stay in front, five in all; the rest move to the end of the list. So give the best one
  the highest score.
- Words and candidates at fixed places (custom phrases, dates, English, emoji) do not move. Refreshing and the cache are as for `rank`.

### shutdown and errors

`{"jsonrpc":"2.0","method":"shutdown"}` is a notification and needs no answer.

Report errors with a JSON-RPC `error` object. `-32601` (method not found) means the capability is not offered; it is not asked for again
until a reload. The text of an error is not recorded.

## When a plugin is not called

- in boxes a program marks as password or private; nothing is sent there;
- in programs opened before Zhiyi was updated, until they are reopened;
- for symbol input, U / V mode and the English candidates mixed into Chinese typing;
- for Jyutping (word choice and sentences);
- for the candidates that "Direct aux codes in sentences" of shuangpin reads; the built-in model still orders these;
- while the feature's switch is off, or the plugin needs confirmation, cannot be used or is turned off.
