# Voice input

[中文](voice-input.md)

Press a shortcut and speak; what you said is turned into text in the input box. With the built-in models (SenseVoice-Small, Qwen3-ASR-0.6B) recognition runs entirely on this computer, and recordings are never kept or sent;
with a voice plugin chosen, the recording is handed to the plugin and leaves Zhiyi, and the plugin may send it over the network (see "Voice plugins" below and the [privacy notice](privacy.en.md)).

## How to use it

1. Download a model under "Built-in voice models" on the "Settings > Voice input" page (a download neither chooses the model nor turns voice input on):
   - **SenseVoice-Small** (about 240 MB, recommended, the default choice): recognizes the whole recording after you stop; about 0.1 s a sentence on the CPU;
   - **Qwen3-ASR-0.6B** (about 680 MB): more accurate, and the text appears on the voice bar while you speak; runs on the CPU only, the text usually comes 0.5 to 1 s after you stop.
   Which model is used is chosen in the "Voice" row on the Models page (`voice.model`), or with "Use this" on a downloaded model on the Voice input page.
2. Turn on "Turn on voice input" (`voice.enable`).
3. On the same page, give voice input a shortcut (none by default). Like the four switch keys on the Keys page, it can be Shift or Ctrl tapped alone,
   a Ctrl / Alt combination, Shift + Space or F1–F11, and it cannot repeat one of them. The arrow on the right of the key box picks a one-sided key such as right Ctrl.
   (In the old settings window on 32-bit Windows, the model is chosen and downloaded in the "Voice" row on the Models page, "Not used" turns it off, and the shortcut is on the Keys page.)
4. In an input box, press the shortcut and start speaking. The voice bar appears at the bottom of the screen (the screen the input box is on): a microphone on the left, a waveform in the middle that moves while someone speaks
   and is a flat line otherwise, and a stop button on the right.
5. Press the shortcut again, or click the stop button on the voice bar, to finish. The voice bar shows "Recognizing", usually for less than a second.

   With Qwen3-ASR, the whole recording so far is recognized again and again while you speak (each time the last pass is done and another 0.5 s has been recorded; for about 10 s
   of speech that is an update about every 0.3 s), and the text is shown on the voice bar between the waveform and the stop button (only its end when it is too long); when you finish, the whole recording is recognized once more,
   and that result goes into the input box.

   After you stop speaking, 2 s without speech also ends the recording, and the text is committed directly (setting `voice.auto_stop_ms`,
   0 = never end by itself); before you start speaking it waits at least 5 s.

   With "Hold" chosen to the right of the voice input shortcut in "Settings > Voice input" (`voice.key_mode`), you **speak while holding the shortcut** and releasing it finishes and recognizes. A key combination
   starts recording as soon as it is pressed; released within 0.4 s (`shortcuts.hold_ms`) it counts as a mistake and is quietly dropped; Shift / Ctrl alone starts only after being held for 0.4 s. If another key is pressed while Ctrl
   is held (such as Ctrl+C), this recording is quietly dropped and the combination works as usual; if another switch key is pressed while holding, the voice key is first treated as released (finish and recognize),
   then the switch happens. See [Tap and hold for shortcuts](key-gestures.md).
5. The recognized text goes into the input box underlined:
   - **Backspace** or **Esc**: deletes all of it; held down, it still deletes only this text: release it and press again to go on deleting the text before it;
   - **Enter**: confirms it (only confirms: no new line, and no message is sent in a chat program);
   - **any other key**: confirms it, then the key works as usual (for example, you go on typing pinyin); clicking elsewhere also confirms it.

   Older Win32 programs such as Sublime Text drop underlined text altogether when you click or switch windows, so in these programs the text is committed directly,
   not underlined (Backspace deletes only one character).

From pressing the shortcut until the text appears, keys do not reach the input box (except system keys such as Alt+Tab and the Windows key); Esc drops this recording.
When the input box loses focus (you switch to another window or another input box), this recording is dropped as well.

A recording is at most 60 s long; then it ends and is recognized (config file `voice.max_seconds`, 5–300).

In these cases a message is shown where the voice bar is, disappears after a few seconds, and nothing is typed:

| Message | Cause |
|------|------|
| No speech detected | Nobody spoke in the recording (only silence or noise) |
| No text recognized | There was speech, but no text was recognized |
| No microphone found / The microphone cannot be used | There is no microphone, or the microphone failed |
| Microphone access is off (Windows privacy settings) | "Let desktop apps access your microphone" is off in Windows "Settings > Privacy & security > Microphone" |
| Download the voice model in Settings first | The model has not been downloaded yet |
| Voice input is off | The switch on the Voice input page is off (old settings window: the "Voice" row on the Models page is set to "Not used") |
| The plugin does not support this language | A voice plugin is chosen, and the recognition language is not in the plugin's `languages`, nor does the plugin list `auto` |
| Restart this program to use voice input | This program is still using the input method components from before an update; restarting the program fixes it |

## Voice plugins

The "Voice" row on the Models page can also choose a voice plugin (see [Model plugins](model-plugins.en.md), SDK protocol section 7). A plugin runs in the `voice.mode` its manifest gives; Zhiyi does not decide that itself:

- **`final`**: nothing is sent while recording; when you finish, the whole recording is handed to the plugin, and the voice bar shows the plugin's name, "Recognizing" and the seconds waited so far.
- **`stream`**: the recording is handed to the plugin from the moment the shortcut is pressed (a chunk about every 0.1 s), and the text the plugin recognizes is shown on the voice bar as with Qwen3-ASR; when you finish, that text stays on the bar (greyed), followed by "Recognizing", until the plugin gives the final text. Esc, no speech or switching away from the program cancels this recording (the plugin receives `voice.cancel`); audio already sent cannot be taken back.

In both modes the text comes out as with the built-in models: committed directly when a pause ends the recording in press-twice mode, underlined when the shortcut or the stop button ends it, and underlined when the key is released in hold mode. When the plugin fails, times out or the settings change, recording stops at once and the voice bar says why; the built-in model is not used instead.

## Recognition

- **Model**: SenseVoice-Small (FunAudioLLM, Alibaba Tongyi Lab), in the int8 ONNX version exported by k2-fsa sherpa-onnx.
  It supports Mandarin, English, Cantonese and Chinese mixed with English, and adds punctuation; other dialects are not supported yet.
  "Language" can be Automatic, Mandarin, English or Cantonese.
- **Qwen3-ASR-0.6B** (Alibaba Qwen team): an ONNX mixed-precision version Zhiyi exported from the official weights (audio encoder 8-bit; the decoder's attention projections and
  `down_proj` 8-bit, the rest 4-bit; the input embeddings and the output layer share one copy), not retrained; the files are in this repository's release tagged
  `voice` (see "Model files" below). The languages are the same as above (with "Automatic" the model decides, and it supports more languages); how numbers are written is up to the model,
  so "Numbers and dates as digits" has no effect. Error rates on 200 sentences sampled evenly from each test set (character error rate for Chinese / word error rate for English, %):

  | Model | AISHELL-1 | FLEURS Mandarin | LibriSpeech test-clean | FLEURS English |
  |---|---|---|---|---|
  | SenseVoice-Small int8 | 4.12 | 7.87 | 3.62 | 9.42 |
  | Qwen3-ASR-0.6B mixed precision | **2.77** | **6.58** | **2.15** | **5.77** |

  The official BF16 version scores 2.67 / 6.46 / 1.97 / 5.58. Median time per sentence (Ryzen 5 9600X, 4 threads) is about 0.66 s, SenseVoice about 0.07 s.
  Text while you speak follows the official streaming method: each time the whole recording so far is recognized again; once 4 s have been recorded (the official default of 2 chunks × 2 s), the previous result minus
  its last 5 tokens is given as the start of the answer, so text already shown hardly ever changes.
- **Numbers**: by default numbers and dates are written as digits ("下午3点", "10月15号"); this can be turned off under "Recognition" on the Voice input page ("Numbers and dates as digits", `voice.itn`).
- **Punctuation**: follows the Chinese / English punctuation state. With English punctuation, full-width punctuation in the result is replaced by half-width (`，` → `, `).
- **Whether someone is speaking**: Silero VAD (v4) decides every 32 ms whether someone is speaking; this is used only to move the waveform and to tell whether the recording has speech at all;
  if it does, the whole recording is given to the model at once, not cut into segments (cutting loses the first characters).
- **Device** ("Runs on:"): recognition runs on the CPU by default, about 0.1 s a sentence (about 0.1 s for a recording of about 10 s; loading the model takes about 1 s);
  a graphics card can also be chosen (DirectML: a discrete card that Direct3D 12 can use with 1 GB or more of its own memory; integrated graphics are not listed; the threshold is `voice.min_gpu_memory_mb`). When a card is chosen, Settings first times it:
  the model recognizes three pieces of sound of about 5 s and different lengths on that card and on the CPU, the times of both are shown, and when the card is slower a warning color suggests the CPU
  (the choice stays); a card the model cannot run on goes back to the CPU and is not listed again until the driver or the model is updated. Results are kept per card, driver and model version in
  `voice-gpu.json` in the local data folder. After a model is downloaded it is also timed once on the chosen device.
  DirectML has to prepare once for each new recording length, and every utterance has a different length, so a graphics card is often slower than the CPU (an
  RTX 5070 Ti about 0.2 s, the CPU about 0.05 s); the CPU is usually the better choice. On a graphics card only basic graph optimizations are used (ONNX Runtime 1.24's higher
  optimizations crash while building this model on DirectML); when loading on the card fails, the server switches to the CPU by itself.
- The model is loaded the first time you speak (loading while recording) and unloaded from memory after 10 minutes unused. Qwen3-ASR takes about 1.5 s to load and about 1 GB of memory once loaded.

## Model files

The models are not in the installer. They are downloaded from this repository's release tagged `voice` (or its ModelScope mirror, by version under `releases/voice/v<version>/`) when "Download" is clicked on the Voice input page: the signed manifest `voice.json` (`voice.json.sig`),
`model.int8.onnx`, `tokens.txt`, `silero_vad.onnx` and the model's license, each checked for size and SHA-256.
The files go to `voice\v<version>\` in the local data folder; `voice\voice.json` records the installed version
(`engine/include/cxxime/voice_files.h`). An update is installed next to the old version, and the old version is deleted once it is no longer in use.

Qwen3-ASR has its own signed manifest `voice-qwen3-asr.json` (`.sig`) in the same release; its files are `qwen3-asr-encoder.onnx`,
`qwen3-asr-decoder.onnx` (two ONNX graphs), `qwen3-asr-tokens.txt` (the bytes of each token), `qwen3-asr-mel.bin` (the mel filters),
`qwen3-asr.json` (the prompt tokens before and after the audio), `silero_vad.onnx` (the same file as SenseVoice's) and the license, installed in
`voice-qwen3-asr\v<version>\` in the local data folder. Versions before 1.6.6 read only `voice.json` and do not touch this folder.

Licenses: SenseVoice-Small is under the FunASR Model Open Source License 1.1 (you may use, copy, modify and share it, with attribution to its source and authors and keeping the model name),
Qwen3-ASR-0.6B under Apache-2.0, and Silero VAD under the MIT license; the full license texts are downloaded with the models (`LICENSE-SenseVoice.txt`,
`LICENSE-Qwen3-ASR.txt`, `LICENSE-silero-vad.txt`).

Another copy of `silero_vad.onnx` comes with the installer next to `zhiyi-server.exe` (license in `licenses\silero-vad-MIT.txt`),
so that with a voice plugin chosen and no built-in model downloaded, speech can still be detected (ending on a pause, releasing in hold mode).

## Implementation

- **Keys**: the input method component tells whether the voice shortcut (`shortcuts.voice_input`, or `toggle_voice` in `ascii_composer.switch_key`)
  is tapped or held ([Tap and hold for shortcuts](key-gestures.md)) and sends the engine "start / finish / drop" (`kVoiceKeyPress` and so on);
  the engine asks for a recording and first commits the pinyin being typed as it is; during recording and recognition (`Engine::set_voice_capture`) the engine swallows
  every key except modifier keys alone and the other switch keys, and Esc means drop. For programs still using the old input method component, the engine recognizes the voice shortcut itself (`engine.cc`).
- **Recording and recognition** (`server/src/voice_service.cc`): zhiyi-server opens the default microphone in WASAPI shared mode, and Windows
  converts it to 16 kHz mono (`voice_recorder.cc`); recognition uses Zhiyi's own ONNX Runtime (the same one as the recommendation model, CPU or DirectML);
  the preprocessing (Kaldi filter banks, 7-frame stacking) and CTC decoding are in `engine/src/voice_recognizer.cc`. Qwen3-ASR is in
  `engine/src/qwen_asr.cc`: the preprocessing follows the official processor (Whisper-style 128-dim log-mel spectrogram, padded to 30 s); after the encoder produces the audio vectors,
  the decoder generates tokens one by one with a KV cache (greedy); the passes for text while you speak run one after another on a server worker thread, and a pass waits while the previous one is unfinished.
- **Voice bar** (`voice_overlay.cc`): a topmost layered window in the server that does not take focus, drawn in software (Direct2D), following the candidate window's theme.
- **Text** (`tsf/src/text_service_voice.cpp`): once the reply to the shortcut says recording has started, the input method component asks every 100 ms
  (`VOICE_STATUS`), and shows the text it gets as its own composition (underlined); when the input box changes it tells the server to drop the recording (`VOICE_CANCEL`).

During development, the private tool `voice_smoke <model folder> <GPU index or -1> file.wav...` recognizes 16 kHz mono WAV files directly;
`voice_smoke --qwen <model folder> [--stream] [--step seconds] file.wav...` uses Qwen3-ASR, and `--stream` also prints each step of text while you speak.
