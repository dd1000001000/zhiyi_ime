# Model plugins (experimental)

[中文](model-plugins.md)

A plugin is a **separate program** started by Zhiyi's background service `zhiyi-server.exe` to
suggest **next words** (`next`) or to **choose among candidates** (`rank`). It exchanges JSON-RPC 2.0
messages with the service over standard input and output, so any language will do. Off by default;
the protocol is version 0 and may change incompatibly.

SDK, examples and a checking tool: <https://github.com/dd1000001000/zhiyi_ime_SDKs>.

> **Read this first.** A plugin receives the pinyin and candidate lists typed with it, and the text
> before the caret (see [privacy.en.md](privacy.en.md)). It is a program running with your account's
> rights: it may use the network and read and write files. Zhiyi does not review third-party plugins
> and cannot promise anything for them.

## Installing and turning on

1. Put the plugin's folder at `%USERPROFILE%\zhiyi\plugins\<id>\` (with a chosen data folder,
   `<data folder>\zhiyi\plugins\<id>\`). `<id>` is lower-case letters, digits, `.`, `_` and `-`,
   starting with a letter or digit, 64 characters at most.
2. Open "Settings > Advanced > Experimental: your own models", turn the switch on and choose the
   plugin for "Next words" or "Word choice".
3. Check the command in the confirmation dialog and answer "Yes". "Apply" saves the choice.

The confirmation is kept on this computer (`%LOCALAPPDATA%\zhiyi\plugin_consent.json`), not in
backups, and holds on this computer only. A change of any byte of `plugin.json`, or of the program's path, needs a new confirmation
("Reload"). **Changing only scripts or other files does not ask again.**

## plugin.json

```json
{
  "protocol": 0,
  "name": "My model",
  "version": "0.1.0",
  "description": "optional",
  "command": ["python", "main.py"],
  "capabilities": ["next", "rank"],
  "combine": "replace",
  "env": {"MY_MODEL": "model.gguf"}
}
```

| Field | Meaning |
|---|---|
| `protocol` | required, the integer 0 |
| `name`, `version` | required strings (256 and 64 bytes at most) |
| `description` | optional (2048 bytes at most) |
| `command` | required array of strings (64 at most); the first is a `.exe` or an interpreter's name |
| `capabilities` | required: `"next"`, `"rank"` or both |
| `combine` | optional, word choice only: `"replace"` (default, the plugin's scores decide) or `"add"` (built-in score plus the plugin's) |
| `env` | optional environment variables to add or override |

The file is UTF-8, 64 KB at most.

`command[0]` is resolved to an absolute path when you confirm:

- with `\` or `/` it is a path; a relative one starts at the plugin's folder;
- a bare `xxx.exe` is looked for in the plugin's folder, then in `PATH`;
- a bare name (such as `python`) is looked for in `PATH` (never in Zhiyi's install folder or the
  current folder);
- `.bat`, `.cmd` and `.ps1` cannot be started directly: name the interpreter's `.exe`.

A plugin whose command line and environment are too long to be shown whole in the dialog (about 2000
characters) cannot be confirmed.

## How it runs

- The working folder is the plugin's folder; the environment is the service's plus `PYTHONUTF8=1`,
  `PYTHONUNBUFFERED=1` and `env`.
- No window, below-normal priority; the plugin and its child processes end when the service does.
- Started when first needed, stopped after 10 minutes without requests.
- **Standard output carries protocol messages only.** Log to standard error (kept as `plugin.log` in
  the plugin's folder, about 1 MB at most).
- To stop it the service sends `shutdown` and closes standard input; after about 2 seconds it is
  ended.
- `initialize` must be answered within 120 seconds of the start. A request waiting 60 seconds without
  any answer counts as hung and the process is ended. There is no other time limit: a slow answer
  only shows later.
- After a crash, a hang or an over-long line it is restarted after a pause (1, then 5 seconds); three
  failures within 10 minutes turn it off until "Reload".

## Protocol 0

One UTF-8 JSON object per line, ended by `\n` (`\r\n` accepted), 1 MB per line at most, 64 levels of
nesting at most. Notifications from the plugin are ignored. `NaN` and `Infinity` count as `null`. At
most one request per capability is with the plugin at a time; answers with a stale `id` are ignored.

### initialize

```json
{"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocol":0,"client":{"name":"zhiyi","version":"1.8.0"},"capabilities":["rank"]}}
{"jsonrpc":"2.0","id":1,"result":{"protocol":0}}
```

`capabilities` is what the user lets this plugin do (offered by the manifest and chosen in Settings).

### next (next words)

Called after a word is committed.

```json
{"jsonrpc":"2.0","id":2,"method":"next","params":{"lang":"en","context":"Thank you for ","count":5}}
{"jsonrpc":"2.0","id":2,"result":{"words":["your",{"text":"the","p":0.12}]}}
```

- `lang` is `"zh"` or `"en"`; `context` is the text before the caret (line breaks are `\n`), no longer
  than set in Settings; `count` is how many words at most (1–10, the candidates per page).
- `words` are best first. Each is a string or `{"text":…,"p":…}`; with a `p` (probability) under
  `laya.next_min_probability` a word is dropped. Words over 32 UTF-16 units, with control characters,
  blank or repeated are dropped; a list with nothing left counts as empty.
- The plugin's words **replace** the built-in model's. An empty list means no next words this time; a
  `null` or malformed `result` means no opinion, and the built-in ones are shown (none when the
  recommendation model is off).
- While the plugin is not up yet, the built-in model answers. Once it is, next words wait for its
  answer and none are shown meanwhile, so answer quickly.
- The next-words switch on the General page applies to plugins too.

### rank (word choice)

The first page of pinyin (full, initials, shuangpin) and Wubi candidates; not called with fewer than
two candidates to compare.

```json
{"jsonrpc":"2.0","id":3,"method":"rank","params":{"scheme":"pinyin","input":"gongshi","pinyin":"gong'shi","context":"这道题要用",
  "candidates":[{"text":"公司","kind":"word"},{"text":"公式","kind":"word"},{"text":"攻势","kind":"word"}]}}
{"jsonrpc":"2.0","id":3,"result":{"scores":[-3.1,-0.2,null]}}
```

- `scheme` is `"pinyin"` or `"wubi"`; `input` is the typed code; `pinyin` is the full pinyin of the
  first candidate covering the whole code (syllables separated by `'`; empty for Wubi).
- `context` is at most the smaller of the Settings value and `laya.context_chars` (default 128)
  characters; unlike for next words, its line breaks may be `\r\n` or `\r`.
- `candidates` are those covering the whole code (up to two pages by default), without pinned words;
  `kind` is `"word"` (a dictionary word) or `"sentence"` (a composed sentence).
- `scores` has one entry per candidate, higher is better (logits or ln p); `null` means no opinion on
  that candidate. A `null` `result`, or a wrong length or type, means no opinion at all. **Only a
  candidate with a score can go first** (with either `combine`); to keep the built-in result answer
  `"result": null`.
- `"replace"`: the scored candidate with the highest score goes first. `"add"`: the built-in model's
  log score (`-ln(position)` when not every candidate has one) plus the log-softmax of the plugin's
  scores; the highest goes first. In `"add"`, the same score for every candidate is no opinion.
- Only the winner moves; the others keep their order, and ties keep the order they had. With "full
  pinyin first" on and candidates spelling the input in full, only those can win.
- The built-in result is shown at once and refreshed when the plugin answers. If you typed on, paged
  or moved the highlight meanwhile, the answer is not used; Space always commits the first candidate
  that is shown.
- The same input, context and candidates are answered from a cache without asking again.

### shutdown and errors

`{"jsonrpc":"2.0","method":"shutdown"}` is a notification, not answered. Report errors with a
JSON-RPC `error` object; `-32601` (method not found) means the capability is not offered, and it is
not asked again until "Reload". The text of an error is not recorded.

## When a plugin is not called

- in fields a program marks as password or private (nothing is sent);
- in programs opened before Zhiyi was updated that still use the old component (until reopened);
- for ranking English candidates, symbol input and U / V mode;
- while it needs confirmation, cannot be used or is turned off after failures.

## Status

"Settings > Advanced" shows how the plugins are doing, from
`%LOCALAPPDATA%\zhiyi\plugin_status.json` (state, last error, request count, median and 95th
percentile time); nothing you typed is in it. After changing a plugin click "Reload".
