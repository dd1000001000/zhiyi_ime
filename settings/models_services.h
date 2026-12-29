// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// What the WebView2 Models page (web_api_models.cc) needs from the disk, the network, zhiyi-server and
// Windows, behind one interface, so its handlers are tested without a window, a download, a plugin
// package or a graphics card (test/settings/models_page_test.cc installs a fake one).
//
// The real services are models_services.cc, part of zhiyi-settings.exe only; it installs itself when
// the program starts (a static object there). Without it (web_api_test) every call is the "nothing
// there" answer of the defaults below.
//
// Threads: the calls marked "worker" read whole plugin packages, download or time a model: the page
// runs them through run_worker and posts the result back to the window thread. ask_native runs on the
// window thread only (a modal MessageBox: the plugin consent and the voice confirmation stay native,
// DESIGN §5.3); every other call is quick and may run anywhere.

#ifndef CXXIME_SETTINGS_MODELS_SERVICES_H_
#define CXXIME_SETTINGS_MODELS_SERVICES_H_

#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

#include <json.hpp>

#include <cxxime/config.h>
#include <cxxime/gpu_adapters.h>

#include "installed_models.h"
#include "models_util.h"

namespace cxxime {
namespace settings {
namespace models_page {

// update::Status without update.h (the handlers do not link the update library).
enum class Status { kOk, kNotFound, kNetwork, kInvalid, kDisk, kCancelled };

// What the consent on record says.
struct ConsentOnRecord {
    bool covers = false;  // the package as it is now
    bool after = false;   // that 高级选词 and 高级联想 send the text after the caret too
};

// What the first reading of a package found (models::confirm_package's "take" + "read and ask" without
// the asking, which the page does with ask_native).
struct ConsentCheck {
    enum class Step { kOnRecord, kUnusable, kAsk };
    Step step = Step::kUnusable;
    std::string error;          // kUnusable: English (a manifest's, the disk's words)
    bool unreadable = false;    // kUnusable: the package could not be read (error says why)
    bool too_long = false;      // kUnusable: the command and environment are too long to show whole
    std::string record;         // kOnRecord: the consent record (plugin::consent_hash) the voice step needs
    ConsentOnRecord on_record;  // kAsk with covers: but not for the text after the caret
    // kAsk: what the dialog shows and what the consent is saved for.
    std::string digest;         // the package digest the dialog is built on
    std::string program;        // the resolved program
    std::string command;        // the command line as shown (one line)
    std::vector<std::pair<std::string, std::string>> env;
    std::string folder;
    std::uint64_t files = 0;
    std::uint64_t bytes = 0;
    models::ConsentDeclares declares;
};

struct ConsentSave {
    enum class Step { kSaved, kChanged, kNotSaved };
    Step step = Step::kNotSaved;
    std::string record;  // kSaved: the consent record
};

// recycle_plugin_and_data's result as the page reports it.
struct PluginDelete {
    models::FolderDelete folder = models::FolderDelete::kAbsent;
    std::string folder_left_at;  // UTF-8
    models::FolderDelete data = models::FolderDelete::kAbsent;
    std::string data_left_at;
};

enum class ImportFailure { kNone, kNoManifest, kBadManifest, kZip, kIo };

// A plugin zip unpacked into a staging folder and checked (the Win32 page's ImportJob).
struct ImportUnpacked {
    ImportFailure failure = ImportFailure::kNone;
    std::string detail;     // English
    std::string detail_zh;  // the archive's problem in Chinese
    std::string id;         // derived from the folder or archive name
    std::string version;    // of the imported plugin.json ("" = none)
    std::wstring staging;   // <plugins>\.import-<pid>-<n>
    std::wstring staged;    // <staging>\<id>
};

struct FolderReplace {
    bool ok = false;
    std::string why;           // not ok: the system's words
    bool recycled = true;      // ok: the old copy went to the Recycle Bin
    std::string old_left_at;   // ok, not recycled: where the old copy is
};

// What the releases on GitHub offer.
struct RemoteCheck {
    Status status = Status::kNetwork;
    std::uint32_t version = 0;
    std::string name;
};

// An offline package (update::open_offline_package).
struct OfflinePackageInfo {
    Status status = Status::kInvalid;
    enum class Kind { kNone, kTranslator, kVoice, kQwenVoice, kOwnVoice, kGlossary, kUni } kind = Kind::kNone;
    std::uint32_t version = 0;
    std::string name;
    std::string min_app;     // the oldest program that runs it ("" = any)
    bool needs_app = false;  // min_app is newer than this program
    std::uint64_t total_mb = 0;
    std::vector<std::string> loras;  // kUni: the ids in it
    bool large = false;              // kUni: the 1.7B
};

// The texts of "offline.wrong_kind" for a package that another page takes: what it is, where it goes ("{0}" is
// the page `nav`). kind "": no page takes it.
struct OfflinePlace {
    const char* kind = "";
    const char* place = "";
    const char* nav = "";
};
inline OfflinePlace offline_place(OfflinePackageInfo::Kind kind) {
    switch (kind) {
    case OfflinePackageInfo::Kind::kTranslator:
        return {"offline.kind_translator", "offline.place_translator_web", "nav.learning"};
    case OfflinePackageInfo::Kind::kVoice:
    case OfflinePackageInfo::Kind::kQwenVoice: return {"offline.kind_voice", "offline.place_voice_web", "nav.voice"};
    case OfflinePackageInfo::Kind::kOwnVoice: return {"offline.kind_own_voice", "offline.place_own_voice_web", "nav.voice"};
    case OfflinePackageInfo::Kind::kGlossary: return {"offline.kind_glossary", "offline.place_glossary", "nav.learning"};
    case OfflinePackageInfo::Kind::kUni: return {"offline.kind_uni", "offline.place_uni_web", "nav.playground"};
    case OfflinePackageInfo::Kind::kNone: break;
    }
    return {};
}

struct TranslatorTest {
    bool works = false;
    int device_ms = 0;  // the chosen card; 0: not timed (the CPU was chosen)
    int cpu_ms = 0;     // 0: not timed or it failed
};

// Why the voice sample (own_voice.h) could not be recorded.
enum class SampleError {
    kNone,
    kNoMicrophone,
    kDenied,      // by Windows' privacy settings
    kMicrophone,  // it cannot be used
    kTooShort,    // too little speech in it
    kNotSaved,
};

// 高级模型 on disk (uni_files.h).
struct UniInstalled {
    bool present = false;
    std::uint32_t version = 0;
    std::uint64_t size_mb = 0;
    std::vector<std::string> loras;  // ids (uni_model.h)
};

using ProgressMb = std::function<void(std::uint64_t done_mb, std::uint64_t total_mb)>;

class ModelsServices {
public:
    virtual ~ModelsServices() = default;

    // ---- Threads: `task` off the window thread (a detached thread); the defaults run it at once.
    virtual void run_worker(std::function<void()> task) { task(); }

    // ---- Plugins
    virtual std::vector<PluginInfo> plugins() { return {}; }
    virtual nlohmann::json plugin_status() { return nlohmann::json::object(); }  // plugin_status.json
    // Worker: reads every file of the package.
    virtual ConsentOnRecord consent_on_record(const std::string& id) { (void)id; return {}; }
    // Worker: the first digest and plugin.json for the consent dialog. `after`: the consent must say that the text after
    // the caret goes out too.
    virtual ConsentCheck check_consent(const std::string& id, bool after) {
        (void)id;
        (void)after;
        ConsentCheck check;
        check.error = "no plugins here";
        return check;
    }
    // Worker: the package again; the consent is saved only when it is the one `shown` was built on.
    virtual ConsentSave save_consent(const std::string& id, const ConsentCheck& shown) {
        (void)id;
        (void)shown;
        return {};
    }
    virtual std::string voice_acked(const std::string& id) { (void)id; return {}; }  // the record acked
    virtual bool grant_voice_ack(const std::string& id, const std::string& record) {
        (void)id;
        (void)record;
        return false;
    }
    virtual bool revoke_consent(const std::string& id) { (void)id; return true; }
    // Window thread: a native Yes/No warning box owned by `window`; true for Yes. Test mode: no box
    // (ZHIYI_SETTINGS_TEST_CONSENT=yes answers Yes, anything else No).
    virtual bool ask_native(void* window, const std::string& text, const std::string& title) {
        (void)window;
        (void)text;
        (void)title;
        return false;
    }
    // A config patch zhiyi-server applies before it answers (starts the server first). Test mode: not
    // sent, true.
    virtual bool patch_server(const std::string& patch) { (void)patch; return false; }
    // Up to about five seconds, until the server has stopped the plugin's process.
    virtual void wait_until_stopped(const std::string& id) { (void)id; }
    // The plugin's folder and then its data folder to the Recycle Bin (test mode: deleted, the sandbox
    // is the test's own).
    virtual PluginDelete delete_plugin(const std::string& id, void* window) {
        (void)id;
        (void)window;
        return {};
    }
    virtual std::string data_folder(const std::string& id) { (void)id; return {}; }  // UTF-8, "" = none
    virtual bool data_folder_exists(const std::string& id) { (void)id; return false; }
    // Explorer on the plugins folder or on `id`'s data folder (made first). Test mode: nothing opens.
    virtual bool open_plugins_folder() { return false; }
    virtual bool open_data_folder(const std::string& id) { (void)id; return false; }
    // Worker: unpacks and checks a plugin zip into a staging folder of the plugins folder.
    virtual ImportUnpacked unpack_plugin(const std::wstring& zip, const ProgressMb& progress) {
        (void)zip;
        (void)progress;
        ImportUnpacked result;
        result.failure = ImportFailure::kIo;
        return result;
    }
    virtual bool plugin_exists(const std::string& id) { (void)id; return false; }
    virtual std::string installed_version(const std::string& id) { (void)id; return {}; }
    // The staged plugin to <plugins>\<id>; "" when it worked, else the system's words.
    virtual std::string move_staged(const ImportUnpacked& unpacked, const std::string& id) {
        (void)unpacked;
        (void)id;
        return "not available";
    }
    virtual void discard_staged(const ImportUnpacked& unpacked) { (void)unpacked; }
    // The installed <plugins>\<id> replaced by `staged` (the old copy to the Recycle Bin).
    virtual FolderReplace replace_folder(const std::string& id, const std::wstring& staged, void* window) {
        (void)id;
        (void)staged;
        (void)window;
        return {};
    }

    // ---- Built-in models (translator_files.h, voice_files.h, update.h)
    virtual Installed translator() { return {}; }
    virtual Installed voice_model(bool qwen) { (void)qwen; return {}; }
    virtual RemoteCheck check_translator() { return {}; }  // worker
    virtual RemoteCheck check_voice(bool qwen) { (void)qwen; return {}; }  // worker
    // Worker: checks the release again and installs it. `needs_app` gets the program version the
    // release needs when this one is too old (then kInvalid).
    virtual Status install_translator(const std::atomic<bool>* cancel, const ProgressMb& progress,
                                      std::string* needs_app) {
        (void)cancel;
        (void)progress;
        (void)needs_app;
        return Status::kNetwork;
    }
    virtual Status install_voice(bool qwen, const std::atomic<bool>* cancel, const ProgressMb& progress,
                                 std::string* needs_app) {
        (void)qwen;
        (void)cancel;
        (void)progress;
        (void)needs_app;
        return Status::kNetwork;
    }
    // An offline package: what it holds (quick, the signature is checked), then installing it (worker).
    virtual OfflinePackageInfo open_offline(const std::wstring& path) { (void)path; return {}; }
    virtual Status install_offline(const std::wstring& path, const std::atomic<bool>* cancel,
                                   const ProgressMb& progress) {
        (void)path;
        (void)cancel;
        (void)progress;
        return Status::kInvalid;
    }
    // Deletes the model's files (the translator's model server ended first); false when some stay.
    virtual bool remove_translator() { return true; }
    virtual bool remove_voice(bool qwen) { (void)qwen; return true; }

    // ---- 只输入我的声音 (own_voice.h): the speaker model, as the voice models (its offline package: open_offline and
    // install_offline), and the user's voice sample.
    virtual Installed own_voice_model() { return {}; }
    virtual RemoteCheck check_own_voice() { return {}; }  // worker
    virtual Status install_own_voice(const std::atomic<bool>* cancel, const ProgressMb& progress, std::string* needs_app) {
        (void)cancel;
        (void)progress;
        (void)needs_app;
        return Status::kNetwork;
    }
    virtual bool remove_own_voice() { return true; }
    virtual bool has_voice_sample() { return false; }
    virtual bool delete_voice_sample() { return true; }  // false: it is still there
    // Worker: records from the microphone until finish_sample or cancel_sample. `heard`: the level (0-1) and the seconds
    // so far, about 8 times a second; `ended`: recording has stopped, at max_seconds (kNone) or because the microphone
    // failed; one of the two must still be called. Both come from another thread. Test mode: kNoMicrophone.
    virtual SampleError start_sample(const Config& config, std::function<void(float level, int seconds)> heard,
                                     std::function<void(SampleError)> ended) {
        (void)config;
        (void)heard;
        (void)ended;
        return SampleError::kNoMicrophone;
    }
    // Worker: checks what was recorded (own_voice_sample_min_ms of speech) and saves it in place of the old sample, which
    // stays when this fails.
    virtual SampleError finish_sample(const Config& config) { (void)config; return SampleError::kNotSaved; }
    virtual void cancel_sample() {}  // worker

    // ---- 高级模型 (uni_model.h). `large`: the 1.7B, not the 0.5B. Its offline package: open_offline and install_offline;
    // the cards: translator_gpus(playground.uni.min_gpu_memory_mb).
    virtual UniInstalled uni(bool large) { (void)large; return {}; }
    virtual RemoteCheck check_uni(bool large) { (void)large; return {}; }  // worker
    // Worker: as install_translator. `loras`: ids wanted besides those already installed.
    virtual Status install_uni(bool large, const std::vector<std::string>& loras, const std::atomic<bool>* cancel,
                               const ProgressMb& progress, std::string* needs_app) {
        (void)large;
        (void)loras;
        (void)cancel;
        (void)progress;
        (void)needs_app;
        return Status::kNetwork;
    }
    virtual bool remove_uni(bool large) { (void)large; return true; }  // worker
    // Worker: Model::time_conversion on `device` and on the processor; on "cpu" only cpu_ms is filled. Without 混输's LoRA:
    // only whether the model starts there. `config`: which model, its context and the processor's threads.
    virtual TranslatorTest test_uni(const std::string& device, const Config& config) {
        (void)device;
        (void)config;
        return {};
    }

    // ---- Devices
    virtual std::vector<GpuAdapter> translator_gpus(std::uint64_t min_memory_mb) {
        (void)min_memory_mb;
        return {};
    }
    virtual std::vector<GpuAdapter> voice_gpus(std::uint64_t min_memory_mb) {
        (void)min_memory_mb;
        return {};
    }
    virtual CpuInfo cpu() { return {}; }
    virtual TranslatorTest test_translator(const std::string& device) {  // worker
        (void)device;
        return {};
    }
    // Worker: voice::time_recognition of the installed SenseVoice, ms (0: it does not run there).
    virtual double time_voice(int gpu_index) { (void)gpu_index; return 0.0; }
    // translator-gpu.json (installed_models.h). gpu_ms 0: it does not run there.
    virtual void remember_translator_test(const GpuAdapter& adapter, double gpu_ms, double cpu_ms) {
        (void)adapter;
        (void)gpu_ms;
        (void)cpu_ms;
    }
    // voice-gpu.json (installed_models.h).
    virtual std::string voice_model_id() { return {}; }
    virtual nlohmann::json voice_tests() { return {{"tests", nlohmann::json::array()}}; }
    virtual void remember_voice_test(const GpuAdapter& adapter, const std::string& model, double gpu_ms,
                                     double cpu_ms) {
        (void)adapter;
        (void)model;
        (void)gpu_ms;
        (void)cpu_ms;
    }

    // ---- Keys: the voice key as the Keys page shows it ("Ctrl + Alt + V"); "" = none.
    virtual std::string voice_key_text(const Config& config) { (void)config; return {}; }
};

// The services the page uses: the program's own once models_services.cc installed them, else the
// defaults above. `services` must outlive every use (a static object, or a test's for its run).
ModelsServices& services();
void set_services(ModelsServices* services);

}  // namespace models_page
}  // namespace settings
}  // namespace cxxime

#endif  // CXXIME_SETTINGS_MODELS_SERVICES_H_
