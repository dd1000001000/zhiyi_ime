# Privacy: user experience improvement program

[中文](privacy.md)

Zhiyi IME's user experience improvement program has two tiers. **Both are off by default**; nothing
is recorded unless you check them in the installer or in Settings > Privacy.

| Tier | Option | Setting (`%USERPROFILE%\zhiyi\default.json`) |
|---|---|---|
| 1 | Join the user experience improvement program | `privacy.experience_program` |
| 2 | Allow collecting your input | `privacy.collect_input` |

- Tier 2 needs tier 1: checking tier 2 asks for confirmation and checks tier 1 too; unchecking tier
  1 unchecks tier 2.
- **Everything stays on your computer and is never uploaded.** Others see it only if you send the
  files yourself (for example, a `collect_diagnostics.ps1 -IncludeLogs` bundle sent to the
  developers).
- Unchecking stops recording at once and keeps the existing records; "Delete all records" in
  Settings > Privacy deletes the records of both tiers, and the
  [diagnostic log](#diagnostic-log-off-by-default-not-part-of-this-program).
- The records are written by the background service `zhiyi-server.exe`; see
  `engine/src/experience_log.cc`.

## Tier 1: basic information

File: `%USERPROFILE%\zhiyi\logs\experience.jsonl`, one JSON record per line; at 1 MB it is renamed
to `experience.1.jsonl` (only that one old file is kept). Every record has `t` (UTC time) and
`event` (the record type).

| Record | Written | Contents |
|---|---|---|
| `start` | when the background service starts | `version` IME version; `windows` Windows version number; `cpu_count` logical CPUs; `memory_gb` memory size (GB) |
| `config` | when first enabled and when settings change | `settings`: Chinese input (pinyin / Wubi), pinyin scheme, pinyin style (full / shuangpin) and shuangpin scheme, fuzzy pinyin and its pairs, self-learning, candidates per page, font size, theme, interface language, recommendation model on/off, English spelling correction, English word mode, renderer, horizontal / vertical layout, whether input collection is allowed, the update reminder switch, the 4 switch keys and the tap Shift / Ctrl setting |
| `health` | checked every 30 minutes, written only after errors or when the recommendation model state changes | `errors` responses that could not be built (the key then reaches the program unhandled); `laya` recommendation model state (off / ready / failed) |

Tier 1 does **not** include anything you type, any keys, the programs you use, or usage counts.

## Tier 2: input

Files: `%USERPROFILE%\zhiyi\logs\input-YYYYMMDD.jsonl` (one per UTC day). Only the last 7 days are
kept, and 10 MB in all at most: the oldest files are deleted first.

### `input`: one record per input

From the first key the IME handles for an input (e.g. the first pinyin letter) to its commit or
cancel:

| Field | Contents |
|---|---|
| `t` | time written (UTC) |
| `app` | file name of the program typed into, e.g. `WINWORD.EXE` |
| `window_title` | title of its foreground window (often the document or page title) |
| `mode` | input mode: pinyin / wubi / mixed / english / symbol |
| `keys` | the keys the IME handled in this input, e.g. `["n", "i", "SPACE"]` (including backspace, arrows, paging and digit picks) |
| `code` | the typed code, e.g. the pinyin `nihao` |
| `candidates` | the page of candidates shown before the commit, and which one was recommended |
| `picked` | the position picked (from 0; -1 when not picked from the candidates) |
| `committed` | the committed text (empty when cancelled) |
| `laya_context` | the context given to the recommendation model: the text before the caret when this input started (up to 128 Chinese / 192 English characters). It is read from the input box, so it may contain text not typed with Zhiyi IME, such as pasted text or what the box already held; where the program does not allow reading it, the text committed with Zhiyi IME before |
| `plugin_ranked` | only present when a model plugin ranked that page (see "Model plugins" below) |
| `duration_ms` | how long the input took, in milliseconds |

### `stats`: usage statistics every 30 minutes

`minutes` period length; `keys` keys handled by the IME; `latency_ms_buckets` key handling time
distribution (counts under 5, 10, 20, 50, 100, 200 ms and 200 ms or more); `max_latency_ms` longest
time; `picks_by_position` picks of candidates 1 to 10; `picks_with_recommendation` picks while a
recommendation was shown; `recommendation_picked` of those, picks of the recommendation;
`laya_calls`, `laya_reordered`, `laya_last_ms` recommendation model calls, reorderings and the
latest inference time. Pages a model plugin ranked are counted apart, in
`plugin_picks_with_recommendation` and `plugin_recommendation_picked` (present only when not 0), not
as the recommendation model's.

### Never recorded, even in tier 2

- **Keys the IME does not handle**: letters typed straight into the program in English mode,
  shortcuts (such as Ctrl+C), and other keys pressed outside an input.
  (If such text is before the caret, it appears in `laya_context` as context.)
- **Password fields**: Windows turns the IME off in password fields, so those keys never reach it;
  the IME also never reads the text of password fields or other fields marked private. Some programs
  let the IME be used in such a field: when the program marks it as password or private, what is typed
  there is not recorded either, not learned (no word choices, no English words) and not sent to
  plugins; next words come from the built-in model only,
  from the word just committed, which is not kept (with a next-words plugin chosen there are none).
- Identity information such as user name, computer name, IP address or hardware serial numbers,
  and full file paths.

## Profile statistics (on by default; not part of this program)

The numbers on Settings > Profile are added up per **local date** by the background service in
`%USERPROFILE%\zhiyi\profile_stats.json` (under `<data folder>\zhiyi\` when you chose another data folder).
They **stay on this computer and are never uploaded**; a backup you export has them. Uninstalling with "Remove user data"
deletes them. The switch and the "Clear statistics" button are on Settings > Privacy, config key `profile.enabled`
(the installer's user experience improvement program page has the same box, checked by default). Turned off, nothing
more is counted and the numbers stay until you clear them. Only the last `profile.keep_days` days (400) are kept.

One entry per day, numbers only:

| Field | Meaning |
|---|---|
| `typing.<language>.<method>.han` | Chinese characters committed |
| `typing.<language>.<method>.latin` | English words committed (a run of Latin letters is one word) |
| `typing.<language>.<method>.commits` | Commits (only those with Chinese characters or English words) |
| `models.<provider>.word` / `sentence`: `use`, `top`, `helped` | Word choice, sentences: picks on a page with this model's recommendation (✦), picks of the ✦ one, and picks of the ✦ one that the model moved to the first place |
| `models.<provider>.next`: `shown`, `taken`, `first` | Next-word pages shown, next words picked, picks of the first one |
| `models.<provider>.translate.use` | Committed translations made by this translation model |
| `models.<provider>.voice`: `use`, `han` | Voice commits and their Chinese characters |
| `models.<provider>.<scene>.lat`, `timeout` | Calls per time bucket (`profile.latency_bounds_ms`). Built-in model: each real model run for word choice, sentences (while typing and in the background) and English words (cache hits are not counted) and each next-words list it made; the built-in translation model: each page of candidates it translated; the built-in voice recognizer: each recording it turned into text (neither counts loading the model); plugins: each successful answer. Plugin calls that timed out. The built-in model's times in private boxes are not kept |

Also kept: `first_day` (the first day counted), `names` (plugin ids with the plugin name last seen) and
`latency_bounds_ms` (the bucket bounds). Languages are `hans` / `hant` / `en`; methods `full`, `shuangpin`, `zhuyin`,
`jyutping`, `wubi`, `table:<id>`, `english`, `voice`, `next` (next words), `translate` (committed translations);
providers `builtin:<model name>` or `plugin:<plugin id>`.

**Never recorded**: what you type, the words picked, the candidates; the program typed in; the time of day (only the
date); anything in password and private input boxes; the text of custom phrases (and the built-in date and time).
Punctuation, symbols, emoji, digits and spaces are not counted.

Known limits: letters typed in English (ASCII) mode go to the program without the IME and are not counted; the counts
are what the IME commits, also in the few old programs that drop a commit; when another plugin takes over a plugin id,
their numbers add up.

## Context read by the recommendation model (not part of this program)

To recommend candidates by context, the IME reads the text before the caret when you
start typing and gives it to the recommendation model running on your computer; as many characters as the
largest "Context" of the Models page's rows that is in use (256 at most by default, up to 1024; the built-in
model reads at most 512 for word choice, 640 for sentences). The text is only
used in memory: **nothing is sent over the network or written to a file**; only tier 2 writes it to
`laya_context` as listed above. Password fields and fields marked private are never read. Turning
off all three of picking words by context, composing long input by context and next words on the General page
(`laya.rank`, `laya.compose`, `laya.next_words`; the old `laya.enable` of 1.9.0 and before is read as the first two)
stops the reading too (unless a translation or voice plugin is chosen, see below, or learning mode uses the built-in
translation model).
When a graphics card is chosen as the device on the General page, the model runs on it through
Microsoft's DirectML component; the text is still only processed in this computer's memory and
video memory. The IME turns off ONNX Runtime's own usage events; under its license terms DirectML
may collect usage information through Windows diagnostic data, which the Windows "Diagnostics &
feedback" settings control. It does not go through the IME and does not contain what you type.

## Model plugins (off by default; not part of this program)

"Settings > Models" lets a program you installed (a plugin, see
[model-plugins.en.md](model-plugins.en.md)) choose among candidates or composed sentences, suggest next
words, translate candidates or recognize speech. A plugin
replaces the built-in model for the scenario it is chosen for: that scenario does not go through the built-in model, and when the plugin gives no answer the default order is shown (no next words for next words). A plugin
runs only after you choose it for a scenario under Settings > Models and confirm it in the dialog (a voice plugin needs a second confirmation).
While translation or voice input is switched off (on the Learning page or the Voice input page), the chosen translation / voice
plugin does not run and receives nothing; the settings program only keeps its name in `plugins.translate_paused` /
`plugins.voice_paused` so it is used again when the switch is turned back on.

A plugin receives:

- **For word choice**: **every code, pinyin and candidate list** typed with it (the candidates include
  words you added and words of imported word lists), and the text before the caret. Typing English
  words counts as word choice too: the letters you typed and the dictionary words offered for them.
- **For sentence composition**: **every run of pinyin and the whole sentences the input method's default composer (no model) built
  for it** (up to 16), and the text before the caret; the plugin may write sentences of its own, and Zhiyi shows only those that read as the typed pinyin.
- **For next words**: after each commit, the text before the caret and the language (Chinese or
  English).
- **For translation**: the candidates on a learning-mode page that the language pack has no gloss for (one
  page at most, words you added included), their language and the target language, and the text before the caret.
- **For voice**: the microphone recording when you end it (or streamed while you speak, by the plugin's mode);
  **not** the text before the caret.
- The text before the caret is at most as long as the "Context" of that row on the Models page
  (`context.rank` / `compose` / `next` / `translate`, 0–1024 characters, 0 = none; 128 / 128 / 256 / 32 by
  default); programs that are already open read more than about 170 Chinese characters only once reopened. It is read from
  the input box, so it may contain text not typed with Zhiyi, and it **includes what you have just
  committed** (picked candidates, the text of custom phrases); **it is read even when the
  recommendation model is off**.

A plugin does **not** receive program names, window titles, your settings, lexicon files or records,
and it is not told which candidate you picked (though committed text is part of the text before the
caret it gets later). Nothing is sent from a field the program marks as password or private, and a voice plugin gets no recording there; there a scenario with a plugin has no model
either (default order for word choice and composition, no next words).
Programs opened before Zhiyi was updated still use the old input method component: **they mark
password fields only once reopened**.

**A plugin is a program running with your account's rights**: it may use the network, read and write
your files and keep what it receives. Zhiyi does not review third-party plugins and cannot promise
anything for them. Only run plugins you trust.

The files Zhiyi itself writes for plugins stay on this computer and hold nothing you typed:
`%LOCALAPPDATA%\zhiyi\plugin_consent.json` (the plugins, commands and times you confirmed; a
confirmation holds on this computer only: its hash includes a digest of the whole plugin folder and
Windows' machine identifier) and `plugin_status.json` (state, request counts and timings). `plugin.log` in
the plugin's data folder `%LOCALAPPDATA%\zhiyi\plugin-data\<id>\` is what the plugin itself wrote to its
error output (about 1 MB at most); what is in it is up to the plugin. Files a plugin keeps for itself belong
in that folder too. With a
data location chosen in Settings > Dictionary, these files (and `plugin-data\<id>\`) are in
`<data location>\zhiyi\local\`.

## Let AI change settings (off by default; not part of this program)

With "Let AI change settings (MCP)" on in Settings > Playground and an AI app connected to `zhiyi-mcp.exe` (see
[Let AI change settings](settings-mcp.en.md)), the AI gets the following when it calls a method that is on. AI apps
usually send it to their own provider:

| Method | What it gets |
|---|---|
| See settings | the settings open to AI and their current values, **also those whose method is off**: for example whether self-learning, typing statistics or input collection is on, and which plugin is chosen |
| The methods whose name starts with "Change" | the settings it changed, with the old and new values |
| See settings, while "Change models and plugins", "Change voice input" or "Change learning translations" is on | also the names of the plugins and graphics cards it can choose |
| See skins, Switch skins | the names of the installed skins and the one in use |
| See its changes | the settings the AI changed, not the ones you changed yourself |

- **Never given through MCP**: what you type, the lexicon, custom words, phrase contents, learning records, statistics,
  logs, recordings, file paths and user names. Imported tables, Shuangpin schemes and aux-code schemes go by a code
  instead of their name.
- The AI app starts `zhiyi-mcp.exe`, which talks only to Zhiyi's background service on this computer. It uses no
  network and writes no file.
- The AI can turn self-learning on or off; while it is on, words you pick are kept on this computer.
- These methods are off by default; think before you turn them on:
  - **Change privacy and logs**: the AI can turn on input collection and the diagnostic log, which keep typed content
    on this computer. No method reads them, but an AI that can read files can look in the log folder itself.
  - **Change models and plugins**: the AI can hand word choice, sentences, next words, translation or voice to a plugin
    you have confirmed. The plugin receives what you type, the text before the caret or your recordings, and may go
    online (see "Model plugins" above). While this method is off, the AI cannot switch on something a plugin does; when
    it is already on, another input method can still let the plugin receive more.
- The changes are recorded in `ai_changes.json` in the user data folder: time, the name the AI app gives itself, the
  method, what was changed, old and new values. The last 200 are kept; a backup you export has them.
- The switches only cover an AI that uses MCP. One that can read files or run commands on this computer can read
  Zhiyi's files without it.

## Offline translation (not part of this program)

With "Translation" turned on on the Learning page and the Zhiyi translation model used in the Translation row of Settings > Models, candidates the language pack lacks and the text before
the caret (the Translation row's "Context", 32 characters by default, at most 120 for the built-in model) are given to the translation model running on this computer
(llama.cpp's `llama-server.exe`, listening on 127.0.0.1 only with a random key). The text is only
processed in this computer's memory and video memory, **never sent over the network**; translations
are remembered in memory only, not written to a file. The model and its runtime are downloaded from
GitHub or its ModelScope mirror only on "Download" or "Update" (see "Update check" below).

## Voice input (not part of this program)

Only after voice input is turned on on the Voice input page and the voice key is pressed does the
background service open the microphone; it closes it as soon as the key is pressed again, stop is
clicked, Esc is pressed or the input box is left (the microphone icon on the taskbar shows exactly
this time). The recording is turned into text in memory, **never saved and never sent anywhere**,
and the text is not written to any log. The voice model is downloaded from GitHub or its ModelScope
mirror only when "Download" or "Update" is clicked. With a voice plugin chosen in the Voice row, the recording is
handed to that plugin after a second confirmation (see "Model plugins" below); a plugin that declares
`cloud` sends it over the network.

## Update check (not part of this program)

"Tell me when a new version is available" in Settings > Updates (on by default, setting
`update.notify`) downloads the version information of the latest release (`latest.json`) when
Settings opens; "Check for updates" downloads it too. This is a plain file download:
**no IME data or records are sent**. The installer is downloaded only after "Update now", and is
started only after its signature and SHA-256 are verified.

Download sources (from 1.8.0): the version information, the installer, the models and the
language packs are on GitHub Releases and on a
[mirror](https://www.modelscope.cn/models/dd1000001000/zhiyi_packages/files) at ModelScope
(Alibaba Cloud). Wherever you are, every check asks **both at once** and uses the first valid
answer; downloads start from that host (or from the host that finished this session's last
download) and move to the other one when a connection keeps
failing, a file is missing or the download is too slow. There is no setting for it, and nothing
guesses your location from your IP address or region. So every check contacts both GitHub and
ModelScope, and both see the visitor's IP address, the program version (User-Agent) and the paths
asked for (from which they can tell which components are installed, such as the translation model
or a voice model); no cookies and nothing else are sent. Every file is checked against the signed
manifest and its SHA-256 whichever host sent it: the mirror is only another place to fetch from
and cannot change the content.

Language packs in Settings > Learning work the same way: the pack list (`glossary.json`) is
downloaded when Settings opens (with the reminder above on) and on "Check" or "Check all", a pack
file on "Download" or "Update to vN", and both are used only after their signature and SHA-256
are verified. Translations are looked up on this computer; nothing you type is sent.

The auxiliary-code shape data comes with the installer and is never downloaded; picking
characters by auxiliary code happens on this computer.

## Backups (not part of this program)

A backup made with "Export…" in Settings > Dictionary holds the settings, the lexicon and the
learning records (and imported schemes, the skins and model plugins you installed, the Profile statistics and the record of AI changes), so it holds words you typed; it is written only to the folder you choose and is
never uploaded. The two privacy choices are not in it: importing a backup from another computer does not change this
computer's choices. The diagnostic log switch and the settings of the Playground page (the main switch of "Let AI change
settings" too) are in it: after an import they are as on the computer the backup came from; turn off what you do not want.

## Problem log (not part of this program)

A failure such as settings that could not be saved adds one line to `problems.log` in the `logs`
folder: the time, which program, the step that failed and Windows' description of the error (for
example the path of a settings file that could not be written). No typed text is recorded. It stays
on this computer; past 256 KB the older lines move to `problems.log.1`, and a file not written for
7 days is removed. The diagnostics package from "Collect Diagnostics" in the Start menu includes it
for problem reports; the package is never uploaded by itself.

## Diagnostic log (off by default; not part of this program)

"Diagnostic log" in Settings > Privacy (setting `diagnostics.trace_mode`: on = `normal`, off = `off`) helps to track
down problems such as slow typing or a misplaced candidate window. The user experience improvement program never turns
it on; an AI can, when "Change privacy and logs" is on in the Playground. While it is on, it writes to the same `logs`
folder:

| File | Contents |
|---|---|
| `server-trace.jsonl` | slow and failed lookups and a few samples: **the typed code** (for example the pinyin `nihao`), the time of each step, the number of candidates; when and where the candidate window shows |
| `tsf-<process id>-trace.jsonl` | **keys** that were slow or failed, with their times; the program's file name, the window class, the positions of the caret and the candidate window, the connection to the background service |

- Committed text, candidates, the text before the caret and window titles are not recorded.
- Programs from the Microsoft Store cannot write to this folder; their `tsf-…` files are in
  `%LOCALAPPDATA%\Packages\<program>\LocalState\zhiyi\logs\`.
- The files stay on this computer. Each holds about 8 MB at most and is then renamed to `.1` to `.4`; one not written
  for 7 days is removed.
- "Delete all records" deletes these files too, also those of Store programs. While the log is on, a file being
  written cannot be deleted; it is emptied, and what follows is recorded in it. To stop recording, turn the switch off
  first.
- The configuration file also takes `error` (failures only) and `verbose` (every key and code); the switch then shows
  on.
