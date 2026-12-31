# Let AI change settings (MCP)

**English** | [中文](settings-mcp.md)

Once an AI app is connected to Zhiyi, the AI can see and change Zhiyi's settings for you: "make the text larger and the list
horizontal", "I mix up n and l", "switch to Xiaohe shuangpin", "make right Alt the voice key". The app has to accept
[MCP](https://modelcontextprotocol.io/) servers.

This is off by default and opens no network port.

## Turn it on and connect

1. In Settings > Advanced, turn on "Let AI change settings (MCP)" and click "Apply".
2. In the AI app, add an MCP server of type stdio. Its command is the full path of `zhiyi-mcp.exe`, without
   arguments; "Copy command" on the card copies it. With the default folder it is
   `C:\Program Files\ZhiyiIME\zhiyi-mcp.exe`. The path stays the same when Zhiyi is updated.

On a command line, put the path in quotes, because it has a space in it:

```
"C:\Program Files\ZhiyiIME\zhiyi-mcp.exe"
```

In a JSON configuration, write every backslash twice. "Copy JSON" on the card copies such a block with the path on
your computer:

```json
{
  "mcpServers": {
    "zhiyi": {
      "type": "stdio",
      "command": "C:\\Program Files\\ZhiyiIME\\zhiyi-mcp.exe",
      "args": []
    }
  }
}
```

If the file already has `mcpServers`, add only the `"zhiyi": {…}` entry to it.

## Methods

Each method has a switch on the card; the AI neither sees nor can use one that is off. With the main switch on, the first
six are on by default; turn on the other six yourself when you want them.

| Method | Name on the page | Default | What it covers |
|---|---|---|---|
| `list_settings` | See settings | on | the settings, what they mean, their possible and current values, and whether they can be changed now |
| `list_skins` | See skins | on | the installed skins and the one in use |
| `list_changes` | See its changes | on | what the AI changed and what it was before |
| `change_appearance` | Change the look | on | font size, layout, pinyin in candidates, the expanded list (↓), candidates per page, showing the language at the caret after a switch; theme and language of the Settings window |
| `use_skin` | Switch skins | on | only to an installed skin, also separately for light and dark mode; it cannot import or delete any |
| `change_typing` | Change typing options | on | the input method in use, the options of each input method, emoji, symbols, built-in phrases, U/V modes, and the switches for word choice, sentences, next words and self-learning |
| `change_keys` | Change keys | off | the keys that switch language, input method, punctuation and width, the page keys, the keys for the 2nd and 3rd candidate, what Shift and Caps Lock do |
| `change_languages` | Change languages and input methods | off | the languages in rotation and their order, the input methods of each language, Traditional character forms |
| `change_voice` | Change voice input | off | on or off, the voice key and how it is pressed, showing the text in the input box while you speak, the language spoken, number formatting, the device |
| `change_translation` | Change learning translations | off | on or off, the target language, the model instead of the language packs, typing translations with number keys, the device |
| `change_models` | Change models and plugins | off | the built-in model or a plugin for word choice, sentences, next words, translation and voice, how much text before the caret they get, and whether plugins work in password boxes and incognito windows |
| `change_system` | Change startup and updates | off | starting with Windows, telling about new versions |

Think before you turn on "Change models and plugins":

- A plugin receives what you type, the text before the caret or your recordings, and may go online. While
  this method is off, the AI cannot use another method to switch on something a plugin does: if you chose a next-words
  plugin but keep next words off, the AI cannot turn next words on.
- When the function is already on, whether
  the plugin gets what you type also depends on the input method, which the AI can change: for example, a word-choice
  plugin gets nothing in Jyutping, but does in full pinyin.
- The AI cannot choose the plugins of the advanced model. If you
  chose one for advanced word choice or next words, turning on word choice or next words counts as switching on something a
  plugin does, too.
- The AI can turn on "Use plugins in password boxes and incognito windows too". What you type and say there then goes to the
  plugin, and a plugin that uses an online service sends it out.

Zhiyi tells the AI to choose a plugin, give it more of the text before the caret or turn on this switch only when you ask for
it, and to say first what the plugin receives. It is also told to turn on self-learning only when you ask. Zhiyi cannot make
an AI follow this; if you are not sure, leave "Change models and plugins" off.

## How changes take effect

- A change takes effect at once, without asking you. Of several changes in one call, either all are made or none.
- "Recent changes" on the card shows what was changed, with the old and new values, for the last 200 changes. There is no undo:
  change it back yourself, or let the AI do it from the record.
- A switch you turn off counts as soon as you click "Apply".
- If you click "Apply" in Settings at the very moment an AI's change is being saved, the settings you apply may replace
  that change, although "Recent changes" lists it.

Some things the AI cannot do; you do them in Settings:

- turn on methods for it, or change anything on the Playground page. When a setting
  belongs to a method that is off, the AI tells you which one to turn on. It cannot give the shortcut of "Correct text" to
  another function either, even while "Correct text" is off;
- change anything on the Privacy page: typing statistics, the improvement program, collecting input and the diagnostic log. It
  can see whether they are on;
- confirm a plugin, the first time or after its files changed;
- download, delete, import, export. While Traditional Chinese is not installed, the AI cannot add it to the languages you switch between:
  install it on the Languages & input page first; the AI app does not have to reconnect after that;
- see or change your notes;
- choose a graphics card that has not been tried for translation or voice. The AI can choose a card that worked in Settings, or one
  that was in use when the AI changed it, but not after a later try in Settings failed;
- replace Traditional quote and bracket keys you changed yourself (Settings shows "Custom punctuation"), because the record
  could not bring them back;
- bring back some old values: the built-in model used before a plugin is not downloaded, a plugin has to be confirmed again, a
  graphics card is gone, or a key now belongs to another setting.

## What the AI sees

The settings the AI looks at and the names of skins, plugins and graphics cards are sent to its provider. It also sees
the current values of settings whose method is off; it only cannot change them. Through MCP, Zhiyi never gives it
what you type, your lexicon, phrases, learning records, statistics, notes or logs; see
[Privacy](privacy.en.md#let-ai-change-settings-off-by-default-not-part-of-this-program).

The switches are for an AI that uses MCP. They are not a security boundary: an AI that can run commands or edit files
on your computer can change Zhiyi's configuration file directly.

## When it does not work

| What you see | What to do |
|---|---|
| The AI says there is no such method, or asks you to turn one on | Check the main switch and the method's switch in Settings > Advanced. After turning one on, some apps have to reconnect the server |
| The AI says Zhiyi is not running | Switch to Zhiyi and try again; `zhiyi-mcp.exe` does not start Zhiyi |
| It still says so right after an update | Restart the computer |
| The app cannot connect | Check the path: the quotes, or the doubled backslashes in JSON |

The card also shows when an app last connected.

## Protocol

For developers:

- MCP 2025-06-18 and 2025-11-25; asked for another version, it answers 2025-11-25. It handles `initialize`, `ping`, `tools/list` and
  `tools/call`, and sends `notifications/tools/list_changed` when the list has changed.
- One JSON message per line, at most 1 MB; one `tools/call` at most 64 KB. It ends when standard input is closed.
- A result is one text item with JSON; an error has `isError: true` and the text `{"code": …, "message": …}`.
- By default one call changes at most 20 settings, and all apps together make at most 120 calls a minute, 60 of them changes. These
  limits are in `playground.mcp` in the configuration file.
- The program only passes messages on. `zhiyi-server.exe` checks, changes and records (`server/src/mcp_service.cc`), over the control
  pipe (`ipc/include/cxxime/mcp_control.h`). The source is in `tools/zhiyi_mcp/`.
