# Privacy

[中文](privacy.md)

Zhiyi runs on your computer and needs no account. This page lists what it reads, what it records and when it uses the network.

- **Zhiyi does not upload what you type, your lexicon, recordings or any records.** It goes online only to check for updates and
  to download files; see [Update check](#update-check-not-part-of-this-program).
- **The exceptions are the ones you turn on**: a model plugin you choose, and an AI app you connect, receive some of this and may
  go online. See their sections below.
- **Password fields**: Windows turns the input method off there, so Zhiyi gets no keys, and it does not read their text.

| What | Default | Where it is kept |
|---|---|---|
| Settings, lexicon, words you picked (self-learning) | on | user data folder |
| Profile statistics (numbers only) | on | user data folder |
| The text before the caret, for models on this computer | on | in memory only |
| Problem log (failures such as settings not saved) | on | `logs` folder |
| User experience improvement program, tiers 1 and 2 | **off** | `logs` folder |
| Diagnostic log | **off** | `logs` folder |
| Voice recordings | **off** | in memory only |
| Voice sample ("Only my own voice") | only once you record one | local data folder |
| Memory, automatic notes | **off** | user data folder |
| Model plugins, Let AI change settings | **off** | handed to other programs |

The user data folder is `%USERPROFILE%\zhiyi\` and the local data folder is `%LOCALAPPDATA%\zhiyi\`. With another data location
chosen in Settings > Dictionary, they are `<data location>\zhiyi\` and `<data location>\zhiyi\local\`. `logs` is in the user data
folder.

Uninstalling with "Delete my settings and dictionary data" ticked deletes all of Zhiyi's data in both folders, including the records above, your voice
sample, the voice models and what plugins saved, and the diagnostic logs of Store programs. It tells you where something could not be deleted.
Without it, only the word-choice model's cache, the translation model and the advanced model are deleted; your notes stay.

## User experience improvement program

It has two tiers. **Both are off by default**; nothing is recorded unless you check them in the installer or in Settings > Privacy.

| Tier | Option | Setting |
|---|---|---|
| 1 | Join the user experience improvement program | `privacy.experience_program` |
| 2 | Allow collecting your input | `privacy.collect_input` |

- Tier 2 needs tier 1: checking tier 2 asks for confirmation and checks tier 1 too; unchecking tier 1 unchecks tier 2.
- **Everything stays on your computer and is never uploaded.** Others see it only if you send the files yourself, for example a
  diagnostics package with logs sent to the developers.
- Unchecking stops recording at once and keeps the existing records. "Delete all records" in Settings > Privacy deletes the records
  of both tiers and the [diagnostic log](#diagnostic-log-off-by-default-not-part-of-this-program).

## Tier 1: basic information

The file is `logs\experience.jsonl`, one JSON record per line. Past 1 MB it is renamed to `experience.1.jsonl`; only that one old
file is kept. Every record has `t` (UTC time) and `event` (the record type).

| Record | Written | Contents |
|---|---|---|
| `start` | when the background service starts | Zhiyi's version, the Windows version number, logical CPUs, memory size |
| `config` | when first enabled and when settings change | `settings`: Chinese input method, pinyin scheme, shuangpin scheme, fuzzy pinyin and its pairs, self-learning, candidates per page, font size, theme, interface language, picking words by context, composing long input by context, next words, English spelling correction, English word mode, renderer, horizontal or vertical layout, whether input collection is allowed, the update reminder switch, the 4 switch keys and the tap Shift / Ctrl setting |
| `health` | checked every 30 minutes of use, written only after errors or when the recommendation model's state changes | `errors`: how often a key could not be answered; `laya`: the recommendation model's state (off / ready / failed) |

Tier 1 does **not** include anything you type, any keys, the programs you use, or usage counts.

## Tier 2: input

The files are `logs\input-YYYYMMDD.jsonl`, one per UTC day. Only the last 7 days are kept, 10 MB in all at most: past that, files
of earlier days are deleted first, and if that is not enough, the rest of the day is not recorded.

### `input`: one record per input

From the first key Zhiyi handles for an input (the first pinyin letter, say) to its commit or cancel:

| Field | Contents |
|---|---|
| `t` | time written (UTC) |
| `app` | file name of the program typed into, e.g. `WINWORD.EXE` |
| `window_title` | title of its foreground window (often the document or page title) |
| `mode` | input mode: pinyin / wubi / mixed / english / symbol |
| `keys` | the keys Zhiyi handled in this input, e.g. `["n", "i", "SPACE"]` (including backspace, arrows, paging and digit picks) |
| `code` | the typed code, e.g. the pinyin `nihao` |
| `candidates` | the page of candidates shown before the commit, and which one was recommended |
| `picked` | the position picked (from 0; -1 when not picked from the candidates) |
| `committed` | the committed text (empty when cancelled) |
| `laya_context` | the context the built-in recommendation model read to order the candidates shown last: the text before the caret, followed by the words already picked in this input. When the model read none, the end of the text before the caret. Up to 128 Chinese / 192 English characters, and never more than the "Context" of the Word choice row. It is read from the input box, so it may contain text not typed with Zhiyi, such as pasted text; where the program does not allow reading it, the text committed with Zhiyi before |
| `plugin_ranked` | only present when a model plugin ranked that page |
| `duration_ms` | how long the input took, in milliseconds |

### `stats`: usage statistics every 30 minutes

Written only when keys were pressed or candidates picked in that time.

| Field | Contents |
|---|---|
| `minutes`, `keys` | period length, keys Zhiyi handled |
| `latency_ms_buckets`, `max_latency_ms` | distribution of key handling times (counts under 5, 10, 20, 50, 100, 200 ms and 200 ms or more) and the longest |
| `picks_by_position` | picks of candidates 1 to 10 |
| `picks_with_recommendation`, `recommendation_picked` | picks while a recommendation was shown; of those, picks of the recommendation |
| `laya_calls`, `laya_reordered`, `laya_last_ms` | the recommendation model's calls, reorderings and latest time |
| `plugin_picks_with_recommendation`, `plugin_recommendation_picked` | pages a plugin ranked, counted apart; present only when not 0 |

### Never recorded, even in tier 2

- **Keys Zhiyi does not handle**: letters typed straight into the program in English mode, shortcuts (such as Ctrl+C), and other
  keys pressed outside an input. If such text is before the caret, it appears in `laya_context` as context.
- **Inputs that showed a custom phrase**: when a custom phrase or the built-in date or time was among the candidates, the whole
  input is left out.
- **Password and private input boxes**; see the next section.
- Identity information such as user name, computer name, IP address or hardware serial numbers, and full file paths.

## Password and private input boxes (not part of this program)

Windows turns the input method off in password fields: keys typed there never reach Zhiyi, and Zhiyi does not read their text.

Some programs let the input method be used in such a box. When the program marks the box as password or private:

- the text before the caret is not read, the input is not written to the improvement program's records or counted, and picked words
  and English words are not learned;
- by default nothing is sent to plugins, and a voice plugin gets no recording;
- next words come from the built-in model only, from the word just committed, and are not kept; with a next-words plugin chosen
  there are none.

With "Use plugins in password boxes and incognito windows too" on (Settings > General, off by default), the plugins you chose work in such boxes too. They
get the letters you type there, the candidates, the word just committed, the line of mixed typing and your recordings; **a plugin that
uses an online service sends them there**. A plugin for mixed typing also gets your own words and your notes. The text already around the caret is still not
read or sent, and neither are program names and window titles. The rest stays as above: nothing typed there, or written there by a
plugin, is learned, counted or recorded. Correction and automatic notes still do not work there. The switch is for this computer only: backups
do not carry it. An AI you have given "Change models and plugins" can change it too; see
[Let AI change settings](#let-ai-change-settings-off-by-default-not-part-of-this-program).

While the [diagnostic log](#diagnostic-log-off-by-default-not-part-of-this-program) is on, it records only times, whether windows
show, and the results of self-learning and the advanced model (reason codes only) in such a box, not the codes or keys.

When the program does not mark the box, Zhiyi cannot know that it is private. Programs opened before Zhiyi was updated **recognize
password fields only once reopened**.

## Profile statistics (on by default; not part of this program)

The numbers on Settings > Profile are added up per **local date** in `profile_stats.json` in the user data folder. They **stay on this
computer and are never uploaded**. A backup you export has them. Uninstalling with "Delete my
settings and dictionary data" deletes them.

The switch and the "Clear statistics" button are in Settings > Privacy (`profile.enabled`); the installer's user experience
improvement program page has the same box, checked by default. Turned off, nothing more is counted, and the numbers stay until you
clear them. Only the last 400 days (`profile.keep_days`) are kept.

One entry per day, numbers only:

| Field | Meaning |
|---|---|
| `typing.<language>.<method>.han` | Chinese characters committed |
| `typing.<language>.<method>.latin` | English words committed (a run of Latin letters is one word) |
| `typing.<language>.<method>.commits` | commits (only those with Chinese characters or English words) |
| `models.<provider>.word` / `sentence`: `use`, `top`, `helped` | word choice, sentences: picks on a page with this model's recommendation (✦), picks of the ✦ one, and picks of a ✦ one that the model moved to first place |
| `models.<provider>.next`: `shown`, `taken`, `first` | next-word pages shown, next words picked, picks of the first one |
| `models.<provider>.translate.use` | committed translations made by this translation model |
| `models.<provider>.voice`: `use`, `han` | voice commits and their Chinese characters |
| `models.<provider>.<scene>.lat`, `timeout` | how long the model's calls took, as counts per time range (`profile.latency_bounds_ms`); plugin calls that timed out |

Also kept: `first_day` (the first day counted), `names` (plugin ids with the plugin name last seen), `latency_bounds_ms` (the time
ranges) and the file format's version. Languages are `hans` / `hant` / `en`. Methods are `full`, `shuangpin`, `zhuyin`, `jyutping`,
`wubi`, `table:<id>`, `mixed` (mixed typing), `english`, `voice`, `next` (next words) and `translate` (committed translations).
Providers are `builtin:<model name>` or `plugin:<plugin id>`.

**Never recorded**: what you type, the words picked, the candidates; the program typed in; the time of day (only the date);
anything in password and private input boxes; the text of custom phrases and the built-in date and time. Punctuation, symbols,
emoji, digits and spaces are not counted.

Known limits: letters typed in English mode go to the program without Zhiyi and are not counted; the few old programs that drop a
commit are counted all the same; when another plugin takes over a plugin id, their numbers add up.

## Text read by "Correct text" (not part of this program)

"Correct text" (Playground > Advanced model, off by default) reads only when you press its shortcut, once: the selected text, or
without a selection the sentence before the caret, and by default the 128 characters before that text and the 64 after it. The advanced model running on
your computer gets them; they are only used in memory, **not sent over the network and not written to a file**. Boxes marked as
password or private are not read. If you chose a plugin for it, the plugin gets the text; see "Model plugins" below.

## Text read by advanced word choice and next words (off by default; not part of this program)

With "Advanced word choice" or "Advanced next words" on (Playground > Advanced model), the letters you type, the candidates (for
word choice also which of them are your own words, 5 at most) and the text before the caret (256 characters by default for word choice, 512
for next words) and after it (16 characters by default) are given to the advanced model running on your computer. They are only
used in memory, **not sent over the network and not written to a file**. Neither works in boxes marked as password or private.
If you chose a plugin for them, the plugin gets all this; see "Model plugins" below.

## Context read by the recommendation model (not part of this program)

To recommend by context, Zhiyi reads the text before the caret when you start typing and gives it to the recommendation model
running on your computer.

- At most 256 characters are read. For a row with a plugin, the number picked under "Context" counts; the largest one is read, 1024 at most.
- The text is only used in memory: it is **not sent over the network and not written to a file**. Only tier 2 writes it to
  `laya_context`, as listed above.
- The recommendation model runs on the CPU only.
- With "Pick words by context", "Compose long input by context" and "Show next words after a word" all off on the General page,
  nothing is read for recommendations. It is still read when a translation or voice plugin is chosen, or learning mode uses the
  built-in translation model.

Zhiyi turns off ONNX Runtime's own usage events. Speech recognition on a graphics card uses Microsoft's DirectML; under its license
terms it may collect usage information through Windows diagnostic data. The Windows "Diagnostics & feedback" settings control that;
it does not go through Zhiyi and does not contain what you type.

## Model plugins (off by default; not part of this program)

A plugin is a program you install yourself. It can do word choice, sentences, next words, translation, speech recognition or the functions of the advanced model; see
[Model plugins](model-plugins.en.md).

**A plugin runs with your account's rights**: it may use the network, read and write your files and keep what it receives. Zhiyi does
not review third-party plugins and cannot promise anything for them. Only run plugins you trust.

A plugin runs only after you choose it for something in Settings > Models or Settings > Playground > Advanced model and confirm it; a voice plugin needs a second
confirmation. While translation or voice input is switched off, its plugin does not run and receives nothing; Zhiyi only remembers
its name.

| Used for | The plugin receives |
|---|---|
| Word choice | the code, pinyin and candidate words of every input, including words you added and words of imported word lists; when you type English words, the letters and the words listed for them. Also the text before the caret |
| Sentences | every run of pinyin and the sentences the default composer built for it (up to 16), and the text before the caret |
| Next words | after each commit, the text before the caret, and whether it is Chinese or English |
| Translation | the candidates in learning mode that the language pack has no translation for, or all of them with "Translate everything with the model" on (one page at a time at most, words you added included), their language and the target language, and the text before the caret |
| Voice | the microphone recording: the whole of it when you finish, or while you speak, depending on the plugin. With "Type only what I say" on, once the speaker model is downloaded and a voice sample recorded: only at the end, with other voices removed; if removing them fails, the whole recording. **Not** the text before the caret, nor your voice sample |
| Mixed typing | the line you type in it, the text before the caret and at most 128 characters after it, and those of your own words that match its readings (10 at most). With "Memory" on, also your notes (10 at most) |
| Correct text | the text to correct, at most 128 characters before it and 64 after it, and your own words that sound the same (5 at most). With "Memory" on, also your notes (10 at most) |
| Automatic notes | at most 512 characters you typed lately with Mixed typing, and at most 8 of the notes there are |
| Advanced word choice | the same as word choice, **and the text after the caret** (16 characters by default, up to 128 in the configuration) |
| Advanced next words | the same as next words, for Chinese only, **and the text after the caret** (16 characters by default, up to 128 in the configuration) |

If the dialog in which you confirmed a plugin did not mention the text after the caret (an earlier version), advanced word choice and advanced
next words do not send it until you confirm the plugin again.

The text before the caret is at most as long as the "Context" picked for that row, which can also be to send none. The defaults are 128 for
word choice, 128 for sentences, 256 for next words and 32 for translation. Those of the advanced model are picked on its own page: 256 for
advanced word choice, 512 for advanced next words and 512 for mixed typing by default. For correction the number is fixed. The text is read from the input box, so it may contain text not
typed with Zhiyi, and it **includes what you have just committed** (picked candidates, the text of custom phrases).

A plugin does **not** receive program names, window titles, your settings, lexicon files or records, and it is not told which
candidate you picked. By default nothing is sent from a box the program marks as password or private; see
[Password and private input boxes](#password-and-private-input-boxes-not-part-of-this-program).

With a plugin for automatic notes, know this too:

- About 30 seconds after you stop typing, Zhiyi gives the text to the plugin in the background, and starts the plugin if it is not running. The text
  may come from several programs, and the notes given with it may have nothing to do with it.
- **Not noted does not mean not sent.** What looks like a password, an ID number or a health condition is not noted, but that is checked after the
  plugin has answered: it has received the text by then.

The files Zhiyi writes for plugins stay in the local data folder and hold nothing you typed:

- `plugin_consent.json`: the plugins, commands and times you confirmed. Its hash includes a digest of the whole plugin folder and
  Windows' machine identifier, so a confirmation holds on this computer only.
- `plugin_status.json`: state, request counts and timings, error codes, and why an answer was not used.

`plugin-data\<id>\` is the plugin's own data folder. The `plugin.log` in it (about 1 MB at most) is written by the plugin; what is in
it is up to the plugin.

## Let AI change settings (off by default; not part of this program)

With "Let AI change settings (MCP)" on in Settings > Advanced and an AI app connected to `zhiyi-mcp.exe` (see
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
  logs, recordings, the voice sample, file paths and user names. Imported tables, shuangpin schemes and aux-code schemes go by a code
  instead of their name.
- The AI app starts `zhiyi-mcp.exe`, which talks only to Zhiyi's background service on this computer. It uses no
  network and writes no file.
- The AI can turn self-learning on or off; while it is on, words you pick are kept on this computer.
- The AI cannot change anything on the Privacy and Playground pages, nor the switches of "Let AI change settings" itself.
- Six of the twelve methods are off by default. Think before you turn on "Change models and plugins":
  - The AI can hand word choice, sentences, next words, translation or voice to a plugin
    you have confirmed. The plugin receives what the section above lists and may go online. While this method is off, the AI
    cannot switch on something a plugin does; when it is already on, another input method can still let the plugin receive more.
  - The AI can turn on "Use plugins in password boxes and incognito windows too". Zhiyi tells it to do so only when you ask for
    exactly this, and to say first what it means, but cannot make sure that it does.
- The changes are recorded in `ai_changes.json` in the user data folder: time, the name the AI app gives itself, the
  method, what was changed, old and new values. The last 200 are kept; a backup you export has them.
- The switches only cover an AI that uses MCP. One that can read files or run commands on this computer can read
  Zhiyi's files without it.

## Offline translation (not part of this program)

With "Translation" on in learning mode and Zhiyi's built-in translation model in use, candidates the language pack lacks (all candidates
with "Translate everything with the model" on, except in private input boxes) and the text before the caret (32 characters at most) are
given to the translation model running on this computer. It is
llama.cpp's `llama-server.exe`, listening on 127.0.0.1 only, with a random key. The text is only processed in this computer's memory
and video memory, **never sent over the network**; translations are kept in memory only, not in a file.

Language packs are looked up on this computer too. With a translation plugin instead, see "Model plugins" above.

## Mixed typing (off by default; not part of this program)

With "Mixed typing" on in Settings > Playground > Advanced model, the line you type in it, the text around the caret (512 characters
before and 128 after by default) and those of your own words that match its readings (10 at most) are given to the advanced
model running on this computer. It is llama.cpp's `llama-server.exe` too, listening on 127.0.0.1 only, with a random key.

- The text is only processed in this computer's memory and video memory, **never sent over the network**, and written to no file or log. If you
  chose a plugin for mixed typing, the plugin gets it; see "Model plugins" above.
- What you commit with it counts in the profile statistics and is learned as in Chinese input, also when you picked no word yourself.
- In boxes marked as password or private, the built-in advanced model is not used and the text around the caret is not read.

## Memory (off by default; not part of this program)

What you write in Settings > Playground > Advanced model > Memory is kept in `notes.json` in the user data folder, not encrypted. With
"Memory" on, the global notes and the notes whose reading matches what you type (10 at most in all) are given, together with what you
type, the text to correct or the text before the caret, to the advanced model running on this computer, and **never sent over the network**.
**With a plugin chosen for mixed typing, correction or automatic notes, the plugin receives the notes that matter while "Memory" is on**; see "Model
plugins" above. Plugins for advanced word choice and next words do not get notes.

- "Automatic notes" is a choice of its own, "Read only" by default: the model uses the notes and changes none. With "Add" it can only
  add new ones; with "Add, change, delete" it can also change and delete the other notes, never the global ones;
  saying that something is no longer so ("I quit coffee") can delete its note without the word "forget". With either of
  these, Zhiyi keeps the last 512 characters you typed with Mixed typing in memory; after a pause of 30 seconds, if the advanced model is
  running, it turns them into notes on this computer; with a plugin chosen, the plugin gets them. They are then dropped and written to no file or log. It does not look at ordinary
  typing, voice input, the text around the caret, quick phrases or translations. Going back to "Read only" drops them at once.
- What it changes takes effect directly. The page lists the last 50 changes, with the text before and after.
- In boxes marked as password or private, nothing is collected and no notes are used (unless mixed typing uses a plugin and
  "Use plugins in password boxes and incognito windows too" is on). Password boxes without the mark cannot be
  recognized. What looks like a password, an ID number or a health condition is not noted automatically, but not every case can be
  recognized.
- AI apps cannot read the notes or change these two settings. A backup you export has the notes. Neither removing the advanced model nor
  "Delete all records" deletes them: delete them on the Memory page.

## Voice input (not part of this program)

Voice input is off by default. Once it is on, the microphone is opened only when you press the voice shortcut. It is closed as soon as
you press it again, click stop, pause long enough, press Esc or leave the input box; the microphone icon on the Windows taskbar shows
exactly this time.

With a built-in model, the recording is turned into text in memory, **never saved and never sent anywhere**, and the text is not
written to any log. With a voice plugin chosen, the recording goes to that plugin; see "Model plugins" above. A plugin whose manifest
declares `cloud` sends it over the network, and the confirmation dialog says so.

**The voice sample**: "Only my own voice" needs a sample of about 10 seconds. It is recorded only when you click "Record" in Settings >
Voice input; the microphone is closed when you click "Done" or "Cancel", after 15 seconds, or when you leave the page.

- The sample is a sound file, `own-voice-sample.wav`, in the local data folder, not encrypted. Zhiyi uses it only to find
  your voice, on this computer. It is never uploaded or written to a log, and nothing derived from it is saved.
- Once recorded, **the recording is in every backup you export, not encrypted**; see [Backups](#backups-not-part-of-this-program).
- Zhiyi does not hand it to plugins or AI apps. But plugins and other programs run under your account and can read your files themselves, this one included.
- If you keep Zhiyi's data in a folder that is synchronized, such as a cloud drive, the sample is synchronized with it.
- "Delete" in the same place deletes the file at once; the copy in a backup you exported stays there. Removing the speaker model does not delete it; uninstalling Zhiyi with "Delete
  my settings and dictionary data" ticked does.
- It also works in private input boxes, and saves nothing more because of it.

## Update check (not part of this program)

Zhiyi goes online only at these times. The Settings program downloads plain files; **no IME data or records are sent**:

- when Settings opens, to look for new versions of Zhiyi and of installed components such as language packs. Turn off "Tell me when a new version is
  available" in Settings > Updates (on by default, `update.notify`) and it no longer does;
- when you click "Check now", "Check", "Check for updates" or "Update now";
- when you click "Download" or "Update" for a language pack, the translation model, a voice model, the speaker model or the advanced model;
- when you turn on a function in Settings > Playground > Advanced model that uses the built-in model, and the model is not downloaded yet. The main
  switch "Advanced model" downloads nothing.

The shape-code data for aux codes comes with the installer and is not downloaded; picking by aux code happens on this computer only.

The version information, the installer, the models and the language packs are on GitHub Releases and on a
[mirror](https://www.modelscope.cn/models/dd1000001000/zhiyi_packages/files) at ModelScope (Alibaba Cloud). Wherever you are, every
check asks **both at once** and uses the first valid answer; a download moves to the other host when the connection fails, a file is
missing or it is too slow. There is no setting for this, and your location is not guessed from your IP address or region.

So on every check, GitHub and ModelScope both see your IP address, the program version (User-Agent) and the paths asked for. The paths
tell which components are installed, such as the translation model, the advanced model or a voice model. No cookies and nothing else are sent.

Files from either host are used only after their signature and SHA-256 are verified; the mirror cannot change the content.

## Backups (not part of this program)

A backup made with "Export…" in Settings > Dictionary holds the settings, the lexicon and the learning records, **so it holds words you
typed**; also imported schemes, the skins you installed, the Profile statistics, the record of AI changes, your
notes and, if you recorded a voice sample, **that recording of your voice**. The file is not encrypted: keep it safe. It is written only to the folder you choose and is never uploaded.
Model plugins and the data they saved are not in it, because they may hold keys: import and confirm them again on a new computer.

The four switches of the Privacy page (the two of the improvement program, the typing statistics and the diagnostic log) are not in it:
an import does not change this computer's choices, not with a backup of an older version either. A new computer has the defaults: the
typing statistics on, the other three off. The settings of the Playground page and the switches of "Let AI change
settings" are in it, with the choice for "Automatic notes": after an import they are as on the computer the backup came from. Turn off what you do
not want. While the advanced model is not downloaded on this computer, the functions that use it do nothing; once it is, they work as set.

A voice sample this computer already has is not replaced by an import.

## Problem log (not part of this program)

A failure such as settings that could not be saved adds one line to `logs\problems.log`: the time, which program, the step that failed
and Windows' description of the error, for example the path of a settings file that could not be written. No typed text is recorded.
The file stays on this computer; past 256 KB the older lines move to `problems.log.1`, and a file not written for 7 days is removed.

The diagnostics package from "Collect Diagnostics" in the Start menu includes it, for problem reports. The package is never uploaded by
itself.

## Diagnostic log (off by default; not part of this program)

"Diagnostic log" in Settings > Privacy (`diagnostics.trace_mode`: on = `normal`, off = `off`) helps to track down problems such as slow
typing or a misplaced candidate window. The user experience improvement program never turns it on, and an AI cannot
switch it through MCP. While it is on, it writes to the `logs` folder:

| File | Contents |
|---|---|
| `server-trace.jsonl` | slow and failed lookups and a few samples: **the typed code** (for example the pinyin `nihao`), the time of each step, the number of candidates; when and where the candidate window shows; why an answer of the advanced model was not used (the reason and the time only) |
| `tsf-<process id>-trace.jsonl` | **keys** that were slow or failed, with their times; the program's file name, the window class, the positions of the caret and the candidate window, the connection to the background service |

- Committed text, candidates, the text before the caret and window titles are not recorded.
- In a box marked password or private it does not record codes, keys, Caps Lock, text lengths or the number of candidates, nor the
  positions of the caret and the candidate window, which move with the typing; only times, whether a key failed and whether windows
  show. A box that cannot be asked whether it is private is treated as private.
  When you click into such a box within the same web page, this starts with the first key.
- Programs from the Microsoft Store cannot write to this folder; their `tsf-…` files are in
  `%LOCALAPPDATA%\Packages\<program>\LocalState\zhiyi\logs\`.
- The files stay on this computer. Each holds about 8 MB at most and is then renamed to `.1` to `.4`; one not written
  for 7 days is removed.
- "Delete all records" deletes these files too, also those of Store programs. While the log is on, a file being
  written cannot be deleted; it is emptied, and what follows is recorded in it. To stop recording, turn the switch off
  first.
- The configuration file also takes `error` (failures only) and `verbose` (every key and code); the switch then shows
  on.
