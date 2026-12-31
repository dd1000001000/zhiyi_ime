// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#include "server_app.h"

#include <algorithm>
#include <cstring>
#include <memory>
#include <optional>
#include <vector>

#include <cxxime/candidate.h>
#include <cxxime/candidate_glass.h>
#include <cxxime/context_wire.h>
#include <cxxime/experience_log.h>
#include <cxxime/profile_stats.h>
#include <cxxime/data_path.h>
#include <cxxime/dictionary_manifest.h>
#include <cxxime/ime_menu.h>
#include <cxxime/ipc_protocol.h>
#include <cxxime/legacy_shortcut.h>
#include <cxxime/logging.h>
#include <cxxime/popup_wire.h>
#include <cxxime/problem_log.h>
#include <cxxime/settings_launcher.h>
#include <cxxime/skin_draw.h>
#include <cxxime/view_wire.h>
#include <cxxime/ui_protocol.h>

#include "ipc_response_builder.h"
#include "lexicon_control_handler.h"
#include "glossary_packs.h"
#include "machine_translator.h"
#include "memory_store.h"
#include "memory_worker.h"
#include "plugin_trouble.h"
#include "uni_queue.h"
#include "user_backup_service.h"
#include "word_list_service.h"

namespace {

constexpr UINT kPrepareConfigMessage = WM_APP + 1;
constexpr UINT kCommitConfigMessage = WM_APP + 2;
constexpr UINT kCancelConfigMessage = WM_APP + 3;

std::optional<cxxime::SettingsPanel> settings_panel_for_ui_command(
    const cxxime::UiCommand& command) {
    if (command.type == cxxime::UiCommandType::kOpenDictionary) {
        return cxxime::SettingsPanel::kDictionary;
    }
    return std::nullopt;
}

cxxime::settings::models_page::ModelFacts installed_models() {
    namespace models_page = cxxime::settings::models_page;
    models_page::ModelFacts facts;
    facts.translator = models_page::installed_translator();
    facts.voice[0] = models_page::installed_voice_model(false);
    facts.voice[1] = models_page::installed_voice_model(true);
    facts.voice_tests = models_page::read_card_tests(models_page::kVoiceCards);
    facts.translator_tests = models_page::read_card_tests(models_page::kTranslatorCards);
    facts.voice_model_id = models_page::voice_model_id();
    facts.translator_model_id = models_page::translator_model_id();
    return facts;
}

// 高级选词 and 高级联想 ask 高级模型 through the queue all its functions share.
ScoreModel queue_model() {
    ScoreModel model;
    model.ready = [] { return UniQueue::instance().ready(); };
    model.can = [](const cxxime::Config& config, cxxime::uni::Lora lora) {
        cxxime::uni::InstalledModel installed;
        return cxxime::uni::find_installed(config.uni.large_model(), &installed) ? installed.can(lora) : std::vector<std::string>();
    };
    model.score = [](const cxxime::Config& config, cxxime::uni::Lora lora, cxxime::uni::Prompt prompt,
                     std::vector<std::string> candidates, int timeout_ms,
                     std::function<void(cxxime::uni::Scores)> done) {
        UniQueue::Options options;
        return uni_options(config, &options) &&
               UniQueue::instance().score(options, UniQueue::Priority::kTyping, lora, std::move(prompt),
                                          std::move(candidates), timeout_ms, std::move(done)) != 0;
    };
    model.read_ahead = [](const cxxime::Config& config, cxxime::uni::Lora lora, const cxxime::uni::Prompt& prompt, int timeout_ms) {
        UniQueue::Options options;
        if (uni_options(config, &options)) UniQueue::instance().read_ahead(options, lora, prompt, timeout_ms);
    };
    return model;
}

std::wstring utf8_to_wide(const std::string& text) {
    if (text.empty()) {
        return {};
    }
    const int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(),
                                           static_cast<int>(text.size()), nullptr, 0);
    if (length <= 0) {
        return {};
    }
    std::wstring result(length, L'\0');
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(),
                            static_cast<int>(text.size()), &result[0], length) != length) {
        return {};
    }
    return result;
}

const wchar_t* config_failure_message(ConfigStoreFailure failure) {
    switch (failure) {
    case ConfigStoreFailure::kBaseConfig:
        return L"默认配置加载失败。";
    case ConfigStoreFailure::kUserConfig:
        return L"用户配置加载失败。";
    case ConfigStoreFailure::kThemes:
        return L"主题配置加载失败。请检查 themes.json 的格式和主题内容。";
    case ConfigStoreFailure::kNone:
    default:
        return L"配置加载失败。";
    }
}

// Decodes the skin's images while the configuration is built, before a window shows them, so
// no key waits for that. The marker stays behind when decoding takes the process down
// (skin_loader.h reads it at the next start).
bool prepare_skin(const cxxime::SkinPackage& package, std::string* failed) {
    try {
        return cxxime::prepare_skin_images(
            package, cxxime::local_data_path(cxxime::kSkinLoadingMarkerName), failed);
    } catch (const std::exception& e) {
        cxxime::log_problem("skin", std::string("cannot prepare the skin images: ") + e.what());
        if (failed) *failed = e.what();
        return false;
    }
}

bool response_copy_field(char* dst, size_t dst_size, const std::string& src) {
    if (!dst || dst_size == 0 || src.size() >= dst_size) {
        return false;
    }
    memcpy(dst, src.c_str(), src.size() + 1);
    return true;
}

} // namespace

CorrectionModel correction_model(SessionManager& sessions, const std::unique_ptr<OwnModel>& own,
                                 const std::unique_ptr<cxxime::plugin::Host>& host) {
    CorrectionModel model = CorrectionModel::of_server();
    model.own_ready = [&own](const cxxime::Config& config) { return own->ready(config, cxxime::AdvancedFunction::kCorrect); };
    model.write_own = [&own](const cxxime::Config& config, const cxxime::uni::Prompt& prompt,
                             std::function<void(cxxime::uni::Written)> done) { return own->correct(config, prompt, std::move(done)); };
    model.own_trouble = [&host](const cxxime::Config& config) {
        return cxxime::plugin::trouble_text(host.get(), cxxime::plugin::Capability::kCorrect, config);
    };
    model.cancel = [&own, built_in = model.cancel](UniQueue::Ticket ticket) {
        if (OwnModel::is_own(ticket)) own->cancel(ticket);
        else built_in(ticket);
    };
    model.add_notes = [&sessions](const std::string& piece, cxxime::uni::Prompt* prompt) {
        sessions.add_notes_for_text(piece, prompt);
    };
    model.add_words = [&sessions](const std::string& piece, cxxime::uni::Prompt* prompt) {
        sessions.add_words_for_text(piece, prompt);
    };
    return model;
}

bool ServerApp::initialize(const std::string& dict_path, const std::string& config_path,
                           const std::wstring& pipe_suffix) {
    std::string resolved_dict = dict_path.empty() ? cxxime::data_path("pinyin.dict.bin") : dict_path;
    std::string cfg = config_path.empty() ? cxxime::data_path("default.json") : config_path;
    std::string user_config = cxxime::user_data_path("default.json");
    std::string themes = cxxime::data_path("themes.json");
    config_path_ = cfg;

    CXXIME_LOG(L"Dictionary path: %S", resolved_dict.c_str());
    CXXIME_LOG(L"Config path: %S", config_path_.c_str());

    std::shared_ptr<const cxxime::Config> initial_config;
    unsigned long config_error = ERROR_SUCCESS;
    ConfigStoreFailure config_failure = ConfigStoreFailure::kNone;
    config_store_.set_skin_image_check(&prepare_skin);
    config_store_.set_skin_light_mode(&cxxime::system_apps_use_light_theme);
    if (!config_store_.initialize(config_path_, user_config, themes, &initial_config, &config_error,
                                  &config_failure)) {
        CXXIME_LOG(L"ServerApp: configuration initialization failed source=%d error=%lu",
                   static_cast<int>(config_failure), config_error);
        std::wstring msg = config_failure_message(config_failure);
        msg += L"\n\n默认配置: ";
        msg += utf8_to_wide(config_path_);
        msg += L"\n用户配置: ";
        msg += utf8_to_wide(user_config);
        msg += L"\n主题文件: ";
        msg += utf8_to_wide(themes);
        msg += L"\n错误代码: ";
        msg += std::to_wstring(config_error);
        MessageBoxW(nullptr, msg.c_str(), L"Zhiyi IME Server", MB_OK | MB_ICONERROR);
        return false;
    }
    // Issue #78: the Profile page's counts, read once; only this process writes the file.
    // Settings first: load() trims by keep_days and keeps latency buckets only for the same bounds.
    cxxime::ProfileStats::instance().configure(*initial_config);
    cxxime::ProfileStats::instance().load(cxxime::user_data_path("profile_stats.json"));
    MemoryStore::instance().configure(*initial_config);  // settings first here too: load() applies the limits
    MemoryStore::instance().load(cxxime::user_data_path("notes.json"));
    // A first installation can finish while the server is starting. Sample
    // before opening any dictionaries, then enable callbacks once IPC is up.
    const auto manifest_path = cxxime::dictionary_manifest_path_for_dict(resolved_dict);
    auto dictionary_paths = cxxime::check_hant_pack(manifest_path);
    dictionary_paths.push_back(manifest_path);
    dictionary_monitor_.prepare(dictionary_paths);
    if (!session_mgr_.initialize(resolved_dict, initial_config)) {
        CXXIME_LOG(L"%s", L"ServerApp: input engine initialization failed");
        std::wstring msg = L"输入引擎初始化失败。\n\n";
        msg += L"Dict: ";
        msg += utf8_to_wide(resolved_dict);
        msg += L"\nConfig: ";
        msg += utf8_to_wide(config_path_);
        msg += L"\nData dir: ";
        std::string dd = cxxime::data_dir();
        msg += utf8_to_wide(dd);
        msg += L"\nUser data dir: ";
        std::string udd = cxxime::user_data_dir();
        msg += utf8_to_wide(udd);
        MessageBoxW(nullptr, msg.c_str(), L"Zhiyi IME Server", MB_OK | MB_ICONERROR);
        return false;
    }
    // User model plugins: nothing runs unless one is enabled and chosen.
    plugin_host_ = std::make_unique<cxxime::plugin::Host>(cxxime::plugin::HostOptions::for_user());
    plugin_host_->set_context_caps(initial_config->context, initial_config->uni.own_model);  // F4: before the settings, for the first request
    plugin_host_->configure(initial_config->plugins);
    own_model_ = std::make_unique<OwnModel>(*plugin_host_);
    session_mgr_.set_plugin_host(plugin_host_.get());
    session_mgr_.set_own_model(own_model_.get());  // 混输
    MemoryWorker::instance().set_own_model(own_model_.get());
    session_mgr_.set_score_model(queue_model(), initial_config);  // 高级选词, 高级联想
    MachineTranslator::instance().set_plugin_host(plugin_host_.get());  // F3: a translate plugin

    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = GetModuleHandle(nullptr);
    wc.lpszClassName = L"ZhiyiIMEServerClass";
    RegisterClassExW(&wc);

    // A hidden top-level window receives session shutdown broadcasts; HWND_MESSAGE does not.
    hwnd_ = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"ZhiyiIMEServerClass",
                            L"Zhiyi IME Server", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr,
                            GetModuleHandle(nullptr), this);
    if (!hwnd_)
        return false;

    SetWindowLongPtrW(hwnd_, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
    if (!input_method_hotkey_.initialize(hwnd_, initial_config->activate_ime_shortcut)) {
        CXXIME_LOG(L"%s", L"activate_ime_hotkey event=initialize result=0");
    }

    const HWND config_window = hwnd_;
    if (!config_writer_.start(
            &config_store_,
            [this, config_window](const std::shared_ptr<const cxxime::Config>& config) {
                if (!session_mgr_.apply_config(config)) {
                    SendMessageW(config_window, kCancelConfigMessage, 0, 0);
                    CXXIME_LOG(L"%s", L"ServerApp: prepared config commit failed");
                    return;
                }
                SendMessageW(config_window, kCommitConfigMessage, 0, 0);
                if (!config->skin_package) cxxime::release_skin_images();
                ui_presentation_controller_.update_config(config);
                voice_.update_config(config);
                popup_host_.update_config(*config);
                correction_.update_config(config);
                aux_codes_.update_config(aux_schemes_in_use(*config));
                // New plugin settings: a composition kept across the change asks the newly chosen
                // plugin now (its candidates are refreshed), not at the next key. Unchanged plugin
                // settings (most commits) refresh nothing.
                plugin_host_->set_context_caps(config->context, config->uni.own_model);  // F4: no reconfiguration for a number
                if (plugin_host_->configure(config->plugins)) session_mgr_.plugins_reconfigured();
                skin_files_.update_config(config);
                control_server_.publish_snapshot(config->to_runtime_json());
            },
            [this, config_window](const std::shared_ptr<const cxxime::Config>& config,
                                  unsigned long* error_code) {
                if (!session_mgr_.prepare_config(config, error_code)) {
                    return false;
                }
                if (SendMessageW(config_window, kPrepareConfigMessage,
                                 reinterpret_cast<WPARAM>(error_code),
                                 reinterpret_cast<LPARAM>(config.get())) != 0) {
                    return true;
                }
                session_mgr_.cancel_prepared_config();
                return false;
            },
            [this, config_window]() {
                session_mgr_.cancel_prepared_config();
                SendMessageW(config_window, kCancelConfigMessage, 0, 0);
            })) {
        MessageBoxW(nullptr, L"Failed to start config writer.", L"Zhiyi IME Server",
                    MB_OK | MB_ICONERROR);
        return false;
    }

    McpService::Environment mcp;
    mcp.default_config = config_path_;
    mcp.history_file = cxxime::user_data_path("ai_changes.json");
    mcp.schemes_folder = cxxime::user_data_path("schemes");
    const cxxime::plugin::HostOptions plugins = cxxime::plugin::HostOptions::for_user();
    mcp.plugins_folder = plugins.plugins_dir;
    mcp.plugin_consents = plugins.consent_path;
    mcp.skins = cxxime::default_skin_roots();
    mcp.models = &installed_models;
    mcp.voice_cards = &cxxime::list_gpu_adapters;
    mcp.translator_cards = &cxxime::list_translator_gpus;
    mcp.remember_used_card = &cxxime::settings::models_page::remember_used_card;
    mcp.glossary_installed = [](const std::string& source, const std::string& target) {
        return cxxime::settings::installed_pack(source, target).installed;
    };
    mcp.typing_language = [this]() { return session_mgr_.typing_language(); };
    mcp.windows_light = &cxxime::system_apps_use_light_theme;
    mcp.settings_changed = &cxxime::notify_settings_input_state;
    mcp.now = &std::chrono::steady_clock::now;
    mcp_ = std::make_unique<McpService>(&config_writer_, std::move(mcp));

    skin_files_.update_config(initial_config);
    std::string initial_config_json = initial_config->to_runtime_json();
    if (initial_config_json.empty() ||
        !control_server_.start(
            initial_config_json,
            [this](cxxime::UserConfigMutationKind kind, const std::string& payload,
                   std::string* config_json, unsigned long* error_code) {
                return config_writer_.submit(kind, payload, config_json, error_code);
            },
            [this](cxxime::ControlMessageType request_type, const std::string& payload,
                   cxxime::ControlMessageType* response_type,
                   std::string* response_payload) {
                if (!response_type) {
                    return false;
                }
                if (request_type == cxxime::ControlMessageType::kClearAppLanguages) {
                    if (!payload.empty() || !response_payload) return false;
                    const bool ok = session_mgr_.clear_app_languages();
                    *response_type = cxxime::ControlMessageType::kMutationResult;
                    const cxxime::ControlMutationResult result{ok ? 1u : 0u, ok ? 0u : ERROR_WRITE_FAULT};
                    response_payload->assign(reinterpret_cast<const char*>(&result), sizeof(result));
                    return true;
                }
                if (request_type == cxxime::ControlMessageType::kLexiconRequest) {
                    *response_type = cxxime::ControlMessageType::kLexiconResult;
                    return handle_lexicon_control_request(
                        session_mgr_, payload, response_payload);
                }
                if (request_type == cxxime::ControlMessageType::kUserBackupRequest) {
                    *response_type = cxxime::ControlMessageType::kUserBackupResult;
                    UserBackupService backup(
                        &session_mgr_, &config_writer_,
                        {[this](std::string* contents) { return mcp_->backup_changes(contents); },
                         [this](const std::string& contents, bool* changed) {
                             return mcp_->merge_changes(contents, changed);
                         }});
                    return backup.handle_request(payload, response_payload);
                }
                if (request_type == cxxime::ControlMessageType::kWordListRequest) {
                    *response_type = cxxime::ControlMessageType::kWordListResult;
                    WordListService word_lists(&session_mgr_);
                    return word_lists.handle_request(payload, response_payload);
                }
                if (request_type == cxxime::ControlMessageType::kMcpRequest) {
                    *response_type = cxxime::ControlMessageType::kMcpResult;
                    return mcp_->handle_request(payload, response_payload);
                }
                if (request_type == cxxime::ControlMessageType::kMemoryRequest) {
                    *response_type = cxxime::ControlMessageType::kMemoryResult;
                    return MemoryStore::instance().handle_request(payload, response_payload);
                }
                if (request_type == cxxime::ControlMessageType::kSkinRequest) {
                    *response_type = cxxime::ControlMessageType::kSkinPart;
                    return skin_files_.handle_request(payload, response_payload);
                }
                return false;
            },
            cxxime::CONTROL_PIPE_BASE_NAME + pipe_suffix)) {
        config_writer_.stop();
        MessageBoxW(nullptr, L"Failed to start config control server.",
                    L"Zhiyi IME Server", MB_OK | MB_ICONERROR);
        return false;
    }

    session_mgr_.set_config_patch_handler([this](const std::string& merge_patch_json) {
        if (!config_writer_.enqueue_patch(merge_patch_json)) {
            CXXIME_LOG(L"%s", L"config_write event=enqueue_internal result=0");
        }
    });
    // Issue #62: an open settings window follows a switched language or method. Once the method's
    // patch is written, the language is saved too (not at the next timer; off the key path) and
    // the window told.
    session_mgr_.set_input_switch_handler([this]() {
        if (!cxxime::settings_window_open()) return;
        config_writer_.run_after_writes([this]() {
            if (!session_mgr_.save_input_state()) {
                CXXIME_LOG(L"%s", L"input_state save failed");
            }
            cxxime::notify_settings_input_state();
        });
    });
    session_mgr_.drop_legacy_initial_state();

    // Voice input (voice_service.h): recording and the model run on threads of their own.
    VoiceService::Sessions voice_sessions;
    voice_sessions.set_capture = [this](uint32_t id, bool capturing) {
        return session_mgr_.set_voice_capture(id, capturing);
    };
    voice_sessions.capabilities = [this](uint32_t id) { return session_mgr_.client_capabilities(id); };
    voice_sessions.external_allowed = [this](uint32_t id) { return session_mgr_.voice_plugin_allowed(id); };
    voice_sessions.ordinary_box = [this](uint32_t id) { return session_mgr_.ordinary_box(id); };
    voice_.set_plugin_host(plugin_host_.get());  // F3: a voice plugin (null: none can be used)
    voice_sessions.punctuation = [this](uint32_t id) {
        const auto [status, ime_status] = session_mgr_.get_ime_status(id);
        VoiceService::Sessions::Punctuation punctuation;
        if (status == cxxime::IPCStatus::OK) {
            punctuation.chinese = ime_status.chinese_punct();
            punctuation.full_shape = ime_status.full_shape();
        }
        punctuation.english = session_mgr_.typing_english(id);  // English's own table (issue #62)
        punctuation.table = session_mgr_.punctuation_table(id);
        return punctuation;
    };
    voice_.start(std::move(voice_sessions), initial_config);
    popup_host_.update_config(*initial_config);
    if (!popup_host_.start([this](uint32_t id) { notify_session(id, cxxime::UiCommandType::kPopupsChanged); })) {
        CXXIME_LOG(L"%s", L"popups: window failed to start");
    }
    CorrectionService::Sessions correction_sessions;
    correction_sessions.describe = [this](uint32_t id, bool* may_use_model, bool* traditional, std::string* after) {
        return session_mgr_.correction_session(id, may_use_model, traditional, after);
    };
    correction_sessions.user_word = [this](const std::string& text) { return session_mgr_.is_user_word(text); };
    correction_sessions.apply = [this](uint32_t id) { notify_session(id, cxxime::UiCommandType::kApplyCorrection); };
    correction_.start(std::move(correction_sessions), initial_config);

    ipc_server_.set_handler_ex(
        [this](const cxxime::IPCRequest& req, std::string_view tail, std::string* view,
               const cxxime::IpcServer::AppKey& resolve) {
            const bool app = session_mgr_.app_memory_enabled();
            const std::string key = resolve ? resolve(app) : std::string();
            if (app && resolve && req.session_id && req.command != cxxime::IPCCommand::START_SESSION) {
                session_mgr_.bind_application(req.session_id, key);
            }
            return handle_request(req, tail, view, key);
        });
    ipc_server_.set_disconnect_handler([this](uint32_t session_id) {
        voice_.session_ended(session_id);
        correction_.close(session_id);
        popup_host_.session_ended(session_id);
        session_mgr_.destroy_session(session_id);
    });
    if (!ipc_server_.start(cxxime::IPC_PIPE_BASE_NAME + pipe_suffix)) {
        session_mgr_.set_config_patch_handler({});
        session_mgr_.set_input_switch_handler({});
        config_writer_.stop();
        mcp_->stop();
        control_server_.stop();
        MessageBoxW(nullptr, L"Failed to start IPC server.", L"Zhiyi IME Server", MB_OK | MB_ICONERROR);
        return false;
    }

    // Skin images and the windows around the candidate box (cxxime-ui-skin).
    cxxime::install_skin_painter();
    const bool ui_controller_started = ui_presentation_controller_.start(
        initial_config,
        [this](cxxime::UiEndpointId endpoint, const cxxime::UiCommand& command) {
            const auto settings_panel = settings_panel_for_ui_command(command);
            if (settings_panel) {
                cxxime::open_settings(*settings_panel);
                return;
            }
            ui_presentation_router_.send_command(endpoint, command);
        });
    // Long pinyin: the continuation model's sentences arrive after the key; the client showing
    // the session fetches its candidates again.
    session_mgr_.start_background_continuation([this](uint32_t session_id) -> std::function<void()> {
        cxxime::UiEndpointId endpoint = {};
        cxxime::UiCommand command;
        // The page shown; else (next words: the window closed at the commit) the session's latest
        // snapshot.
        if (!ui_presentation_controller_.make_command(session_id,
                                                      cxxime::UiCommandType::kRefreshCandidates,
                                                      &endpoint, &command) &&
            !ui_presentation_router_.make_session_command(session_id, cxxime::UiCommandType::kRefreshCandidates,
                                                          &endpoint, &command)) {
            return {};
        }
        return [this, endpoint, command] { ui_presentation_router_.send_command(endpoint, command); };
    });
    // Offline translations arrive after their page was shown (machine_translator.h).
    MachineTranslator::instance().set_callback(
        [this](const MachineTranslator::Glosses& glosses, const MachineTranslator::Shown& shown) {
            ui_presentation_controller_.add_glosses({shown.session, shown.revision, glosses});
        });
    if (!ui_controller_started) {
        CXXIME_LOG(L"%s", L"ui_presentation event=start_controller result=degraded");
    } else if (!ui_presentation_router_.start(
                   [this](cxxime::UiEndpointId endpoint,
                          const cxxime::UiPresentationSnapshot* snapshot,
                          std::uint64_t candidate_placement_cycle,
                          std::uint64_t router_revision) {
                       ui_presentation_controller_.present(endpoint, snapshot,
                                                           candidate_placement_cycle,
                                                           router_revision);
                   },
                   cxxime::UI_PIPE_BASE_NAME + pipe_suffix)) {
        CXXIME_LOG(L"%s", L"ui_presentation event=start_channel result=degraded");
        ui_presentation_controller_.stop();
    }
    if (!system_lifecycle_monitor_.start(
            hwnd_, [this](SystemLifecycleMonitor::Event event) {
                ui_presentation_router_.reconcile_system_ui(
                    event == SystemLifecycleMonitor::Event::kSessionResumed);
            })) {
        CXXIME_LOG(L"%s", L"system_lifecycle event=start result=degraded");
    }

    if (!dictionary_monitor_.start_prepared([this, manifest_path]() {
            using Result = cxxime::DictionaryMonitor::ReloadResult;
            // Hash changed package files before reload takes the session locks.
            cxxime::check_hant_pack(manifest_path);
            const auto status = session_mgr_.reload_dictionaries(/*defer_composition=*/true);
            if (status == cxxime::IPCStatus::ERR_ENGINE_PROCESS_FAILED) return Result::kDeferred;
            if (status != cxxime::IPCStatus::OK) return Result::kFailed;
            control_server_.republish_snapshot();
            cxxime::notify_settings_resources_changed();
            return Result::kApplied;
        })) {
        CXXIME_LOG(L"%s", L"DictionaryMonitor: start failed");
    }

    phrases_.start();  // custom phrases (phrases.ini), read again whenever it changes
    aux_codes_.start(aux_schemes_in_use(*initial_config));
    diagnostic_log_maintenance_.start();
    if (!candidate_preference_saver_.start(
            [this](bool force) {
                if (!session_mgr_.save_input_state()) {
                    CXXIME_LOG(L"%s", L"input_state save failed");
                }
                if (!cxxime::ProfileStats::instance().flush(force)) {
                    CXXIME_LOG(L"%s", L"profile_stats save failed");
                }
                return session_mgr_.save_candidate_preferences(force);
            })) {
        CXXIME_LOG(L"%s", L"candidate_preference save worker start failed");
        return false;
    }

    return true;
}

void ServerApp::run() {
    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
}

void ServerApp::prepare_user_data_shutdown() {
    if (user_data_shutdown_prepared_) {
        return;
    }
    dictionary_monitor_.stop();
    if (!session_mgr_.close_english_learning()) {
        CXXIME_LOG(L"%s", L"english_learning shutdown flush failed");
    }
    cxxime::ExperienceLog::instance().flush();
    if (!session_mgr_.freeze_and_save_candidate_preferences()) {
        CXXIME_LOG(L"%s", L"candidate_preference shutdown flush failed");
    }
    candidate_preference_saver_.stop();
    if (!session_mgr_.save_input_state()) {
        CXXIME_LOG(L"%s", L"input_state shutdown save failed");
    }
    if (!cxxime::ProfileStats::instance().flush(true)) {
        CXXIME_LOG(L"%s", L"profile_stats shutdown save failed");
    }
    user_data_shutdown_prepared_ = true;
}

void ServerApp::finalize() {
    // F3 (8.9): the plugins first: every request waiting for one ends at once (kUnavailable), so neither
    // the translator below nor a worker joined later waits for a plugin's answer.
    if (plugin_host_) plugin_host_->stop();
    if (own_model_) own_model_->stop();  // the callers have heard of it then
    // The microphone and the voice model.
    voice_.stop();
    correction_.stop();
    popup_host_.stop();
    // 自动记忆 waits for an answer of UniQueue, which stops below, or had one of own_model_, which has stopped.
    MemoryWorker::instance().stop();
    MemoryStore::instance().stop();
    // The model server: it holds the graphics card and the model file.
    MachineTranslator::instance().set_callback({});
    MachineTranslator::instance().stop();
    // 高级模型 the same; what waits there is answered now, before the sessions it reports to end.
    UniQueue::instance().stop();
    // Before the presentation it reports to.
    session_mgr_.stop_background_continuation();
    diagnostic_log_maintenance_.stop();
    dictionary_monitor_.stop();
    phrases_.stop();
    aux_codes_.stop();
    system_lifecycle_monitor_.stop();
    ui_presentation_router_.stop();
    ui_presentation_controller_.stop();
    ipc_server_.stop();
    if (mcp_) mcp_->stop();
    control_server_.stop();
    prepare_user_data_shutdown();
    session_mgr_.set_config_patch_handler({});
    session_mgr_.set_input_switch_handler({});
    config_writer_.stop();
    input_method_hotkey_.shutdown();

    if (hwnd_) {
        DestroyWindow(hwnd_);
        hwnd_ = nullptr;
    }
}

bool ServerApp::draws_views(const cxxime::IPCRequest& request) {
    return request.candidate_ui.presenter == cxxime::CandidateUiContext::Presenter::LOCAL &&
           has_capability(request.session_id, cxxime::kClientCapabilityLocalView);
}

bool ServerApp::has_capability(uint32_t session_id, uint64_t capability) {
    return (session_mgr_.client_capabilities(session_id) & capability) != 0;
}

void ServerApp::notify_session(uint32_t session_id, cxxime::UiCommandType type) {
    if (!ui_presentation_router_.notify_session(session_id, type)) {
        CXXIME_LOG(L"popups: session=%u not told of type=%u", session_id, static_cast<unsigned>(type));
    }
}

cxxime::IPCResponse ServerApp::handle_request(const cxxime::IPCRequest& request, std::string_view tail,
                                              std::string* view_bytes, const std::string& app_key) {
    const auto switch_flags = request.client_capabilities;
    CXXIME_LOG(L"handle_request: cmd=%u, session=%u",
               (uint32_t)request.command, request.session_id);

    cxxime::IPCResponse response = {};
    memset(&response, 0, sizeof(response));
    response.status = cxxime::IPCStatus::OK;

    switch (request.command) {
    case cxxime::IPCCommand::PING:
        response.status = cxxime::IPCStatus::OK;
        response.server_process_id = GetCurrentProcessId();
        break;

    case cxxime::IPCCommand::SEARCH_CANDIDATES: {
        const size_t query_length = strnlen_s(request.search_query,
                                              sizeof(request.search_query));
        if (query_length == sizeof(request.search_query)) {
            response.status = cxxime::IPCStatus::ERR_ENGINE_PROCESS_FAILED;
            break;
        }
        const std::string query(request.search_query, query_length);
        const auto page = session_mgr_.search_candidates(query);
        response.candidate_count = static_cast<uint32_t>(
            (std::min)(page.candidates.size(), static_cast<size_t>(cxxime::kCandidateCapacity)));
        const int returned_end = page.page_offset + static_cast<int>(response.candidate_count);
        response.candidate_known_count = static_cast<uint32_t>(
            (std::max)(page.extent.known_count, returned_end));
        response.candidate_extent_state = page.extent.state;
        response.candidate_extent_complete = page.extent.complete ? 1u : 0u;
        response.candidate_total = static_cast<uint32_t>((std::max)(
            cxxime::legacy_candidate_total(page.extent, returned_end), 0));
        response.page_current = static_cast<uint32_t>(page.page_index + 1);
        const int page_size = page.page_size > 0 ? page.page_size : 10;
        response.page_total = response.candidate_total > 0
                ? static_cast<uint32_t>((response.candidate_total + page_size - 1) / page_size)
                : 1;
        if (cxxime::candidate_extent_may_continue(page.extent, returned_end)) {
            response.page_total = (std::max)(response.page_total, response.page_current + 1);
        }
        response.highlighted = page.highlighted >= 0
            ? static_cast<uint32_t>(page.highlighted)
            : 0;
        for (uint32_t i = 0; i < response.candidate_count; ++i) {
            if (!cxxime::candidate_text_fits(page.candidates[i].text) ||
                !response_copy_field(response.candidates[i], sizeof(response.candidates[i]),
                                     page.candidates[i].text)) {
                response.status = cxxime::IPCStatus::ERR_ENGINE_PROCESS_FAILED;
                break;
            }
        }
        break;
    }

    case cxxime::IPCCommand::SEARCH_CANDIDATE_RESULT: {
        const size_t query_length = strnlen_s(request.search_query,
                                              sizeof(request.search_query));
        const size_t result_length = strnlen_s(request.search_result,
                                               sizeof(request.search_result));
        if (query_length == sizeof(request.search_query) ||
            result_length == sizeof(request.search_result)) {
            response.status = cxxime::IPCStatus::ERR_ENGINE_PROCESS_FAILED;
            break;
        }
        response.status = session_mgr_.record_search_result(
            std::string(request.search_query, query_length),
            std::string(request.search_result, result_length))
            ? cxxime::IPCStatus::OK
            : cxxime::IPCStatus::ERR_ENGINE_PROCESS_FAILED;
        break;
    }

    case cxxime::IPCCommand::START_SESSION: {
        const uint32_t id = session_mgr_.create_session(request.client_capabilities, app_key);
        if (id == 0) {
            response.status = cxxime::IPCStatus::ERR_ENGINE_NOT_INITIALIZED;
            response.highlighted = 0;
        } else {
            response.highlighted = id;
            response.candidate_revision =
                (request.client_capabilities & cxxime::kClientCapabilitySegmentedSelection) != 0
                ? 1
                : 0;
            if (has_capability(id, cxxime::kClientCapabilityLocalPopups)) popup_host_.session_started(id);
        }
        CXXIME_LOG(L"START_SESSION: new session=%u capabilities=0x%llx", id,
                   static_cast<unsigned long long>(request.client_capabilities));
        break;
    }

    case cxxime::IPCCommand::END_SESSION:
        voice_.session_ended(request.session_id);
        correction_.close(request.session_id);
        popup_host_.session_ended(request.session_id);
        session_mgr_.destroy_session(request.session_id);
        CXXIME_LOG(L"END_SESSION: session=%u", request.session_id);
        break;

    case cxxime::IPCCommand::PROCESS_KEY: {
        cxxime::KeyEvent event;
        event.keycode = request.key_code;
        event.modifiers = request.modifiers;
        event.is_key_up = request.is_key_up != 0;

        if (request.client_capabilities & cxxime::kLegacyShortcut) {
            const bool repeat = (request.client_capabilities & cxxime::kLegacyShortcutRepeat) != 0;
            if (auto mixed = session_mgr_.try_legacy_mixed_key(request.session_id, event, repeat, switch_flags)) {
                fill_process_response(*mixed, &response);
                response.key_handled = mixed->key_handled;
                response.view_reserved = cxxime::kLegacyMixedDecision;
                break;
            }
        }

        const std::uint32_t server_visible_count =
            request.candidate_ui.presenter == cxxime::CandidateUiContext::Presenter::SERVER
                ? ui_presentation_controller_.visible_candidate_count(
                      request.session_id, request.candidate_ui)
                : 0;
        const std::uint32_t visible_candidate_count =
            cxxime::candidate_ui_visible_count(request.candidate_ui, server_visible_count);
        // Normal paging assumes one item while the bar is being drawn. For next words
        // that must not be mistaken for an actual one-word page on a rapid key repeat.
        using Presenter = cxxime::CandidateUiContext::Presenter;
        const bool estimated_visible_count =
            (request.candidate_ui.presenter == Presenter::SERVER && !server_visible_count) ||
            (request.candidate_ui.presenter == Presenter::LOCAL && !request.candidate_ui.local_visible_candidate_count);
        // Issue #69: the expanded panel only where a window of ours draws the candidates and knows
        // the panel: the server's, or the program's own that gets the views (not a program's own
        // list, or an older DLL's window). The presenter, not a measured count: that is 0 until the
        // window has shown this composition, and the first key's bar would then lack the button's
        // room the second key's has (#81).
        const bool expand_supported =
            request.candidate_ui.presenter == cxxime::CandidateUiContext::Presenter::SERVER || draws_views(request);
        // Next words: the arrow keys, Tab and Space are the page's only while the client shows it.
        const bool page_shown =
            request.candidate_ui.presenter != cxxime::CandidateUiContext::Presenter::NONE;
        auto r = session_mgr_.process_key(request.session_id, event, visible_candidate_count,
                                          cxxime::caret_text(request), expand_supported, page_shown,
                                          (request.key_flags & cxxime::kKeyTypedMayBeLogged) != 0,
                                          estimated_visible_count, switch_flags);

        fill_process_response(r, &response);
        response.key_handled =
            r.key_handled || r.result == cxxime::ProcessResult::SWITCH_INPUT_MODE ||
            r.result == cxxime::ProcessResult::INPUT_MODE_SHORTCUT_HANDLED ||
            r.result == cxxime::ProcessResult::TOGGLE_ENGLISH_STYLE ||
            r.result == cxxime::ProcessResult::CYCLE_INPUT_STYLE;

        // The voice key starts or stops recording; Esc while recording drops it.
        if (r.voice_request == cxxime::Engine::VoiceRequest::kToggle) {
            voice_.toggle(request.session_id);
        } else if (r.voice_request == cxxime::Engine::VoiceRequest::kStop) {
            voice_.finish(request.session_id);
        } else if (r.voice_request == cxxime::Engine::VoiceRequest::kCancel) {
            voice_.cancel(request.session_id);
        }
        response.voice_state = voice_.state(request.session_id);

        if (r.status == cxxime::IPCStatus::OK &&
            r.result == cxxime::ProcessResult::REJECTED) {
            // If the engine rejected the key but cleared the composition
            // (e.g. CapsLock with "clear" style), return OK so the TSF
            // client can clean up its composition state.
            if (r.composing) {
                response.status = cxxime::IPCStatus::ERR_ENGINE_PROCESS_FAILED;
            }
        }
        break;
    }

    case cxxime::IPCCommand::SELECT_CANDIDATE: {
        const auto r = session_mgr_.select_candidate(
            request.session_id, request.candidate_index, request.candidate_revision);
        fill_process_response(r, &response);
        break;
    }

    case cxxime::IPCCommand::SELECT_GLOBAL_CANDIDATE: {
        const auto r = session_mgr_.select_candidate(
            request.session_id, static_cast<int>(request.candidate_index),
            request.candidate_revision, true);
        fill_process_response(r, &response);
        break;
    }

    case cxxime::IPCCommand::EXPANDED_PANEL: {
        const bool local = draws_views(request);
        const std::uint32_t visible_count =
            request.candidate_ui.presenter == cxxime::CandidateUiContext::Presenter::SERVER
                ? ui_presentation_controller_.visible_candidate_count(
                      request.session_id, request.candidate_ui)
            : local ? request.candidate_ui.local_visible_candidate_count
                    : 0;
        // The window's count when known for this presentation, else 0: the engine keeps the
        // one the panel was opened with.
        const auto r = session_mgr_.expanded_panel_action(
            request.session_id, static_cast<cxxime::ExpandedPanelAction>(request.candidate_index),
            visible_count,
            request.candidate_ui.presenter == cxxime::CandidateUiContext::Presenter::SERVER || local);
        fill_process_response(r, &response);
        break;
    }

    case cxxime::IPCCommand::COMMIT_COMPOSITION: {
        const auto r = session_mgr_.commit_composition(request.session_id);
        fill_process_response(r, &response);
        break;
    }

    case cxxime::IPCCommand::CLEAR_COMPOSITION: {
        const auto r = session_mgr_.clear_composition(request.session_id);
        fill_process_response(r, &response);
        break;
    }

    case cxxime::IPCCommand::FOCUS_IN: {
        voice_.focus_in(request.session_id);
        const auto r = session_mgr_.focus_in(request.session_id);
        fill_process_response(r, &response);
        break;
    }

    case cxxime::IPCCommand::SET_INPUT_TARGET: {
        const std::string app(request.search_query,
                              strnlen_s(request.search_query, sizeof(request.search_query)));
        const std::string title(request.search_result,
                                strnlen_s(request.search_result, sizeof(request.search_result)));
        response.status = session_mgr_.set_input_target(request.session_id, app, title)
                              ? cxxime::IPCStatus::OK
                              : cxxime::IPCStatus::ERR_INVALID_SESSION;
        break;
    }

    case cxxime::IPCCommand::SET_CONTEXT: {
        // F4: head (after the struct, up to 4096 bytes) + query + result; copied here, `tail` is the read buffer.
        const std::string text = cxxime::context_text_of(request, tail);
        response.status = session_mgr_.set_context(request.session_id, text, request.candidate_index)
                              ? cxxime::IPCStatus::OK
                              : cxxime::IPCStatus::ERR_INVALID_SESSION;
        break;
    }

    case cxxime::IPCCommand::SET_TEXT_AFTER_CARET: {
        const std::string text = cxxime::context_text_of(request, {});
        response.status = session_mgr_.set_text_after_caret(request.session_id, text)
                              ? cxxime::IPCStatus::OK
                              : cxxime::IPCStatus::ERR_INVALID_SESSION;
        break;
    }

    case cxxime::IPCCommand::CORRECTION:
        if (request.candidate_index == static_cast<std::uint32_t>(cxxime::CorrectionAction::kStart)) {
            session_mgr_.note_shortcut(request.session_id);
        }
        correction_.handle(request, tail, response);
        break;

    case cxxime::IPCCommand::POPUP:
        popup_host_.clicked(request.session_id, static_cast<cxxime::PopupId>(request.candidate_index),
                            {static_cast<cxxime::PopupTarget>(request.key_code), request.modifiers});
        break;

    case cxxime::IPCCommand::FOCUS_OUT: {
        voice_.focus_out(request.session_id);
        correction_.close(request.session_id);
        const auto r = session_mgr_.focus_out(request.session_id);
        fill_process_response(r, &response);
        break;
    }

    case cxxime::IPCCommand::TOGGLE_CHINESE: {
        auto [status, ime_status] = session_mgr_.toggle_chinese(request.session_id, switch_flags);
        if (status != cxxime::IPCStatus::OK) {
            response.status = status;
            break;
        }
        response.ime_status = ime_status;
        response.ascii_mode = !ime_status.chinese_mode();
        break;
    }

    case cxxime::IPCCommand::SET_CHINESE_MODE: {
        const bool chinese_mode = request.candidate_index != 0;
        const auto result = session_mgr_.set_chinese_mode(request.session_id, chinese_mode);
        fill_process_response(result, &response);
        break;
    }

    case cxxime::IPCCommand::SET_LANGUAGE: {
        const auto result = session_mgr_.set_language(
            request.session_id, static_cast<cxxime::LanguageCommand>(request.candidate_index), switch_flags);
        fill_process_response(result, &response);
        response.key_handled = result.key_handled;
        break;
    }

    case cxxime::IPCCommand::TOGGLE_SHAPE: {
        auto [status, ime_status] = session_mgr_.toggle_shape(request.session_id, switch_flags);
        if (status != cxxime::IPCStatus::OK) {
            response.status = status;
            break;
        }
        response.ime_status = ime_status;
        break;
    }

    case cxxime::IPCCommand::TOGGLE_PUNCT: {
        auto [status, ime_status] = session_mgr_.toggle_punct(request.session_id, switch_flags);
        if (status != cxxime::IPCStatus::OK) {
            response.status = status;
            break;
        }
        response.ime_status = ime_status;
        break;
    }

    case cxxime::IPCCommand::SWITCH_INPUT_MODE: {
        const auto mode = static_cast<cxxime::InputMode>(request.candidate_index);
        ProcessKeyResult committed;
        auto [status, ime_status] = session_mgr_.switch_input_mode(request.session_id, mode, &committed, switch_flags);
        if (status != cxxime::IPCStatus::OK) {
            response.status = status;
            break;
        }
        if (!committed.commit_text.empty()) fill_process_response(committed, &response);
        response.ime_status = ime_status;
        break;
    }

    case cxxime::IPCCommand::SET_INPUT_STYLE: {
        // Bit 0: English style (bit 1 word completion); bits 3 / 4: Traditional's zhuyin / 粵拼;
        // bit 5: Traditional's table method kStatusTableMethods[bits >> 8] (issue #76 S11);
        // else the pinyin style, bit 1 legacy initials (now full), bit 2 shuangpin.
        const uint32_t bits = request.candidate_index;
        const uint32_t table = bits >> 8;
        if ((bits & 32u) != 0 && table >= cxxime::kStatusTableCount) {
            response.status = cxxime::IPCStatus::ERR_UNKNOWN_COMMAND;  // a table this server does not know
            break;
        }
        ProcessKeyResult committed;
        auto [status, ime_status] =
            (bits & 1u) != 0  ? session_mgr_.set_english_style(request.session_id, (bits & 2u) != 0, switch_flags)
            : (bits & 32u) != 0 ? session_mgr_.set_traditional_method(request.session_id,
                                                                      cxxime::kStatusTableMethods[table], &committed, switch_flags)
            : (bits & 8u) != 0  ? session_mgr_.set_traditional_method(request.session_id, "zhuyin", &committed, switch_flags)
            : (bits & 16u) != 0 ? session_mgr_.set_traditional_method(request.session_id, "jyutping", &committed, switch_flags)
                                : session_mgr_.set_pinyin_style(request.session_id,
                                                                (bits & 4u) != 0 ? cxxime::PinyinStyle::kShuangpin
                                                                                 : cxxime::PinyinStyle::kFull,
                                                                &committed, switch_flags);
        if (status != cxxime::IPCStatus::OK) {
            response.status = status;
            break;
        }
        if (!committed.commit_text.empty()) fill_process_response(committed, &response);
        response.ime_status = ime_status;
        break;
    }

    case cxxime::IPCCommand::REFRESH_CANDIDATES: {
        auto r = session_mgr_.refresh_candidates(request.session_id);
        fill_process_response(r, &response);
        break;
    }

    case cxxime::IPCCommand::VOICE_STATUS: {
        std::string text;
        VoiceService::Recognizer recognizer;
        const bool text_in_box = request.candidate_index == cxxime::kVoiceStatusTextInBox;
        response.voice_state = voice_.take_status(request.session_id, &text, &recognizer, text_in_box);
        // Before it is done, `text` is the text so far (issue #117; empty without text_in_box).
        const bool copied = cxxime::set_voice_text(response, text);
        if (!copied && (response.voice_state == cxxime::kVoiceDone ||
                        response.voice_state == cxxime::kVoiceDoneCommit)) {
            response.voice_state = cxxime::kVoiceIdle;
        }
        // Issue #78. What a plugin heard in a box not known to be an ordinary one is not counted.
        if ((response.voice_state == cxxime::kVoiceDone || response.voice_state == cxxime::kVoiceDoneCommit) &&
            (!recognizer.plugin || session_mgr_.ordinary_box(request.session_id))) {
            session_mgr_.count_voice_commit(
                request.session_id, text,
                recognizer.id.empty() ? std::string()
                                      : cxxime::ProfileStats::provider_key(recognizer.plugin, recognizer.id),
                recognizer.name, recognizer.model_ms);
        }
        break;
    }

    case cxxime::IPCCommand::VOICE_CANCEL:
        voice_.cancel(request.session_id);
        break;

    case cxxime::IPCCommand::GET_STATUS: {
        auto [status, ime_status] = session_mgr_.get_ime_status(request.session_id);
        if (status != cxxime::IPCStatus::OK) {
            response.status = status;
            break;
        }
        response.status = cxxime::IPCStatus::OK;
        response.ascii_mode = !ime_status.chinese_mode();
        response.ime_status = ime_status;
        break;
    }

    case cxxime::IPCCommand::GET_SCHEME_NAME: {
        const SessionManager::SchemeNames names = session_mgr_.get_scheme_names(request.session_id);
        response.status = names.status;
        if (names.status != cxxime::IPCStatus::OK) break;
        response.ascii_mode = !names.ime_status.chinese_mode();
        response.ime_status = names.ime_status;
        cxxime::set_scheme_name_response(response, names.chinese, names.english);
        break;
    }

    case cxxime::IPCCommand::SYNC_CAPS_LOCK: {
        auto [status, ime_status] =
            session_mgr_.sync_caps_lock(request.session_id, (request.modifiers & 0x08) != 0);
        if (status != cxxime::IPCStatus::OK) {
            response.status = status;
            break;
        }
        response.status = cxxime::IPCStatus::OK;
        response.ascii_mode = !ime_status.chinese_mode();
        response.ime_status = ime_status;
        break;
    }

    case cxxime::IPCCommand::OPEN_SETTINGS: {
        const auto panel = static_cast<cxxime::SettingsPanel>(request.candidate_index);
        if (panel != cxxime::SettingsPanel::kInput &&
            panel != cxxime::SettingsPanel::kDictionary && panel != cxxime::SettingsPanel::kAbout) {
            response.status = cxxime::IPCStatus::ERR_ENGINE_PROCESS_FAILED;
            break;
        }
        response.status = cxxime::open_settings(panel)
                              ? cxxime::IPCStatus::OK
                              : cxxime::IPCStatus::ERR_ENGINE_PROCESS_FAILED;
        break;
    }

    case cxxime::IPCCommand::EXIT_SERVER:
        // Closed by the window thread after this answer, saving user data as at sign-out.
        CXXIME_LOG(L"%s", L"ServerApp: exit requested from the taskbar menu");
        response.status = hwnd_ && PostMessageW(hwnd_, WM_CLOSE, 0, 0)
                              ? cxxime::IPCStatus::OK
                              : cxxime::IPCStatus::ERR_ENGINE_PROCESS_FAILED;
        break;

    default:
        response.status = cxxime::IPCStatus::ERR_UNKNOWN_COMMAND;
        break;
    }

    // Issue #69: the session's expanded panel goes to the window with every answer (the
    // controller skips a revision it has); the client's snapshot never carries it. A program that
    // draws the window itself gets both with the answer.
    if (request.session_id != 0) {
        cxxime::LocalView local;
        cxxime::ExpandedCandidateView& view = local.expanded;  // an ended session's: none
        if (request.command == cxxime::IPCCommand::END_SESSION ||
            session_mgr_.expanded_candidate_view(request.session_id, &view)) {
            ui_presentation_controller_.set_expanded_view(request.session_id, view);
        }
        // 混输's line, the same way.
        cxxime::MixedView& mixed = local.mixed;
        if (request.command == cxxime::IPCCommand::END_SESSION || session_mgr_.mixed_view(request.session_id, &mixed)) {
            ui_presentation_controller_.set_mixed_view(request.session_id, mixed);
        }
        if (has_capability(request.session_id, cxxime::kClientCapabilityLocalView)) {
            if (mixed.open) local.texts = ui_presentation_controller_.mixed_texts();
            // Nothing is shown there for a session without kClientCapabilityLocalPopups.
            const std::string popups = cxxime::encode_popup_views(popup_host_.views_for(request.session_id));
            *view_bytes = popups + cxxime::encode_local_view(local, cxxime::kMaxLocalViewBytes - popups.size());
        }
    }
    return response;
}

LRESULT CALLBACK ServerApp::WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    ServerApp* app = reinterpret_cast<ServerApp*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (app) {
        const std::optional<LRESULT> lifecycle_result =
            app->system_lifecycle_monitor_.handle_message(msg, wp, lp);
        if (lifecycle_result) {
            return *lifecycle_result;
        }
    }
    if (msg == kPrepareConfigMessage) {
        auto* error_code = reinterpret_cast<unsigned long*>(wp);
        const auto* config = reinterpret_cast<const cxxime::Config*>(lp);
        return app && config &&
            app->input_method_hotkey_.prepare_update(config->activate_ime_shortcut, error_code);
    }
    if (msg == kCommitConfigMessage) {
        return app && app->input_method_hotkey_.commit_update();
    }
    if (msg == kCancelConfigMessage) {
        if (app) {
            app->input_method_hotkey_.cancel_update();
        }
        return 0;
    }
    if (msg == WM_HOTKEY && app && app->input_method_hotkey_.handle(wp)) {
        return 0;
    }
    // Windows' app mode changed and the skin was chosen by it (skin_light / skin_dark): build the
    // configuration again; "{}" changes no setting. Then on to DefWindowProc.
    if (msg == WM_SETTINGCHANGE && app && lp &&
        lstrcmpiW(reinterpret_cast<LPCWSTR>(lp), L"ImmersiveColorSet") == 0 &&
        app->config_store_.skin_mode_outdated()) {
        app->config_writer_.enqueue_patch("{}");
    }
    if (msg == WM_QUERYENDSESSION) {
        return TRUE;
    }
    if (msg == WM_ENDSESSION && wp && app) {
        app->prepare_user_data_shutdown();
        return 0;
    }
    if (msg == WM_CLOSE) {
        if (app) {
            app->prepare_user_data_shutdown();
        }
        DestroyWindow(hwnd);
        return 0;
    }
    if (msg == WM_DESTROY) {
        if (app) {
            app->hwnd_ = nullptr;
        }
        PostQuitMessage(0);
        return 0;
    }

    return DefWindowProcW(hwnd, msg, wp, lp);
}
