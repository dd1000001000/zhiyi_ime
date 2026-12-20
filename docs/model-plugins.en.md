# Model plugins

[中文](model-plugins.md)

A plugin is a **separate program** started by Zhiyi's background service `zhiyi-server.exe` to
suggest **next words** (`next`), to **reorder candidate words** (`rank`) or to **score, or write, whole
sentences** (`compose`), and also to **translate** candidates in learning mode (`translate`) or **recognize speech** (`voice`; the
protocol of these two is in section 7 of the SDK's `protocol.en.md`). It exchanges JSON-RPC 2.0
messages with the service over standard input and output, so any language will do. Off by default;
the protocol is version 0 and may change incompatibly.

SDK, examples and a checking tool: <https://github.com/dd1000001000/zhiyi_ime_SDKs>.

> **Read this first.** A plugin receives the pinyin and candidate lists typed with it, and the text
> before the caret (see [privacy.en.md](privacy.en.md)). It is a program running with your account's
> rights: it may use the network and read and write files. Zhiyi does not review third-party plugins
> and cannot promise anything for them.

## Installing, choosing and updating

"Settings > Models" has one drop-down list for each of the three scenarios (word choice, sentence
composition, next words) and an "Installed models" list below. **The first entry is always "Zhiyi built-in"**:
the model that comes with Zhiyi. It is chosen the same way as a plugin, but it is installed with the input
method, starts no other program, needs no confirmation, and cannot be deleted or renamed. With "Zhiyi
built-in" in all three scenarios, no plugin runs.

**The Translation and Voice rows** (since 2026-12-10) only choose which model is used: their lists hold the
downloaded built-in models (the Zhiyi translator V5; SenseVoice-Small and Qwen3-ASR-0.6B) and the plugins that
declare `translate` / `voice`; there is no "Not used". The switches, the built-in models' downloads and how they
run are on the Learning page (translation) and the Voice input page (voice; recognition language, numbers and the
voice key). While a feature is off, its chosen plugin is kept in `plugins.translate_paused` / `plugins.voice_paused`:
the IME does not read these, so the plugin is not started and receives nothing; turning the switch on moves it back
to `plugins.translate` / `plugins.voice`. A plugin that is gone or unusable is still shown in the row, marked
"(missing)", with a "Fix" button that switches to a downloaded built-in model, or turns the feature off when there is
none (saved at once); it never switches to another plugin. A voice plugin needs a second confirmation after the first one ("Confirm voice": the recording
goes to the plugin; the dialog names its mode and whether it is `cloud`); until then the installed list says it needs the voice confirmation. A
recognition language the plugin's `voice.languages` lacks is sent as `auto` when listed, otherwise the voice
bar says "The plugin does not support this language". A translation plugin's targets come from its
`translate.targets`.

**The three scenarios are independent, and a plugin replaces the built-in model.** Each scenario uses either "Zhiyi built-in" or one plugin, in
any combination. **A scenario with a plugin is left entirely to the plugin and no longer goes through the built-in model**: no built-in scoring,
and no switch to the built-in model when the plugin fails. When the plugin gives no answer (not confirmed, crashed, timed out, empty or an error,
a private box), word choice and sentence composition keep the **default order** (dictionary / frequency, as with the recommendation model off) and
next words show **nothing**. The built-in model works only for the scenarios that still say "Zhiyi built-in"; with all three on plugins it does not
run and uses no memory. English word completion belongs to word choice: with a word-choice plugin, that plugin orders it (a `rank` request with `scheme` `"english"`, see "English word completion" below); when it cannot answer the words stay in frequency order and the built-in model is never used instead.

1. Click "Import…" and choose the plugin's .zip file (with `plugin.json` directly at the top level of the zip). The plugin is put
   at `%USERPROFILE%\zhiyi\plugins\<id>\` (with a data location chosen in Settings > Dictionary, `<data location>\zhiyi\plugins\<id>\`).
   The `<id>` comes from the zip file name: lower-case letters, digits, `.`, `_` and `-`, starting with a
   letter or digit, 64 characters at most. Importing only checks and copies files; nothing is run. You can
   also put the folder there yourself and click "Reload".
2. Choose the plugin in the drop-down list of a scenario (only plugins whose manifest offers that function
   are listed). **The first time you choose it**, a confirmation dialog shows the command it will run;
   check it and answer "Yes". "Apply" saves the choice.
3. **Update**: import a .zip with the same id again. You are asked "Replace (update) / Save under a
   new name / Cancel". "Replace" sends the old folder to the Recycle Bin, and the scenarios that used the
   plugin keep using the new version without choosing again. You are asked to confirm again when any
   file differs from what you confirmed; if you decline, those scenarios go back to "Zhiyi built-in".
4. **Delete**: select the plugin in the list and click "Delete"; the scenarios that used it go back to
   "Zhiyi built-in" (translation and voice switch to a downloaded built-in model, or turn off when there is none;
   a plugin kept while the feature is off is cleared too) and its folder goes to the Recycle Bin, and so does its data folder (next item).
5. **Data folder**: select the plugin in the list and click "Open plugin data folder" to open
   `%LOCALAPPDATA%\zhiyi\plugin-data\<id>\` (with a changed data location,
   `<data location>\zhiyi\local\plugin-data\<id>\`). The plugin's log `plugin.log` and what the plugin saves are
   there; it is not part of the plugin package, so changing files there needs no new confirmation.

The confirmation is kept on this computer (`%LOCALAPPDATA%\zhiyi\plugin_consent.json`; with a changed data
location, `<data location>\zhiyi\local\plugin_consent.json`), not in backups, and
holds on this computer only (the plugin folders themselves go with the export on the Dictionary page,
which asks first when they are large; imported on another computer, they are confirmed again there). **It covers the whole plugin package**: any file in the plugin's folder added,
removed, renamed or changed (scripts, programs, models, `plugin.json`), or another program path, needs a new
confirmation (asked automatically on an update; after editing files by hand click "Reload"). This holds alike
for imported plugins and folders you put there yourself. Only folders named `__pycache__` (Python's bytecode
cache) are left out. The plugin's folder may not hold links (junctions, symbolic links): with one the plugin
shows as unusable and cannot be confirmed. Zhiyi reads the whole folder before each start of the plugin (a
big model makes the start take a little longer; a plugin never confirmed is not read but shown as needing
confirmation), not while it runs: a folder changed while the plugin runs
keeps it running, and the next reload or IME restart asks for the confirmation again.
Consent withdrawn while the plugin runs (the consent file changed, or the confirmed program gone, say): it keeps running until the next reload ("Reload", a change of the plugin settings, the IME restarting), and Settings says the consent was withdrawn and it stops at the next reload; it is not started again until it is confirmed again.

## plugin.json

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
| `capabilities` | required: one or more of `"next"`, `"rank"`, `"compose"`, `"translate"` (glosses) and `"voice"` (speech recognition; it needs `"voice": {"mode": "final"}` or `"stream"` too). This version runs `"translate"` and `"voice"` of both modes (`"final"` recognizes the whole recording when you stop; `"stream"` recognizes while you speak, its text so far shown on the voice bar); both can be chosen in the Voice row. A name it does not know makes the manifest invalid. The protocol is in section 7 of the SDK's `protocol.en.md` |
| `generate` | optional boolean, default `false`. `true`: I write whole sentences for composition (`sentences` in my answer): ask me even when the composer made only one sentence |
| `combine` | retired, new plugins do not write it. `"replace"` (default) or `"add"`. **Since v2 `add` is treated as `replace`**: the built-in model does not run for a scenario a plugin serves, so there are no built-in scores to add; the field is still accepted but has no effect |
| `env` | optional environment variables to add or override |

The file is UTF-8, 64 KB at most.

`command[0]` is resolved to an absolute path when you confirm:

- with `\` or `/` it is a path; a relative one starts at the plugin's folder;
- a bare `xxx.exe` is looked for in the plugin's folder, then in `PATH`;
- a bare name (such as `python`) is looked for in `PATH` (never in Zhiyi's install folder or the
  current folder);
- `.bat`, `.cmd` and `.ps1` cannot be started directly: name the interpreter's `.exe`.

A plugin whose command line and environment are too long to be shown whole in the dialog (over 2000
characters) cannot be confirmed; its `plugin.json` is refused when it is read ("too long to show whole").

## How it runs

- The working folder is the plugin's folder; the environment is the service's plus `PYTHONUTF8=1`,
  `PYTHONUNBUFFERED=1`, `PYTHONPYCACHEPREFIX=<data folder>\pycache` and `env`: Python keeps its bytecode
  cache in the data folder, so only the first start compiles.
- **A plugin must not write into its own folder** (caches, logs, downloaded models, user data): any write
  there needs a new confirmation. Write into the plugin's data folder
  `%LOCALAPPDATA%\zhiyi\plugin-data\<id>\` instead (with a changed data location,
  `<data location>\zhiyi\local\plugin-data\<id>\`; `data_dir` in `initialize`, made by Zhiyi).
- No window, below-normal priority; the plugin and its child processes end when the service does.
- Started when first needed, stopped after 10 minutes without requests.
- **Standard output carries protocol messages only.** Log to standard error (kept as `plugin.log` in
  that data folder, about 1 MB at most).
- To stop it the service sends `shutdown` and closes standard input; after about 2 seconds it is
  ended.
- `initialize` must be answered within 120 seconds of the start. A request waiting 60 seconds without
  any answer counts as hung and the process is ended. There is no other time limit: a slow answer
  only shows later.
- After a crash, a hang or an over-long line it is restarted after a pause (1, then 5 seconds); three
  failures within 10 minutes turn it off until "Reload".

## Protocol 0

One UTF-8 JSON object per line, ended by `\n` (`\r\n` accepted), 1 MB per line at most, 64 levels of
nesting at most. Notifications from the plugin are ignored. An answer that is not valid UTF-8 (an invalid byte or a lone surrogate) fails at once and is not a crash; the same request is sent again at most twice, then given up, and the status names the cause (except the `initialize` answer: not sent again, a failed start). `NaN`, `Infinity` and a number outside
double range (`1e999`) count as `null` (that one score has no opinion). At
most one request per capability is with the plugin at a time; answers with a stale `id` are ignored.

### initialize

```json
{"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocol":0,"client":{"name":"zhiyi","version":"1.8.0"},"capabilities":["rank"],"data_dir":"C:\\Users\\me\\AppData\\Local\\zhiyi\\plugin-data\\my-model"}}
{"jsonrpc":"2.0","id":1,"result":{"protocol":0}}
```

`capabilities` is what the user lets this plugin do (offered by the manifest and chosen in Settings).
`data_dir` is a folder the plugin may write in (missing with older versions). An `error`, a `protocol`
other than 0, or an answer that is not valid UTF-8 is a failed start.

### next (next words)

Called after a word is committed.

```json
{"jsonrpc":"2.0","id":2,"method":"next","params":{"lang":"en","context":"Thank you for ","count":5}}
{"jsonrpc":"2.0","id":2,"result":{"words":[{"text":"your","p":0.31},{"text":"the"}]}}
```

- `lang` is `"zh"` or `"en"`; `context` is the text before the caret (line breaks are `\n`), no longer
  than the "Context" of the Next words row (`context.next`, 256 by default); `count` is how many words at most (1–10, the candidates per page).
- `words` are best first. Each is an object `{"text":…,"p":…}`: `p` is the probability (0 to 1), optional, left out when unknown (a plain
  string is still accepted for compatibility, but a new plugin should use objects only); with a `p` under
  `laya.next_min_probability` a word is dropped. Words over 32 UTF-16 units, with control characters
  (C1 included) or bidirectional controls, blank (nothing but spaces and invisible characters such as U+00A0,
  U+200B, U+FEFF) or repeated are dropped; a list with nothing left counts as empty.
- With a next-words plugin chosen, **all** words come from it; there are no built-in next words. An empty list, a `null` or malformed
  `result`, an error, a timeout or a plugin that is not up yet all mean no next words this time: the built-in model is **not** used instead.
  Next words wait for the plugin's answer and none are shown meanwhile, so answer quickly.
- The next-words switch on the General page applies to plugins too.

### rank (word choice)

The **words** on the first page of pinyin (full, shuangpin) and Wubi candidates, and the word completions of English typing
(`scheme` `"english"`, below); not called
with fewer than two words to compare, nor when the first candidate covering the whole code is a
composed sentence (that is `compose`'s job). Word choice only **reorders** dictionary words; it never makes new ones.

```json
{"jsonrpc":"2.0","id":3,"method":"rank","params":{"scheme":"pinyin","input":"gongshi","pinyin":"gong'shi","context":"这道题要用",
  "candidates":[{"text":"公司","kind":"word"},{"text":"公式","kind":"word"},{"text":"攻势","kind":"word"}]}}
{"jsonrpc":"2.0","id":3,"result":{"scores":[-3.1,-0.2,null]}}
```

- `scheme` is `"pinyin"`, `"wubi"` or `"english"`; `input` is the typed code (the typed letters for `english`); `pinyin` is the full pinyin of the
  first candidate covering the whole code (syllables separated by `'`; empty for Wubi; absent for `english`).
- `context` is at most the "Context" of the Word choice row (`context.rank`, 0–1024, 128 by default; for `compose` the
  Sentences row's `context.compose`) characters, whatever the built-in model's window; unlike for next words, its line breaks may be `\r\n` or `\r`.
- `candidates` are those covering the whole code (up to two pages by default), without pinned words, in the **default order** (dictionary /
  frequency), not an order made by the built-in model;
  `kind` is `"word"` (a dictionary word; composed sentences go to `compose`, but older versions sent
  `"sentence"` here too, so tolerate it).
- `scores` has one entry per candidate, higher is better (logits or ln p); `null` means no opinion on
  that candidate. A `null` `result`, or a wrong length or type, means no opinion at all. **Only a
  candidate with a score can go first**; to keep the default order answer `"result": null`.
- The scored candidate with the highest score goes first (with General > "Put the pick" set to Second, it goes second when it is not the default first candidate, which stays first; `laya.promote_position`).
- Only the winner moves; the others keep their order, and ties keep the order they had. With "full
  pinyin first" on and candidates spelling the input in full, only those can win.
- The default order is shown at once and refreshed when the plugin answers. If you typed on, paged
  or moved the highlight meanwhile, the answer is not used; Space always commits the first candidate
  that is shown. Without an answer the default order stays; the built-in model's order is not put in its place.
- The same input, context and candidates are answered from a cache without asking again.

#### English word completion (`scheme` `"english"`)

With a word-choice plugin chosen, the word completions of the letters typed in English word mode are ordered by that plugin too, with the
same `rank` method (the manifest needs nothing extra for it):

```json
{"jsonrpc":"2.0","id":5,"method":"rank","params":{"scheme":"english","input":"th","context":"Thank you for ","candidates":[{"text":"the","kind":"word"},{"text":"this","kind":"word"},{"text":"that","kind":"word"}]}}
{"jsonrpc":"2.0","id":5,"result":{"scores":[-0.4,-2.9,null]}}
```

- **There is no `pinyin` member**; `input` is the typed letters, `candidates` the words Zhiyi lists for them (at least 2, in word-frequency
  order, all `kind` `"word"`).
- The answer is one score per candidate, on the scale of word choice. **The ordering differs:** every candidate with a score is put in
  front, stably sorted by score (best first); candidates without a score (`null`) keep their relative order behind them. No score at all (or
  `result: null`) is no opinion: the words stay in frequency order.
- A scheme your model does not handle (it only knows Chinese, say) must be **abstained** on: answer `{"result": null}` or `null` for every
  entry. Do not answer with an error, and never with `-32601` (that turns off all of word choice).
- With a word-choice plugin chosen, English completion **never falls back to the built-in model**: when the plugin cannot answer (not
  confirmed, crashed, timed out, abstained, a private box) the words stay in frequency order.
- Nothing is sent from private or password boxes; the same (settings, letters, context, candidates) is answered from a cache.

### compose (sentence composition)

For **pinyin** input only: when a long run of pinyin is typed and the first candidate covering the whole code is a sentence built by the
default composer (not a dictionary word), the pinyin has to become whole sentences. With a compose plugin chosen, **the plugin does that** and the built-in model does not take
part. It can **choose** (score the few whole sentences the default composer builds) or **write** (write sentences itself; Zhiyi checks
that they read as the typed pinyin before showing them), and may do both. A plugin that only scores keeps working unchanged.

```json
{"jsonrpc":"2.0","id":4,"method":"compose","params":{"scheme":"pinyin","input":"jintiantianqihenhao","pinyin":"jin'tian'tian'qi'hen'hao","context":"周末出门前看了看窗外，",
  "candidates":[{"text":"今天天气很好","kind":"sentence"},{"text":"今天天气很号","kind":"sentence"},{"text":"金天天气很好","kind":"sentence"}]}}
{"jsonrpc":"2.0","id":4,"result":{"scores":[-12.4,-31.0,null],"sentences":[{"text":"今天天气很好啊","score":-9.8},{"text":"今天天气真好","score":-10.2}]}}
```

- When it is called: on the first pinyin page, when the first candidate covering the whole code is a
  composed sentence and there are at least 2 such sentences; a plugin whose manifest says `"generate": true` is asked with just one too.
  Not when the composer made no sentence, nor for Wubi, English or U / V mode, nor when that first candidate is a word, so on one page
  either word choice or composition is asked, never both.
- `candidates` are the **hints**: 1 to 16 whole sentences of the default composer (no model, frequency based; 2 to 16 for a plugin
  without `generate`), each at most 256 UTF-16 units; `input` is at most 128 bytes. Beyond that nothing is sent. The other fields are as
  for `rank`.
- `scores` (optional): one per hint, the rules of `rank` (higher is better, `null` is no opinion; a wrong length makes this member ignored).
- `sentences` (optional): sentences the plugin wrote, `[{"text":…,"score":…}]`, 16 read at most, 1 to 64 characters each. **Zhiyi checks that each
  one reads as the typed pinyin** (every character must be one of the readings the dictionary gives it for its syllable;
  the last unfinished syllable may be completed; fuzzy pinyin counts when on; `huar` may be written 花儿) and
  drops what does not, without showing it or reporting an error. Repeats of a hint or of another candidate are merged or dropped; at most
  `16 - number of hints` are added to the page. Once the hints and your sentences are ordered by score, **up to three sentences per reading stay
  in front**, up to five in total. Learned and pinned entries keep their places. The rest move to the end of the list. Give the best answer the highest score and list it first.
- `scores` and `sentences` share one scale: the sum of the characters' log-probabilities (not length-normalised). With nothing usable in
  either, there is no opinion.
- The hints and the written sentences are put in the order of their scores, highest first, and the first is marked as recommended; hints
  without a score come after the scored ones (so with `sentences` only and no scores for the hints, your sentences go in front of all of them). Words and pinned candidates (custom phrases, date, English, emoji) do not move. Timing and
  the cache are as for `rank`: the default order is shown first and refreshed when the plugin answers; Space always commits the first
  candidate that is shown.
- Without an answer the sentences stay in the default composer's order; the built-in model's composition is not put in its place.

### shutdown and errors

`{"jsonrpc":"2.0","method":"shutdown"}` is a notification, not answered. Report errors with a
JSON-RPC `error` object; `-32601` (method not found) means the capability is not offered, and it is
not asked again until "Reload". The text of an error is not recorded.

## When a plugin is not called

- in fields a program marks as password or private (nothing is sent);
- in programs opened before Zhiyi was updated that still use the old component (until reopened);
- symbol input, U / V mode and the English candidates mixed into Chinese typing (English word completion is sent to a word-choice plugin only, see above);
- while it needs confirmation, cannot be used or is turned off after failures.

In those cases a scenario with a plugin **does not switch to the built-in model**: word choice and sentence composition stay in the default
order, and no next words are shown.

## Status

"Settings > Models" shows how the plugins are doing, from
`%LOCALAPPDATA%\zhiyi\plugin_status.json` (with a changed data location,
`<data location>\zhiyi\local\plugin_status.json`; state, last error, request count, median and 95th
percentile time; also whether its consent was withdrawn while it still runs); nothing you typed is in it. After changing a plugin click "Reload".
