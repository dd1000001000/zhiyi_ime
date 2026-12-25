// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// The 0.5B model of 高级模型, downloaded by Settings into local_data_dir() (data_path.h):
//
//   uni\uni.json      what is installed:
//                     {"version": 1, "dir": "v1",
//                      "base": {"version": "1", "file": "base-Q8_0.gguf"},
//                      "loras": [{"id": "compose", "base": "1", "file": "lora-compose-q8_0.gguf"}]}
//                     A LoRA may have "can": what this file learned that the first of its kind had not (kUniCan...).
//   uni\v<N>\         the base, the LoRAs (one for each function, uni_model.h), LICENSE-*.txt
//   uni\v<N>\runtime\ llama-server.exe and its DLLs (our build: /score)
//
// Each version has its own folder, as the translator's (translator_files.h).
#ifndef CXXIME_UNI_FILES_H_
#define CXXIME_UNI_FILES_H_

namespace cxxime {

constexpr char kUniDir[] = "uni";
constexpr char kUniInstalled[] = "uni.json";
constexpr char kUniRuntimeDir[] = "runtime";
constexpr char kUniServerExe[] = "llama-server.exe";

// "can" of choice (高级选词):
constexpr char kUniCanWubi[] = "wubi";                   // 五笔
constexpr char kUniCanHantWubi[] = "hant_wubi";          // 繁體五笔
constexpr char kUniCanEnglishNotes[] = "english_notes";  // notes (记忆) with English candidates

}  // namespace cxxime

#endif  // CXXIME_UNI_FILES_H_
