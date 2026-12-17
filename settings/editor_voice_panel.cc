// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// Voice input under the Models page's voice row (docs/voice-input.md; 2026-12-08, the user: no Voice page; the
// row turns voice input on, "not used" is off, and chooses SenseVoice-Small, Qwen3-ASR-0.6B or a plugin):
// the built-in model's state, download, update and remove (update.h: the release tagged "voice";
// voice_files.h: where it goes), and where and how it recognizes: the CPU or a graphics card (DirectML;
// SenseVoice only), the language, numbers as digits (SenseVoice only, or a plugin that reads "itn"); the
// voice key (set on the Keys page) and how to use it. The longest recording (voice.max_seconds) is only in
// the file.
//
// Choosing a card times the model there and on the CPU (voice::time_recognition, 5 s of sound)
// as the General page does for the recommendation model; the hint shows both, in the warning
// color when the card is slower (the choice stays). A downloaded model is timed on the chosen
// device right away. Results are kept per card, driver and model version in voice-gpu.json in
// local_data_dir(); a card the model cannot run on goes back to the CPU and is not offered
// again until its driver or the model changes.

#include "editor_app.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>

#include <json.hpp>

#include <cxxime/data_path.h>
#include <cxxime/gpu_adapters.h>
#include <cxxime/version.h>
#include <cxxime/voice_files.h>
#include <cxxime/voice_recognizer.h>

#include "editor_app_internal.h"
#include "i18n.h"
#include "key_capture.h"
#include "models_choice.h"
#include "models_install.h"
#include "models_util.h"

namespace cxxime {
namespace settings {

namespace {

namespace fs = std::filesystem;

enum ControlId {
    kVoiceKeysLinkId = 5802,  // 5801 was the Voice page's "on" box (the row is the switch now)
    kVoiceActionId,
    kVoiceRemoveId,
    kVoiceDeviceId,
    kVoiceLanguageId,
    kVoiceItnId,
    // 5808 was the model list, 5810 the link to the Models page (both the row now)
    kVoiceImportId = 5809,
};

constexpr UINT kVoiceCheckedMessage = WM_APP + 100;    // lParam: VoiceChecked*
constexpr UINT kVoiceProgressMessage = WM_APP + 101;   // wParam: MB done, lParam: MB in all
constexpr UINT kVoiceInstalledMessage = WM_APP + 102;  // lParam: VoiceInstalled*
constexpr UINT kVoiceTestedMessage = WM_APP + 103;     // lParam: VoiceTested*

// voice.language in combo order.
const char* const kLanguages[] = {"auto", "zh", "en", "yue"};
const char* const kLanguageLabels[] = {"voice.lang_auto", "voice.lang_zh", "voice.lang_en",
                                       "voice.lang_yue"};

struct VoiceChecked {
    update::VoiceCheckResult result;
    bool qwen = false;  // the model checked
};

struct VoiceInstalled {
    update::Status status = update::Status::kNetwork;
    std::wstring error;  // shown when not empty
};

struct VoiceTested {
    bool card = false;    // a card was timed (else only the CPU)
    GpuAdapter adapter;   // that card
    std::string model;    // model_id() of what was timed
    double gpu_ms = 0.0;  // 0: it does not run on the card
    double cpu_ms = 0.0;  // 0: not timed, or it failed
};

// The built-in model the voice row stands for: the one chosen, else the one chosen last (what the state and
// the download buttons are about while the row says "not used").
voice::VoiceModel chosen_model(const Config& config) {
    return models_voice_builtin_qwen(config) ? voice::VoiceModel::kQwen : voice::VoiceModel::kSenseVoice;
}

std::string model_id() { return model_install::voice_model_id(); }
nlohmann::json read_test_state() { return model_install::read_voice_tests(); }
const nlohmann::json* find_test(const nlohmann::json& state, const GpuAdapter& adapter, const std::string& model) {
    return model_install::find_voice_test(state, adapter, model);
}
void remember_test(const VoiceTested& tested) {
    model_install::remember_voice_test(tested.adapter, tested.model, tested.gpu_ms, tested.cpu_ms);
}

std::wstring format_ms(const wchar_t* text, double gpu_ms, double cpu_ms) {
    std::wstring out = text;
    const std::pair<const wchar_t*, double> values[] = {{L"{0}", gpu_ms}, {L"{1}", cpu_ms}};
    for (const auto& [mark, ms] : values) {
        const size_t at = out.find(mark);
        if (at != std::wstring::npos) out.replace(at, 3, std::to_wstring(static_cast<int>(ms + 0.5)));
    }
    return out;
}

std::wstring fill(std::wstring text, std::initializer_list<std::wstring> values) {
    int i = 0;
    for (const std::wstring& value : values) {
        const std::wstring mark = L"{" + std::to_wstring(i++) + L"}";
        const size_t at = text.find(mark);
        if (at != std::wstring::npos) text.replace(at, mark.size(), value);
    }
    return text;
}

// Downloads `manifest` (or copies it from the offline package `package`, issue #52) and installs it
// (models_install.h); the progress goes to the window.
VoiceInstalled install(const update::VoiceManifest& manifest, const std::atomic<bool>* cancel,
                       HWND window, voice::VoiceModel model, const update::OfflinePackage* package = nullptr) {
    VoiceInstalled result;
    result.status = model_install::install_voice(
        manifest, cancel,
        [window](std::uint64_t done_mb, std::uint64_t total_mb) {
            PostMessageW(window, kVoiceProgressMessage, static_cast<WPARAM>(done_mb), static_cast<LPARAM>(total_mb));
        },
        model, package);
    return result;
}

}  // namespace

// 2026-12-08: under the Models page's voice row (the inference options of the user's request): the built-in
// model's state and downloads, the device, the language, numbers, then the voice key and how to use it.
int EditorApp::create_voice_controls(HWND panel, int x0, int y, int width) {
    const int right = x0 + width;
    const int labels = label_width({"voice.device", "voice.language", "voice.key"});
    hVoiceStatus_ = CreateWindowExW(0, L"STATIC", L"", WS_CHILD | WS_VISIBLE | SS_LEFT | SS_ENDELLIPSIS,
                                    x0, y + S(5), (std::max)(S(120), width - S(216)), S(kFontPt + 8), panel,
                                    nullptr, GetModuleHandle(nullptr), nullptr);
    SendMessageW(hVoiceStatus_, WM_SETFONT, reinterpret_cast<WPARAM>(get_font()), TRUE);
    hVoiceAction_ = make_button(kVoiceActionId, L"", right - S(206), y, S(120), panel);
    hVoiceRemove_ = make_button(kVoiceRemoveId, tr("learning.remove"), right - S(78), y, S(78), panel);
    y += kRowH;
    // Without GitHub: the offline package, downloaded elsewhere (issue #52).
    make_web_link(kOfflinePackagesLinkId, tr("offline.link"), x0, y + S(4), S(260), panel);
    hVoiceImport_ = make_button(kVoiceImportId, tr("offline.import"), right - S(206), y, S(206), panel);
    y += kRowH;
    hVoiceModelHint_ = make_hint(tr("voice.model_hint"), x0, y - S(4), width, panel, 2);
    y += S(2 * (kFontPt + 6) + 8);

    const int device_x = make_aligned_label(tr("voice.device"), x0, labels, y, panel);
    hVoiceDevice_ = make_combo(kVoiceDeviceId, device_x, y, (std::min)(S(420), right - device_x), panel);
    fill_voice_devices();
    y += kRowH;
    hVoiceDeviceHint_ = make_hint(tr("voice.device_hint"), device_x, y - S(6), right - device_x, panel, 2);
    y += S(2 * (kFontPt + 6));
    const int language_x = make_aligned_label(tr("voice.language"), x0, labels, y, panel);
    hVoiceLanguage_ = make_combo(kVoiceLanguageId, language_x, y, (std::min)(S(300), right - language_x), panel);
    for (const char* key : kLanguageLabels) combo_add(hVoiceLanguage_, tr(key));
    y += kRowH;
    hVoiceItn_ = make_check(kVoiceItnId, tr("voice.itn"), x0, y, width, panel);
    y += kRowH;
    // The voice key stays on the Keys page; here what it is and the way there, then how to use it.
    const int key_x = make_aligned_label(tr("voice.key"), x0, labels, y, panel);
    hVoiceKeyText_ = CreateWindowExW(0, L"STATIC", L"", WS_CHILD | WS_VISIBLE | SS_LEFT, key_x, y + S(5), S(200),
                                     S(kFontPt + 8), panel, nullptr, GetModuleHandle(nullptr), nullptr);
    SendMessageW(hVoiceKeyText_, WM_SETFONT, reinterpret_cast<WPARAM>(get_font()), TRUE);
    make_button(kVoiceKeysLinkId, tr("voice.key_set"), (std::min)(key_x + S(210), right - S(150)), y, S(150), panel);
    y += kRowH;
    const int lines = hint_lines(tr("voice.usage"), x0, width, panel);
    make_hint(tr("voice.usage"), x0, y - S(2), width, panel, lines);
    y += S(lines * (kFontPt + 6) + 6);
    return y;
}

// "CPU（…）", then the cards DirectML offers ("GPU（…）", "GPU 1（…）" …) as on the General page,
// without those the model could not run on (with this driver and model).
void EditorApp::fill_voice_devices() {
    voice_choices_.clear();
    const nlohmann::json state = read_test_state();
    const std::string model = model_id();
    const auto min_memory_mb = static_cast<std::uint64_t>(config_.voice_min_gpu_memory_mb);
    for (const GpuAdapter& adapter : cached_gpu_adapters(min_memory_mb)) {
        const nlohmann::json* test = find_test(state, adapter, model);
        if (!test || test->value("gpu_ms", -1.0) > 0) voice_choices_.push_back(adapter);
    }
    auto named = [](const char* key, const std::wstring& name, const std::wstring& count) {
        std::wstring text = tr(key);
        for (const auto& [mark, value] : {std::pair{L"{0}", &name}, std::pair{L"{1}", &count}}) {
            const size_t at = text.find(mark);
            if (at != std::wstring::npos) text.replace(at, 3, *value);
        }
        return text;
    };
    SendMessageW(hVoiceDevice_, CB_RESETCONTENT, 0, 0);
    const CpuInfo& cpu = cached_cpu_info();
    const std::wstring cpu_name = cpu.name.empty() ? L"?" : utf8_to_wstr(cpu.name);
    combo_add(hVoiceDevice_, (cpu.packages > 1 ? named("general.device_cpus", cpu_name, std::to_wstring(cpu.packages))
                                               : named("general.device_cpu", cpu_name, L""))
                                 .c_str());
    for (std::size_t i = 0; i < voice_choices_.size(); ++i) {
        const std::wstring name = utf8_to_wstr(voice_choices_[i].name);
        combo_add(hVoiceDevice_, (voice_choices_.size() > 1 ? named("general.device_gpu_n", name, std::to_wstring(i + 1))
                                                            : named("general.device_gpu", name, L""))
                                     .c_str());
    }
}

void EditorApp::show_voice_device_hint(const wchar_t* text, bool warning) {
    if (!hVoiceDeviceHint_) return;
    voice_device_warning_ = warning;
    SetWindowTextW(hVoiceDeviceHint_, text);
    InvalidateRect(hVoiceDeviceHint_, nullptr, TRUE);
}

// The hint for the device chosen now: a card's recorded times, else what choosing one does.
void EditorApp::show_voice_device() {
    if (chosen_model(config_) == voice::VoiceModel::kQwen) {
        show_voice_device_hint(tr("voice.device_hint_qwen"), false);
        return;
    }
    const int index = combo_index(hVoiceDevice_);
    if (index > 0 && index <= static_cast<int>(voice_choices_.size())) {
        const nlohmann::json state = read_test_state();
        if (const nlohmann::json* test = find_test(state, voice_choices_[index - 1], model_id())) {
            const double gpu_ms = test->value("gpu_ms", 0.0), cpu_ms = test->value("cpu_ms", 0.0);
            const bool slower = gpu_ms >= cpu_ms;
            show_voice_device_hint(
                format_ms(tr(slower ? "voice.device_slower" : "voice.device_result"), gpu_ms, cpu_ms).c_str(),
                slower);
            return;
        }
    }
    if (index <= 0 && voice_cpu_ms_ > 0) {
        show_voice_device_hint(format_ms(tr("voice.device_cpu_result"), 0, voice_cpu_ms_).c_str(), false);
        return;
    }
    show_voice_device_hint(tr(voice_choices_.empty() ? "voice.device_hint_cpu" : "voice.device_hint"), false);
}

// Times the chosen device: a card and then the CPU, or the CPU alone.
void EditorApp::start_voice_test() {
#ifdef _WIN64  // The voice benchmark requires the x64 ONNX Runtime.
    // SenseVoice only: Qwen3-ASR runs on the CPU.
    voice::InstalledModel installed;
    if (voice_busy_ != VoiceBusy::kNone || chosen_model(config_) != voice::VoiceModel::kSenseVoice ||
        !voice::find_installed(&installed)) {
        return;
    }
    const int index = combo_index(hVoiceDevice_);
    auto* tested = new VoiceTested;
    tested->model = model_id();
    if (index > 0 && index <= static_cast<int>(voice_choices_.size())) {
        tested->card = true;
        tested->adapter = voice_choices_[index - 1];
    }
    voice_busy_ = VoiceBusy::kTesting;
    show_voice_state();
    show_voice_device_hint(tr("voice.device_testing"), false);
    const HWND window = hwnd_;
    std::thread([window, installed, tested] {
        std::string error;
        if (tested->card) {
            tested->gpu_ms = voice::time_recognition(installed.model, installed.tokens,
                                                     static_cast<int>(tested->adapter.index), &error);
        }
        if (!tested->card || tested->gpu_ms > 0) {
            tested->cpu_ms = voice::time_recognition(installed.model, installed.tokens, -1, &error);
        }
        if (!PostMessageW(window, kVoiceTestedMessage, 0, reinterpret_cast<LPARAM>(tested))) delete tested;
    }).detach();
#endif
}

void EditorApp::populate_voice() {
    if (!hVoiceDevice_) return;
    int device = 0;
    for (std::size_t i = 0; i < voice_choices_.size(); ++i) {
        if (voice_choices_[i].key == config_.voice_device) device = static_cast<int>(i) + 1;
    }
    combo_set_index(hVoiceDevice_, device);
    show_voice_device();
    int language = 0;
    for (int i = 0; i < static_cast<int>(std::size(kLanguages)); ++i) {
        if (config_.voice_language == kLanguages[i]) language = i;
    }
    combo_set_index(hVoiceLanguage_, language);
    set_check(hVoiceItn_, config_.voice_itn);
    show_voice_key();
    show_voice_state();
}

// voice.enable, voice.model and plugins.voice are the Models page's voice row (models_read_controls).
void EditorApp::read_voice(Config& config) {
    if (!hVoiceDevice_) return;
    const int device = combo_index(hVoiceDevice_);
    config.voice_device = device > 0 && device <= static_cast<int>(voice_choices_.size())
                              ? voice_choices_[static_cast<std::size_t>(device - 1)].key
                              : std::string();
    const int language = std::clamp(combo_index(hVoiceLanguage_), 0, static_cast<int>(std::size(kLanguages)) - 1);
    config.voice_language = kLanguages[language];
    config.voice_itn = get_check(hVoiceItn_);
}

// The voice key as the Keys page has it now (saved or not).
void EditorApp::show_voice_key() {
    if (!hVoiceKeyText_) return;
    const KeyChoice choice = hVoiceKey_ ? key_capture_get(hVoiceKey_) : KeyChoice::none();
    SetWindowTextW(hVoiceKeyText_, key_choice_text(choice, tr("voice.key_none")).c_str());
}

void EditorApp::show_voice_state() {
    if (!hVoiceStatus_) return;
    const voice::VoiceModel model = chosen_model(config_);
    const bool qwen = model == voice::VoiceModel::kQwen;
    voice::InstalledModel installed;
    const bool have = voice::find_installed(model, &installed);
    if (hVoiceModelHint_) SetWindowTextW(hVoiceModelHint_, tr(qwen ? "voice.model_hint_qwen" : "voice.model_hint"));
    std::wstring status;
    const wchar_t* action = nullptr;
    switch (voice_busy_) {
    case VoiceBusy::kChecking:
        status = tr("learning.checking");
        break;
    case VoiceBusy::kTesting:
        status = fill(tr("voice.installed"), {std::to_wstring(installed.version)});
        break;
    case VoiceBusy::kDownloading:
        status = offline_progress_text(voice_importing_, voice_done_mb_, voice_total_mb_);
        action = tr("learning.cancel");
        break;
    case VoiceBusy::kNone:
        if (!have) {
            status = tr(qwen ? "voice.missing_qwen" : "voice.missing");
            action = tr("learning.download");
        } else {
            status = fill(tr("voice.installed"), {std::to_wstring(installed.version)});
            if (voice_remote_known_ && voice_remote_.version > installed.version) {
                status += L" · " + fill(tr("learning.has_update"), {std::to_wstring(voice_remote_.version)});
                action = tr("learning.update_to");
            } else {
                if (voice_remote_known_) status += L" · " + std::wstring(tr("learning.latest"));
                action = tr("learning.check");
            }
        }
        break;
    }
    if (!voice_note_.empty() && voice_busy_ == VoiceBusy::kNone) status += L" · " + voice_note_;
    SetWindowTextW(hVoiceStatus_, status.c_str());
    std::wstring label = action ? action : L"";
    if (voice_busy_ == VoiceBusy::kNone && have && voice_remote_known_ &&
        voice_remote_.version > installed.version) {
        label = fill(tr("learning.update_to"), {std::to_wstring(voice_remote_.version)});
    }
    SetWindowTextW(hVoiceAction_, label.c_str());
    ShowWindow(hVoiceAction_, action ? SW_SHOW : SW_HIDE);
    EnableWindow(hVoiceAction_, voice_busy_ != VoiceBusy::kChecking && voice_busy_ != VoiceBusy::kTesting);
    ShowWindow(hVoiceRemove_, have && voice_busy_ == VoiceBusy::kNone ? SW_SHOW : SW_HIDE);
    // The device is timed with the model; the options count while the row uses a model (not "not used").
    const std::string row = models_row(models::kVoiceRow);
    const bool off = row == models::kRowOff;
    EnableWindow(hVoiceDevice_, have && !qwen && !off && voice_busy_ == VoiceBusy::kNone);
    EnableWindow(hVoiceItn_, !qwen && !off);  // Qwen3-ASR writes numbers as it does
    EnableWindow(hVoiceLanguage_, !off);
    EnableWindow(hVoiceImport_, voice_busy_ == VoiceBusy::kNone);
    // F3 11.2: a voice plugin replaces the built-in model: the model, the device and the downloads are grayed
    // and the card says who recognizes; voice input can be on without a model; the number box follows the
    // plugin's manifest ("itn"); a plugin that takes less than the user's longest recording says so.
    const bool by_plugin = !models_page_choice(config_, models::kVoiceRow).empty();
    if (by_plugin) {
        bool itn = false;
        int most = 0;
        const bool known = models_voice_plugin(config_, &itn, &most);
        for (HWND control : {hVoiceDevice_, hVoiceAction_, hVoiceRemove_, hVoiceImport_}) {
            EnableWindow(control, FALSE);
        }
        EnableWindow(hVoiceItn_, known && itn);
        EnableWindow(hVoiceLanguage_, TRUE);
        std::wstring text = models_provides_text(config_, models::kVoiceRow);
        if (known && most < config_.voice_max_seconds) {
            text += L" " + fill(tr("models.voice_plugin_max"), {std::to_wstring(most)});
        }
        if (hVoiceModelHint_) SetWindowTextW(hVoiceModelHint_, text.c_str());
    }
    models_builtin_shown();  // the voice row's items say the models' state
}

void EditorApp::start_voice_check() {
    voice_busy_ = VoiceBusy::kChecking;
    voice_note_.clear();
    show_voice_state();
    const HWND window = hwnd_;
    const bool qwen = chosen_model(config_) == voice::VoiceModel::kQwen;
    std::thread([window, qwen] {
        auto* checked = new VoiceChecked{update::check_voice(qwen), qwen};
        if (!PostMessageW(window, kVoiceCheckedMessage, 0, reinterpret_cast<LPARAM>(checked))) delete checked;
    }).detach();
}

void EditorApp::start_voice_install() {
    voice_busy_ = VoiceBusy::kDownloading;
    voice_note_.clear();
    voice_done_mb_ = 0;
    voice_total_mb_ = 0;
    voice_cancel_ = std::make_shared<std::atomic<bool>>(false);
    show_voice_state();
    const HWND window = hwnd_;
    const auto cancel = voice_cancel_;
    const voice::VoiceModel model = chosen_model(config_);
    voice_installing_qwen_ = model == voice::VoiceModel::kQwen;
    // The version shown, not a new check (as start_translator_install).
    update::VoiceCheckResult shown;
    if (voice_remote_known_ && voice_remote_qwen_ == (model == voice::VoiceModel::kQwen)) {
        shown.status = update::Status::kOk;
        shown.manifest = voice_remote_;
    }
    std::thread([window, cancel, model, shown] {
        auto* done = new VoiceInstalled;
        const update::VoiceCheckResult checked =
            shown.status == update::Status::kOk ? shown : update::check_voice(model == voice::VoiceModel::kQwen);
        if (checked.status != update::Status::kOk) {
            done->status = checked.status;
        } else if (!checked.manifest.min_app.empty() &&
                   update::is_newer_release(checked.manifest.min_app, CXXIME_VERSION_STRING)) {
            done->status = update::Status::kInvalid;
            done->error = fill(tr("voice.needs_app"), {utf8_to_wstr(checked.manifest.min_app)});
        } else {
            *done = install(checked.manifest, cancel.get(), window, model);
        }
        if (!PostMessageW(window, kVoiceInstalledMessage, 0, reinterpret_cast<LPARAM>(done))) delete done;
    }).detach();
}

void EditorApp::start_voice_import() {
    update::OfflinePackage package;
    if (!pick_offline_package(hwnd_, update::PackageKind::kVoice, &package)) return;
    const update::VoiceManifest& manifest = package.voice;
    if (!manifest.min_app.empty() && update::is_newer_release(manifest.min_app, CXXIME_VERSION_STRING)) {
        MessageBoxW(hwnd_, fill(tr("voice.needs_app"), {utf8_to_wstr(manifest.min_app)}).c_str(), tr("window.title"),
                    MB_OK | MB_ICONINFORMATION);
        return;
    }
    // The package's model is the one shown (and installed).
    const voice::VoiceModel model =
        package.kind == update::PackageKind::kQwenVoice ? voice::VoiceModel::kQwen : voice::VoiceModel::kSenseVoice;
    voice_installing_qwen_ = model == voice::VoiceModel::kQwen;
    if (chosen_model(config_) != model) {
        voice_remote_known_ = false;
        show_voice_device();
    }
    voice::InstalledModel installed;
    const bool have = voice::find_installed(model, &installed);
    // The same version again: nothing to do (installing it would replace the folder the running model uses).
    if (have && installed.version == manifest.version) {
        MessageBoxW(hwnd_, fill(tr("offline.same"), {std::to_wstring(installed.version)}).c_str(), tr("window.title"),
                    MB_OK | MB_ICONINFORMATION);
        show_voice_state();
        return;
    }
    if (have && installed.version > manifest.version &&
        MessageBoxW(hwnd_,
                    fill(tr("offline.older"), {std::to_wstring(manifest.version), std::to_wstring(installed.version)})
                        .c_str(),
                    tr("window.title"), MB_OKCANCEL | MB_ICONQUESTION) != IDOK) {
        show_voice_state();
        return;
    }
    voice_busy_ = VoiceBusy::kDownloading;
    voice_importing_ = true;
    voice_note_.clear();
    voice_done_mb_ = 0;
    voice_total_mb_ = manifest.total_size() >> 20;
    voice_cancel_ = std::make_shared<std::atomic<bool>>(false);
    show_voice_state();
    const HWND window = hwnd_;
    const auto cancel = voice_cancel_;
    auto shared = std::make_shared<update::OfflinePackage>(std::move(package));
    std::thread([window, cancel, model, shared] {
        auto* done = new VoiceInstalled(install(shared->voice, cancel.get(), window, model, shared.get()));
        if (!PostMessageW(window, kVoiceInstalledMessage, 0, reinterpret_cast<LPARAM>(done))) delete done;
    }).detach();
}

void EditorApp::remove_voice() {
    if (MessageBoxW(hwnd_, tr("voice.remove_confirm"), tr("window.title"), MB_OKCANCEL | MB_ICONQUESTION) !=
        IDOK) {
        return;
    }
    std::error_code error;
    const voice::VoiceModel model = chosen_model(config_);
    fs::remove_all(model_install::voice_root(model), error);
    // Removed: the row no longer uses it.
    const char* value = model == voice::VoiceModel::kQwen ? models::kRowQwen : models::kRowSenseVoice;
    if (models_row(models::kVoiceRow) == value) models_set_row(models::kVoiceRow, models::kRowOff);
    models_remote_version(value, std::wstring());
    voice_remote_known_ = false;
    voice_cpu_ms_ = 0;
    voice_note_ = error ? tr("learning.translator_remove_later") : L"";
    show_voice_state();
    show_voice_device();
}

bool EditorApp::handle_voice_command(int control_id, int notification) {
    switch (control_id) {
    case kVoiceKeysLinkId:
        if (notification == BN_CLICKED) show_panel(kKeysPanel);
        return true;
    case kVoiceDeviceId:
        if (notification == CBN_SELCHANGE) {
            // A card not timed yet (with this driver and model) is timed now.
            const int index = combo_index(hVoiceDevice_);
            const nlohmann::json state = read_test_state();
            if (index > 0 && index <= static_cast<int>(voice_choices_.size()) &&
                !find_test(state, voice_choices_[index - 1], model_id())) {
                start_voice_test();
            } else {
                show_voice_device();
            }
        }
        return true;
    case kVoiceLanguageId:
    case kVoiceItnId:
        return true;
    case kVoiceActionId:
        if (notification != BN_CLICKED) return true;
        if (voice_busy_ == VoiceBusy::kDownloading) {
            if (voice_cancel_) voice_cancel_->store(true);
        } else if (voice_busy_ == VoiceBusy::kNone) {
            voice::InstalledModel installed;
            const bool have = voice::find_installed(chosen_model(config_), &installed);
            if (!have || (voice_remote_known_ && voice_remote_.version > installed.version)) {
                start_voice_install();
            } else {
                start_voice_check();
            }
        }
        return true;
    case kVoiceRemoveId:
        if (notification == BN_CLICKED && voice_busy_ == VoiceBusy::kNone) remove_voice();
        return true;
    case kVoiceImportId:
        if (notification == BN_CLICKED && voice_busy_ == VoiceBusy::kNone) start_voice_import();
        return true;
    default:
        return false;
    }
}

bool EditorApp::handle_voice_message(UINT message, WPARAM wparam, LPARAM lparam) {
    switch (message) {
    case kVoiceCheckedMessage: {
        std::unique_ptr<VoiceChecked> checked(reinterpret_cast<VoiceChecked*>(lparam));
        voice_busy_ = VoiceBusy::kNone;
        // Another model chosen meanwhile: this answer is not about it (and not installed for it).
        if (checked->qwen != (chosen_model(config_) == voice::VoiceModel::kQwen)) {
            show_voice_state();
            return true;
        }
        if (checked->result.status == update::Status::kOk) {
            voice_remote_ = checked->result.manifest;
            voice_remote_qwen_ = checked->qwen;
            voice_remote_known_ = true;
            models_remote_version(chosen_model(config_) == voice::VoiceModel::kQwen ? models::kRowQwen
                                                                                   : models::kRowSenseVoice,
                                  std::to_wstring(voice_remote_.version));
        } else {
            voice_note_ = checked->result.status == update::Status::kInvalid ? tr("learning.failed_invalid")
                                                                              : tr("learning.failed_network");
        }
        show_voice_state();
        return true;
    }
    case kVoiceProgressMessage:
        voice_done_mb_ = static_cast<std::uint64_t>(wparam);
        voice_total_mb_ = static_cast<std::uint64_t>(lparam);
        show_voice_state();
        return true;
    case kVoiceInstalledMessage: {
        std::unique_ptr<VoiceInstalled> done(reinterpret_cast<VoiceInstalled*>(lparam));
        voice_busy_ = VoiceBusy::kNone;
        const bool imported = voice_importing_;
        voice_importing_ = false;
        voice_cancel_.reset();
        voice_remote_known_ = false;
        if (done->status == update::Status::kOk) {
            voice_note_.clear();
            // Downloaded to be used: the row uses it (saved with the others) unless it uses something else.
            const char* value = voice_installing_qwen_ ? models::kRowQwen : models::kRowSenseVoice;
            models_remote_version(value, std::wstring());
            const std::string row = models_row(models::kVoiceRow);
            if (row == models::kRowOff || row == models::kRowQwen || row == models::kRowSenseVoice) {
                models_set_row(models::kVoiceRow, value);
            }
            // Another model: the cards are offered and timed again.
            const int index = combo_index(hVoiceDevice_);
            const std::string chosen = index > 0 && index <= static_cast<int>(voice_choices_.size())
                                           ? voice_choices_[index - 1].key
                                           : std::string();
            fill_voice_devices();
            int again = 0;
            for (std::size_t i = 0; i < voice_choices_.size(); ++i) {
                if (voice_choices_[i].key == chosen) again = static_cast<int>(i) + 1;
            }
            combo_set_index(hVoiceDevice_, again);
            voice_cpu_ms_ = 0;
            show_voice_state();
            start_voice_test();  // also shows that the model runs
            return true;
        } else {
            voice_note_ = !done->error.empty() ? done->error
                          : done->status == update::Status::kCancelled ? tr(imported ? "offline.cancelled" : "learning.cancelled")
                          : done->status == update::Status::kDisk      ? tr("voice.failed_disk")
                          : done->status == update::Status::kInvalid   ? tr(imported ? "offline.invalid_file" : "learning.failed_invalid")
                                                                        : tr("learning.failed_network");
        }
        show_voice_state();
        return true;
    }
    case kVoiceTestedMessage: {
        std::unique_ptr<VoiceTested> tested(reinterpret_cast<VoiceTested*>(lparam));
        voice_busy_ = VoiceBusy::kNone;
        show_voice_state();
        if (!tested->card) {
            voice_cpu_ms_ = tested->cpu_ms;
            if (tested->cpu_ms > 0) {
                show_voice_device();
            } else {
                show_voice_device_hint(tr("voice.model_failed"), true);
            }
            return true;
        }
        remember_test(*tested);
        if (tested->gpu_ms > 0) {  // it ran: the choice stays
            show_voice_device();
            return true;
        }
        // The model does not run on this card: back to the CPU, and the card is no longer offered.
        const auto it = std::find_if(voice_choices_.begin(), voice_choices_.end(),
                                     [&](const GpuAdapter& a) { return a.key == tested->adapter.key; });
        if (it != voice_choices_.end()) {
            SendMessageW(hVoiceDevice_, CB_DELETESTRING, static_cast<WPARAM>(it - voice_choices_.begin() + 1), 0);
            voice_choices_.erase(it);
        }
        combo_set_index(hVoiceDevice_, 0);
        show_voice_device();
        MessageBoxW(hwnd_, tr("voice.device_failed"), tr("window.title"), MB_OK | MB_ICONINFORMATION);
        return true;
    }
    default:
        return false;
    }
}

}  // namespace settings
}  // namespace cxxime
