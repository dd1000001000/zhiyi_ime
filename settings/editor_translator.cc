// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// The offline translation model under the Models page's translation row (docs/learning-mode.md; 2026-12-08:
// the row turns it on, "not used" is off): download, update and remove the translation model (update.h: the
// release tagged "translator"; translator_files.h: where it goes), and choose where it runs: a discrete
// graphics card Vulkan offers
// with about 1 GB of its own memory (list_translator_gpus, gpu_adapters.h;
// learning.translator_min_gpu_memory_mb), or the CPU, offered
// last. Turning it on or choosing another one first translates a word there, and a choice the
// model cannot run on is not kept; on a card, a few pages are then timed there and on the CPU.

#include "editor_app.h"

#include <tlhelp32.h>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>

#include <json.hpp>
#include <miniz.h>

#include <cxxime/data_path.h>
#include <cxxime/machine_translation.h>
#include <cxxime/translator_files.h>
#include <cxxime/version.h>

#include "editor_app_internal.h"
#include "i18n.h"
#include "models_choice.h"
#include "models_install.h"
#include "models_util.h"

namespace cxxime {
namespace settings {

namespace {

namespace fs = std::filesystem;

constexpr UINT kMtCheckedMessage = WM_APP + 80;    // lParam: MtChecked*
constexpr UINT kMtProgressMessage = WM_APP + 81;   // wParam: MB done, lParam: MB in all
constexpr UINT kMtInstalledMessage = WM_APP + 82;  // lParam: MtInstalled*
constexpr UINT kMtTestedMessage = WM_APP + 83;     // wParam: 1 when the card works

struct MtChecked {
    update::TranslatorCheckResult result;
};

struct MtInstalled {
    update::Status status = update::Status::kNetwork;
    std::wstring error;  // shown when not empty
};

struct MtTested {
    bool works = false;
    int device_ms = 0;  // median page on the chosen card; 0: not timed (the CPU was chosen)
    int cpu_ms = 0;     // the same pages on the CPU; 0: not timed or it failed
};

// A version as Settings shows it after "v": the manifest's name ("4-1026") when it has one.
std::wstring shown_version(std::uint32_t version, const std::string& name) {
    return name.empty() ? std::to_wstring(version) : utf8_to_wstr(name);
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

// Downloads `manifest`'s files, or copies them from an offline package (`package`), and installs them
// (models_install.h); the progress goes to the window.
MtInstalled install(const update::TranslatorManifest& manifest, const std::atomic<bool>* cancel,
                    HWND window, const update::OfflinePackage* package = nullptr) {
    MtInstalled result;
    result.status = model_install::install_translator(
        manifest, cancel,
        [window](std::uint64_t done_mb, std::uint64_t total_mb) {
            PostMessageW(window, kMtProgressMessage, static_cast<WPARAM>(done_mb), static_cast<LPARAM>(total_mb));
        },
        package);
    return result;
}

}  // namespace

int EditorApp::create_translator_controls(HWND panel, int x0, int y, int width) {
    const int right = x0 + width;
    // The built-in model: its state, download / update / remove, an offline package.
    hTranslatorStatus_ = CreateWindowExW(0, L"STATIC", L"", WS_CHILD | WS_VISIBLE | SS_LEFT | SS_ENDELLIPSIS,
                                         x0, y + S(5), (std::max)(S(120), width - S(216)), S(kFontPt + 8), panel,
                                         nullptr, GetModuleHandle(nullptr), nullptr);
    SendMessageW(hTranslatorStatus_, WM_SETFONT, reinterpret_cast<WPARAM>(get_font()), TRUE);
    hTranslatorAction_ = make_button(kTranslatorActionId, L"", right - S(206), y, S(120), panel);
    hTranslatorRemove_ = make_button(kTranslatorRemoveId, tr("learning.remove"), right - S(78), y, S(78), panel);
    y += kRowH;
    // Without GitHub: the offline package, downloaded elsewhere (issue #52).
    make_web_link(kOfflinePackagesLinkId, tr("offline.link"), x0, y + S(4), S(260), panel);
    hTranslatorImport_ = make_button(kTranslatorImportId, tr("offline.import"), right - S(206), y, S(206), panel);
    y += kRowH;
    // How it runs (2026-12-08: the inference options under the row).
    const int labels = label_width({"learning.translator_device"});
    const int device_x = make_aligned_label(tr("learning.translator_device"), x0, labels, y, panel);
    hTranslatorDevice_ = make_combo(kTranslatorDeviceId, device_x, y, (std::min)(S(420), right - device_x), panel);
    fill_translator_devices();
    y += kRowH;
    hTranslatorHint_ = make_hint(tr("learning.translator_hint"), x0, y - S(4), width, panel, 2);
    y += S(2 * (kFontPt + 6) + 4);
    show_translator_state();
    return y;
}

// The cards are asked from Vulkan (about 0.15 s) only once the model is here: before, the box
// is disabled and lists the CPU alone.
void EditorApp::fill_translator_devices() {
    mt_choices_ = mt::find_installed(nullptr)
                      ? cached_translator_gpus(static_cast<std::uint64_t>(config_.mt_min_gpu_memory_mb))
                      : std::vector<GpuAdapter>{};
    const size_t cards = mt_choices_.size();
    GpuAdapter cpu;
    cpu.name = cached_cpu_info().name;
    cpu.key = mt::kCpuDevice;
    mt_choices_.push_back(cpu);
    SendMessageW(hTranslatorDevice_, CB_RESETCONTENT, 0, 0);
    for (size_t i = 0; i < mt_choices_.size(); ++i) {
        std::wstring label = i == cards ? L"CPU" : cards > 1 ? L"GPU " + std::to_wstring(i + 1) : L"GPU";
        if (!mt_choices_[i].name.empty()) label += L"（" + utf8_to_wstr(mt_choices_[i].name) + L"）";
        combo_add(hTranslatorDevice_, label.c_str());
    }
}

void EditorApp::populate_translator() {
    if (!hTranslatorDevice_) return;
    int index = 0;
    for (size_t i = 0; i < mt_choices_.size(); ++i) {
        if (mt_choices_[i].key == config_.mt_device) index = static_cast<int>(i);
    }
    combo_set_index(hTranslatorDevice_, index);
    show_translator_state();
}

// learning.translator itself is the Models page's translation row (models_read_controls); only the device here.
void EditorApp::read_translator(Config& config) {
    if (!hTranslatorDevice_) return;
    const int index = combo_index(hTranslatorDevice_);
    if (index >= 0 && index < static_cast<int>(mt_choices_.size())) {
        config.mt_device = mt_choices_[static_cast<size_t>(index)].key;
    }
}

void EditorApp::show_translator_state() {
    if (!hTranslatorStatus_) return;
    mt::InstalledModel installed;
    const bool have = mt::find_installed(&installed);
    std::wstring status;
    const wchar_t* action = nullptr;
    switch (mt_busy_) {
    case MtBusy::kChecking:
        status = tr("learning.checking");
        break;
    case MtBusy::kDownloading:
        status = offline_progress_text(mt_importing_, mt_done_mb_, mt_total_mb_);
        action = tr("learning.cancel");
        break;
    case MtBusy::kTesting:
        status = tr("learning.translator_testing");
        break;
    case MtBusy::kNone:
        if (!have) {
            status = tr("learning.translator_missing");
            action = tr("learning.download");
        } else {
            status = fill(tr("learning.translator_installed"), {shown_version(installed.version, installed.name)});
            if (mt_remote_known_ && mt_remote_.version > installed.version) {
                status += L" · " + fill(tr("learning.has_update"), {shown_version(mt_remote_.version, mt_remote_.name)});
                action = tr("learning.update_to");
            } else {
                if (mt_remote_known_) status += L" · " + std::wstring(tr("learning.latest"));
                action = tr("learning.check");
            }
        }
        break;
    }
    if (!mt_note_.empty() && mt_busy_ == MtBusy::kNone) status += L" · " + mt_note_;
    SetWindowTextW(hTranslatorStatus_, status.c_str());
    std::wstring label = action ? action : L"";
    if (mt_busy_ == MtBusy::kNone && have && mt_remote_known_ && mt_remote_.version > installed.version) {
        label = fill(tr("learning.update_to"), {shown_version(mt_remote_.version, mt_remote_.name)});
    }
    SetWindowTextW(hTranslatorAction_, label.c_str());
    ShowWindow(hTranslatorAction_, action ? SW_SHOW : SW_HIDE);
    EnableWindow(hTranslatorAction_, mt_busy_ != MtBusy::kTesting && mt_busy_ != MtBusy::kChecking);
    ShowWindow(hTranslatorRemove_, have && mt_busy_ == MtBusy::kNone ? SW_SHOW : SW_HIDE);
    EnableWindow(hTranslatorImport_, mt_busy_ == MtBusy::kNone);
    // The device only while the row uses the built-in model.
    const std::string row = models_row(models::kTranslateRow);
    EnableWindow(hTranslatorDevice_, have && mt_busy_ == MtBusy::kNone && row == models::kRowTranslator);
    // F3 11.3: a translation plugin replaces the offline model: its controls are grayed and the hint says who
    // translates.
    const std::wstring provided = models_provides_text(config_, models::kTranslateRow);
    if (!provided.empty()) {
        for (HWND control : {hTranslatorDevice_, hTranslatorAction_, hTranslatorRemove_, hTranslatorImport_}) {
            EnableWindow(control, FALSE);
        }
    }
    if (hTranslatorHint_) SetWindowTextW(hTranslatorHint_, provided.empty() ? tr("learning.translator_hint") : provided.c_str());
    models_builtin_shown();  // the translation row's item says the model's state
}

void EditorApp::start_translator_check() {
    mt_busy_ = MtBusy::kChecking;
    mt_note_.clear();
    show_translator_state();
    const HWND window = hwnd_;
    std::thread([window] {
        auto* checked = new MtChecked{update::check_translator()};
        if (!PostMessageW(window, kMtCheckedMessage, 0, reinterpret_cast<LPARAM>(checked))) delete checked;
    }).detach();
}

void EditorApp::start_translator_install() {
    mt_busy_ = MtBusy::kDownloading;
    mt_note_.clear();
    mt_done_mb_ = 0;
    mt_total_mb_ = 0;
    mt_cancel_ = std::make_shared<std::atomic<bool>>(false);
    show_translator_state();
    const HWND window = hwnd_;
    const auto cancel = mt_cancel_;
    // The version shown (a check found it), not a new check: another source may win that one
    // (update.h) and offer another (older) version.
    update::TranslatorCheckResult shown;
    if (mt_remote_known_) {
        shown.status = update::Status::kOk;
        shown.manifest = mt_remote_;
    }
    std::thread([window, cancel, shown] {
        auto* done = new MtInstalled;
        const update::TranslatorCheckResult checked =
            shown.status == update::Status::kOk ? shown : update::check_translator();
        if (checked.status != update::Status::kOk) {
            done->status = checked.status;
        } else if (!checked.manifest.min_app.empty() &&
                   update::is_newer_release(checked.manifest.min_app, CXXIME_VERSION_STRING)) {
            done->status = update::Status::kInvalid;
            done->error = fill(tr("learning.translator_needs_app"), {utf8_to_wstr(checked.manifest.min_app)});
        } else {
            *done = install(checked.manifest, cancel.get(), window);
        }
        if (!PostMessageW(window, kMtInstalledMessage, 0, reinterpret_cast<LPARAM>(done))) delete done;
    }).detach();
}

void EditorApp::start_translator_import() {
    update::OfflinePackage package;
    if (!pick_offline_package(hwnd_, update::PackageKind::kTranslator, &package)) return;
    const update::TranslatorManifest& manifest = package.translator;
    if (!manifest.min_app.empty() && update::is_newer_release(manifest.min_app, CXXIME_VERSION_STRING)) {
        MessageBoxW(hwnd_, fill(tr("learning.translator_needs_app"), {utf8_to_wstr(manifest.min_app)}).c_str(),
                    tr("window.title"), MB_OK | MB_ICONINFORMATION);
        return;
    }
    mt::InstalledModel installed;
    const bool have = mt::find_installed(&installed);
    // The same version again: nothing to do (installing it would replace the folder the running model uses).
    if (have && installed.version == manifest.version) {
        MessageBoxW(hwnd_, fill(tr("offline.same"), {shown_version(installed.version, installed.name)}).c_str(),
                    tr("window.title"), MB_OK | MB_ICONINFORMATION);
        return;
    }
    if (have && installed.version > manifest.version &&
        MessageBoxW(hwnd_,
                    fill(tr("offline.older"), {shown_version(manifest.version, manifest.name),
                                               shown_version(installed.version, installed.name)})
                        .c_str(),
                    tr("window.title"), MB_OKCANCEL | MB_ICONQUESTION) != IDOK) {
        return;
    }
    mt_busy_ = MtBusy::kDownloading;
    mt_importing_ = true;
    mt_note_.clear();
    mt_done_mb_ = 0;
    mt_total_mb_ = (manifest.model.size + manifest.runtime.size) >> 20;
    mt_cancel_ = std::make_shared<std::atomic<bool>>(false);
    show_translator_state();
    const HWND window = hwnd_;
    const auto cancel = mt_cancel_;
    auto shared = std::make_shared<update::OfflinePackage>(std::move(package));
    std::thread([window, cancel, shared] {
        auto* done = new MtInstalled(install(shared->translator, cancel.get(), window, shared.get()));
        if (!PostMessageW(window, kMtInstalledMessage, 0, reinterpret_cast<LPARAM>(done))) delete done;
    }).detach();
}

void EditorApp::remove_translator() {
    if (MessageBoxW(hwnd_, tr("learning.translator_remove_confirm"), tr("window.title"),
                    MB_OKCANCEL | MB_ICONQUESTION) != IDOK) {
        return;
    }
    const fs::path root = model_install::translator_root();
    model_install::end_model_servers(root);
    std::error_code error;
    fs::remove_all(root, error);
    // Removed: the row no longer uses it.
    if (models_row(models::kTranslateRow) == models::kRowTranslator) models_set_row(models::kTranslateRow, models::kRowOff);
    mt_remote_known_ = false;
    models_remote_version(models::kRowTranslator, std::wstring());
    mt_note_ = error ? tr("learning.translator_remove_later") : L"";
    show_translator_state();
}

void EditorApp::start_translator_test() {
    const int index = combo_index(hTranslatorDevice_);
    mt::InstalledModel installed;
    if (index < 0 || index >= static_cast<int>(mt_choices_.size()) || !mt::find_installed(&installed)) return;
    mt_busy_ = MtBusy::kTesting;
    show_translator_state();
    if (hTranslatorHint_) SetWindowTextW(hTranslatorHint_, tr("learning.translator_hint"));
    const HWND window = hwnd_;
    const std::string key = mt_choices_[static_cast<size_t>(index)].key;
    std::thread([window, installed, key] {
        auto tested = std::make_unique<MtTested>();
        {
            mt::LlamaServer server;
            std::string error;
            tested->works = server.start(installed, key, &error);
            if (tested->works) {
                const auto out = server.translate({{"en", "\xE4\xBD\xA0\xE5\xA5\xBD"}}, {});  // 你好
                tested->works = !out.empty() && !out[0].text.empty();
            }
            // An old card may run the model slower than the processor: time both.
            if (tested->works && key != mt::kCpuDevice) tested->device_ms = model_install::time_translator_pages(server);
        }
        if (tested->device_ms > 0) {
            mt::LlamaServer cpu;
            std::string error;
            if (cpu.start(installed, mt::kCpuDevice, &error)) tested->cpu_ms = model_install::time_translator_pages(cpu);
        }
        PostMessageW(window, kMtTestedMessage, 0, reinterpret_cast<LPARAM>(tested.release()));
    }).detach();
}

bool EditorApp::handle_translator_command(int control_id, int notification) {
    switch (control_id) {
    case kTranslatorDeviceId:
        if (notification == CBN_SELCHANGE && models_row(models::kTranslateRow) == models::kRowTranslator) {
            start_translator_test();
        }
        return true;
    case kTranslatorActionId:
        if (notification != BN_CLICKED) return true;
        if (mt_busy_ == MtBusy::kDownloading) {
            if (mt_cancel_) mt_cancel_->store(true);
        } else if (mt_busy_ == MtBusy::kNone) {
            mt::InstalledModel installed;
            const bool have = mt::find_installed(&installed);
            if (!have || (mt_remote_known_ && mt_remote_.version > installed.version)) {
                start_translator_install();
            } else {
                start_translator_check();
            }
        }
        return true;
    case kTranslatorRemoveId:
        if (notification == BN_CLICKED && mt_busy_ == MtBusy::kNone) remove_translator();
        return true;
    case kTranslatorImportId:
        if (notification == BN_CLICKED && mt_busy_ == MtBusy::kNone) start_translator_import();
        return true;
    default:
        return false;
    }
}

bool EditorApp::handle_translator_message(UINT message, WPARAM wparam, LPARAM lparam) {
    switch (message) {
    case kMtCheckedMessage: {
        std::unique_ptr<MtChecked> checked(reinterpret_cast<MtChecked*>(lparam));
        mt_busy_ = MtBusy::kNone;
        if (checked->result.status == update::Status::kOk) {
            mt_remote_ = checked->result.manifest;
            mt_remote_known_ = true;
            models_remote_version(models::kRowTranslator, shown_version(mt_remote_.version, mt_remote_.name));
        } else {
            mt_note_ = checked->result.status == update::Status::kInvalid ? tr("learning.failed_invalid")
                                                                           : tr("learning.failed_network");
        }
        show_translator_state();
        return true;
    }
    case kMtProgressMessage:
        mt_done_mb_ = static_cast<std::uint64_t>(wparam);
        mt_total_mb_ = static_cast<std::uint64_t>(lparam);
        show_translator_state();
        return true;
    case kMtInstalledMessage: {
        std::unique_ptr<MtInstalled> done(reinterpret_cast<MtInstalled*>(lparam));
        mt_busy_ = MtBusy::kNone;
        const bool imported = mt_importing_;
        mt_importing_ = false;
        mt_cancel_.reset();
        mt_remote_known_ = false;
        if (done->status == update::Status::kOk) {
            mt_note_.clear();
            show_translator_state();
            fill_translator_devices();  // the cards, now that the model is here
            populate_translator();
            models_remote_version(models::kRowTranslator, std::wstring());
            // Downloaded to be used: the row uses it (unless a plugin was chosen meanwhile), after a test where
            // it runs.
            const std::string row = models_row(models::kTranslateRow);
            if (row == models::kRowOff || row == models::kRowTranslator) {  // the latter: now it is there
                models_set_row(models::kTranslateRow, models::kRowTranslator);
            }
            if (models_row(models::kTranslateRow) == models::kRowTranslator) start_translator_test();
        } else {
            mt_note_ = !done->error.empty() ? done->error
                       : done->status == update::Status::kCancelled ? tr(imported ? "offline.cancelled" : "learning.cancelled")
                       : done->status == update::Status::kDisk      ? tr("learning.failed_disk")
                       : done->status == update::Status::kInvalid   ? tr(imported ? "offline.invalid_file" : "learning.failed_invalid")
                                                                     : tr("learning.failed_network");
            show_translator_state();
        }
        return true;
    }
    case kMtTestedMessage: {
        std::unique_ptr<MtTested> tested(reinterpret_cast<MtTested*>(lparam));
        mt_busy_ = MtBusy::kNone;
        if (!tested->works) {
            if (models_row(models::kTranslateRow) == models::kRowTranslator) {
                models_set_row(models::kTranslateRow, models::kRowOff);
            }
            show_translator_state();
            MessageBoxW(hwnd_, tr("learning.translator_card_failed"), tr("window.title"),
                        MB_OK | MB_ICONINFORMATION);
            return true;
        }
        show_translator_state();
        if (hTranslatorHint_ && tested->device_ms > 0 && tested->cpu_ms > 0) {
            const bool slower = tested->device_ms > tested->cpu_ms;
            SetWindowTextW(hTranslatorHint_,
                           fill(tr(slower ? "learning.translator_slower" : "learning.translator_speed"),
                                {std::to_wstring(tested->device_ms), std::to_wstring(tested->cpu_ms)})
                               .c_str());
        }
        return true;
    }
    default:
        return false;
    }
}

}  // namespace settings
}  // namespace cxxime
