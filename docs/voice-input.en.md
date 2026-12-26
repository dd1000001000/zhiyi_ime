# Voice input

[中文](voice-input.md)

Press a shortcut and speak; what you said is put into the input box as text. With the built-in models everything runs on this
computer, and recordings are never kept or sent. With a voice plugin chosen, the recording leaves Zhiyi and goes to the plugin,
which may send it over the network; see the [privacy notice](privacy.en.md).

## Setting it up

All of this is in Settings > Voice input.

1. Download a model under "Built-in voice models". A download does not choose the model and does not turn voice input on.

   | Model | Download | What it is like |
   |---|---|---|
   | SenseVoice-Small (recommended, the default) | about 240 MB | Fast; the text comes when you stop |
   | Qwen3-ASR-0.6B | about 680 MB | More accurate; shows the text while you speak; runs on the CPU only, the text usually comes 0.5 to 1 s after you stop; the longer the recording the longer the wait, 10 to 20 s for 2 minutes |

   With both downloaded, switch with "Use this", or in the Voice row of the Models page.
2. Turn on "Turn on voice input".
3. Set a shortcut (there is none by default): Shift, Ctrl or Alt alone, a Ctrl / Alt combination, Shift+Space or F1–F11. It cannot
   repeat a switch key of the Keys page. The arrow on the right of the key box picks a one-sided key such as right Ctrl.

Without a connection, use an [offline package](offline-packages.md) (in Chinese).

## Speaking

The shortcut works in one of two ways, chosen to its right:

- **Press twice** (default): press once to start, press again or click the stop button on the voice bar to finish. A pause of 2 s
  after you spoke also finishes; before you start speaking it waits at least 5 s.
- **Hold**: speak while holding the key and release it to finish. Held for less than 0.4 s it counts as a mistake and nothing is
  typed. If you press another key while holding Ctrl (Ctrl+C, say), the recording is dropped and the combination works as usual.

While recording, the voice bar is shown at the bottom of the screen: a microphone on the left, a waveform that moves while someone
speaks, and a stop button on the right. A recording is at most 2 minutes long; the bar
counts the last 10 seconds.

From the start until the text appears, keys do not reach the input box (except system keys such as Alt+Tab and the Windows key).
Esc, or switching to another window or input box, drops the recording.

## The recognized text

When a pause finished the recording, the text is committed directly. When you finished it yourself, the text is first put in
underlined:

- **Backspace** or **Esc** deletes all of it;
- **Enter** keeps it, without a new line and without sending a message;
- **any other key**, or a click elsewhere, keeps it, and the key works as usual.

Older programs such as Sublime Text lose underlined text when you switch windows, so there the text is committed directly.

## Show the text in the input box while you speak

A switch in Settings > Voice input, off by default. With Qwen3-ASR, or a plugin that gives text while you speak, that text is normally
shown on the voice bar. With the switch on it is shown underlined at the caret instead and changes as you speak. When you stop, the
final text takes its place, and is kept or deleted as described above. Esc, or anything else that drops the recording, removes it.

With SenseVoice the text comes when you stop, so the switch does nothing. In these cases the text while speaking stays on the voice
bar, and only the final text goes into the input box:

- text was selected when the first words came (it is replaced only at the end). WeChat, Sublime Text and some others do not tell an
  input method whether text is selected; there the first words replace it;
- password and private input boxes;
- programs that do not accept text shown this way;
- the program ended the underlined text itself, or the caret was moved, while you were speaking. When you switch chats in WeChat
  while speaking, WeChat keeps the text shown so far in the input box; delete it yourself.

Programs that were open before Zhiyi was updated have to be restarted first.

## Recognition

- **Recognition language**: Automatic, Mandarin, English or Cantonese. Chinese mixed with English works; SenseVoice does not support
  Chinese dialects other than Mandarin and Cantonese.
- **Numbers and dates as digits**: on by default ("下午3点"). Only for SenseVoice and for plugins that support it.
- **Runs on**: the CPU by default, which is usually also the fastest. SenseVoice can use a discrete graphics card; it is timed
  against the CPU when you choose it. If it is slower, the CPU is suggested; if it cannot run the model, the CPU stays in use.
- Punctuation is added and follows the current Chinese or English punctuation state.

A model is loaded when you first speak and unloaded after 10 minutes without use.

## Voice plugins

Choose a plugin in the Voice row of Settings > Models; see [Model plugins](model-plugins.en.md). It needs a second confirmation,
because it gets your recordings.

- Some plugins get the whole recording when you stop; others get it while you speak, and the text so far is shown on the voice bar,
  or [in the input box](#show-the-text-in-the-input-box-while-you-speak).
  With these, Esc cannot take back audio already sent.
- While waiting for a plugin, the voice bar shows the seconds passed; Esc cancels.
- If the plugin fails, times out, or its settings are changed meanwhile, the recording stops and the reason is shown. The built-in
  model is not used instead.
- Voice plugins are not used in password and private input boxes.

## Messages

When something goes wrong, a message is shown where the voice bar is, and nothing is typed.

| Message | Cause |
|---|---|
| No speech detected | Nobody spoke in the recording |
| No text recognized | Someone spoke, but no text was recognized |
| No microphone found, The microphone cannot be used | There is no microphone, or it failed |
| Microphone access is off | Let desktop apps use the microphone in Windows Settings > Privacy & security > Microphone |
| Download the voice model in Settings first | No model has been downloaded |
| Voice input is off | Turn on the switch on the Voice input page |
| Speech recognition failed | The model could not run; removing it and downloading it again may help |
| Restart this program to use voice input | The program was open before Zhiyi was updated; restart it |
| The plugin does not support this language | Choose another recognition language |
| The voice plugin is not ready, is still loading, failed, did not answer in time | Look at the plugin's status on the Models page |

## Licenses

- SenseVoice-Small (FunAudioLLM, Alibaba Tongyi Lab; exported by k2-fsa sherpa-onnx): FunASR Model Open Source License 1.1. You may
  use, copy, modify and share it, naming its source and authors and keeping the model name.
- Qwen3-ASR-0.6B (Qwen team, Alibaba): Apache-2.0. Zhiyi exported the official weights to ONNX and quantized them, without
  retraining.
- Silero VAD (tells whether someone speaks): MIT.

The full license texts are downloaded with the models.

## Implementation

For developers.

- **Keys**: the input method component tells a tap from a hold (see [Tap and hold](key-gestures.md), in Chinese) and sends the engine
  `kVoiceKeyPress` and so on; while recording, the engine takes the other keys (`Engine::set_voice_capture`).
- **Recording and recognition**: `server/src/voice_service.cc` runs the whole process, `voice_recorder.cc` records 16 kHz mono with
  WASAPI. SenseVoice is in `engine/src/voice_recognizer.cc`, Qwen3-ASR in `engine/src/qwen_asr.cc`, plugins in
  `server/src/voice_plugin_backend.cc`. Graphics cards are used through DirectML.
- **Speech detection**: Silero VAD only drives the waveform and finds speech and pauses; the model always gets the whole recording.
  The installer puts a copy next to `zhiyi-server.exe`, used with a voice plugin when no built-in model is downloaded.
- **Text while speaking**: Qwen3-ASR recognizes the whole recording so far again and again, and once more at the end; the last
  result counts.
- **Voice bar**: `server/src/voice_overlay.cc`; it does not take the focus.
- **Text**: the input method component polls with `VOICE_STATUS` and shows the result as its own composition
  (`tsf/src/text_service_voice.cpp`); when the input box changes it sends `VOICE_CANCEL`.
  With `voice.text_in_box` on, the poll carries `kVoiceStatusTextInBox`: the server then also returns the text so far while recording
  and recognizing, and does not draw it on the voice bar.
- **Model files**: in the GitHub release tagged `voice` and on the ModelScope mirror, each model with a signed manifest
  (`voice.json`, `voice-qwen3-asr.json`). They are installed in `voice\v<version>\` and `voice-qwen3-asr\v<version>\` in the local
  data folder; the file names are in `engine/include/cxxime/voice_files.h`. Timing results are kept in `voice-gpu.json`.

Settings found only in the configuration file:

| Setting | Default | Meaning |
|---|---|---|
| `voice.max_seconds` | 120 | Longest recording in seconds (5–300); an input takes about 680 Chinese characters, of a longer text only the beginning is typed |
| `voice.auto_stop_ms` | 2000 | Pause that finishes a recording (500–10000 ms, 0 = never); only for "press twice" |
| `voice.min_gpu_memory_mb` | 1000 | Cards with less memory are not listed |
| `shortcuts.hold_ms` | 400 | How long a key is held to count as a hold (100–2000 ms) |
