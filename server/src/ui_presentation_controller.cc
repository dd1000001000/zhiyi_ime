// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#include "ui_presentation_controller.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <fstream>
#include <iterator>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>

#include <windows.h>
#include <objbase.h>

#include <json.hpp>

#include <cxxime/candidate_presentation.h>
#include <cxxime/candidate_window.h>
#include <cxxime/data_path.h>
#include <cxxime/ui_language.h>
#include <cxxime/ui_presentation_trace.h>
#include <cxxime/window_position.h>

#include "ui_candidate_page_conversion.h"

namespace {

constexpr DWORD kUiThreadStartTimeoutMs = 5000;

bool ui_timeline_enabled(const cxxime::Config& config) {
    return config.diagnostics.trace_mode == cxxime::DiagnosticTraceMode::kNormal ||
           config.diagnostics.trace_mode == cxxime::DiagnosticTraceMode::kVerbose;
}

bool has_flag(const cxxime::UiPresentationSnapshot& snapshot, cxxime::UiSnapshotFlag flag) {
    return (snapshot.flags & cxxime::ui_snapshot_flag(flag)) != 0;
}

HWND local_candidate_window(const cxxime::UiPresentationSnapshot& snapshot) {
    const HWND candidate = reinterpret_cast<HWND>(snapshot.local_candidate_window);
    if (!candidate || !IsWindowVisible(candidate) ||
        (GetWindowLongPtrW(candidate, GWL_STYLE) & WS_CHILD) != 0 ||
        (GetWindowLongPtrW(candidate, GWL_EXSTYLE) & WS_EX_TOPMOST) == 0) {
        return nullptr;
    }
    wchar_t class_name[64] = {};
    if (!GetClassNameW(candidate, class_name, 64) ||
        lstrcmpW(class_name, L"ZhiyiIMECandidateWindow") != 0) {
        return nullptr;
    }
    const HWND owner = GetWindow(candidate, GW_OWNER);
    DWORD candidate_process = 0;
    GetWindowThreadProcessId(candidate, &candidate_process);
    if (!candidate_process || !IsWindow(owner)) {
        return nullptr;
    }
    const HWND target = reinterpret_cast<HWND>(snapshot.target_window);
    if (target) {
        DWORD target_process = 0;
        GetWindowThreadProcessId(target, &target_process);
        if (target_process != candidate_process ||
            (owner != target && owner != GetAncestor(target, GA_ROOT))) {
            return nullptr;
        }
    } else {
        DWORD owner_process = 0;
        GetWindowThreadProcessId(owner, &owner_process);
        if (owner_process != candidate_process) {
            return nullptr;
        }
    }
    // With no TSF view HWND, the local presenter may have used GetFocus as owner.
    return candidate;
}

bool transform_caret_to_physical(std::uint64_t source_window, RECT* caret) {
    if (!source_window) {
        // Some views have no window (the chat box of classic QQ 9.7, #50). The TSF side then
        // places the caret against the foreground window, so convert by the same window. If
        // that fails too, show the caret as it came (screen coordinates; exact at 100% scale)
        // rather than no candidate window at all.
        if (!caret) {
            return false;
        }
        RECT transformed = {};
        const HWND foreground = GetForegroundWindow();
        if (foreground &&
            cxxime::logical_screen_rect_to_physical(foreground, *caret, &transformed)) {
            *caret = transformed;
        }
        return true;
    }
    const HWND hwnd = reinterpret_cast<HWND>(source_window);
    RECT transformed = {};
    if (caret && cxxime::logical_screen_rect_to_physical(hwnd, *caret, &transformed)) {
        *caret = transformed;
        return true;
    }

    // UWP input sites can reject cross-process DPI conversion even while their
    // foreground root remains a valid screen-coordinate conversion target.
    const HWND root = hwnd ? GetAncestor(hwnd, GA_ROOT) : nullptr;
    if (root == hwnd || !caret ||
        !cxxime::logical_screen_rect_to_physical(root, *caret, &transformed)) {
        return false;
    }
    *caret = transformed;
    return true;
}

std::wstring wide(const std::string& text) {
    const int length = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring result(static_cast<std::size_t>((std::max)(length, 0)), L'\0');
    if (length > 0) {
        MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), &result[0], length);
    }
    return result;
}

// The words of the UI table `code` ("zh-CN", ...), read when 混输 is first used (UI thread).
const cxxime::MixedTexts& mixed_texts(const std::string& code) {
    static std::unordered_map<std::string, cxxime::MixedTexts> read;
    const auto found = read.find(code);
    if (found != read.end()) return found->second;
    std::ifstream file(wide(cxxime::data_path(("ui." + code + ".json").c_str())), std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    return read.emplace(code, mixed_texts_from(text)).first->second;
}

std::string packet_text(const char* text, std::uint32_t length, std::size_t capacity) {
    const std::size_t safe_length = (std::min)(static_cast<std::size_t>(length), capacity);
    return std::string(text, text + safe_length);
}

} // namespace

class UiPresentationController::Impl {
public:
    struct RoutedPresentation {
        cxxime::UiEndpointId endpoint = 0;
        cxxime::UiPresentationSnapshot snapshot;
        std::uint64_t received_time_100ns = 0;
    };

    struct AppliedPresentation {
        bool candidate_requested = false;
        bool candidate_visible = false;
        bool candidate_ownerless = false;
        RECT source_caret = {};
        RECT caret = {};
        bool caret_transformed = false;
    };

    ~Impl() { stop(); }

    bool start(const std::shared_ptr<const cxxime::Config>& config,
               CommandHandler command_handler) {
        if (!config) {
            return false;
        }

        std::unique_lock<std::mutex> lock(mutex_);
        if (running_) {
            return false;
        }
        stop_event_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        update_event_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!stop_event_ || !update_event_) {
            close_events();
            return false;
        }

        running_ = true;
        initialized_ = false;
        initialization_succeeded_ = false;
        pending_config_ = config;
        trace_enabled_.store(ui_timeline_enabled(*config), std::memory_order_relaxed);
        command_handler_ = std::move(command_handler);
        try {
            thread_ = std::thread(&Impl::run, this);
        } catch (...) {
            running_ = false;
            command_handler_ = {};
            close_events();
            return false;
        }

        if (!initialized_cv_.wait_for(lock, std::chrono::milliseconds(kUiThreadStartTimeoutMs),
                                      [this]() { return initialized_; })) {
            lock.unlock();
            stop();
            return false;
        }
        const bool succeeded = initialization_succeeded_;
        lock.unlock();
        if (!succeeded) {
            stop();
        }
        return succeeded;
    }

    void stop() {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (!running_) {
                return;
            }
            running_ = false;
        }
        SetEvent(stop_event_);
        if (thread_.joinable()) {
            thread_.join();
        }

        std::lock_guard<std::mutex> lock(mutex_);
        pending_snapshot_.reset();
        rendered_presentation_.reset();
        pending_expanded_.clear();
        pending_mixed_.clear();
        pending_candidate_placement_cycle_ = 0;
        applied_candidate_placement_cycle_ = 0;
        clear_visible_candidate_count();
        pending_config_.reset();
        command_handler_ = {};
        close_events();
    }

    void present(cxxime::UiEndpointId endpoint, const cxxime::UiPresentationSnapshot* snapshot,
                 std::uint64_t candidate_placement_cycle,
                 std::uint64_t router_revision) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!running_ || router_revision <= pending_router_revision_) {
            return;
        }
        pending_router_revision_ = router_revision;
        if (snapshot) {
            pending_snapshot_ = RoutedPresentation{
                endpoint, *snapshot,
                trace_enabled_.load(std::memory_order_relaxed)
                    ? cxxime::ui_presentation_timestamp_100ns()
                    : 0};
        } else {
            pending_snapshot_.reset();
        }
        pending_candidate_placement_cycle_ = candidate_placement_cycle;
        ++presentation_revision_;
        SetEvent(update_event_);
    }

    void add_glosses(const std::vector<std::pair<std::string, std::string>>& glosses) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!running_ || !pending_snapshot_) {
            return;
        }
        // The latest snapshot stays in pending_snapshot_ after it is shown: filling it and
        // counting a new revision shows it again.
        cxxime::UiPresentationSnapshot& snapshot = pending_snapshot_->snapshot;
        bool changed = false;
        const std::uint32_t count = (std::min)(snapshot.candidate_page.count,
                                               static_cast<std::uint32_t>(cxxime::kCandidateCapacity));
        for (std::uint32_t i = 0; i < count; ++i) {
            cxxime::UiCandidateGloss& gloss = snapshot.candidate_glosses[i];
            if (gloss.length != 0) continue;
            const cxxime::UiCandidate& candidate = snapshot.candidate_page.candidates[i];
            const std::string text = packet_text(candidate.text, candidate.text_length,
                                                 sizeof(candidate.text));
            for (const auto& [source, translation] : glosses) {
                if (source != text) continue;
                const std::string fitted = cxxime::fit_candidate_gloss(translation, sizeof(gloss.text));
                std::memcpy(gloss.text, fitted.data(), fitted.size());
                gloss.text[fitted.size()] = '\0';
                gloss.length = static_cast<std::uint32_t>(fitted.size());
                changed = true;
                break;
            }
        }
        // Issue #69: the shown session's expanded panel, its highlighted row's cells (the only
        // ones with translations).
        const auto found = pending_expanded_.find(snapshot.session_id);
        if (found != pending_expanded_.end() &&
            fill_expanded_glosses(found->second, glosses)) {
            changed = true;
        }
        if (changed) {
            ++presentation_revision_;
            SetEvent(update_event_);
        }
    }

    bool make_command(std::uint32_t session_id, cxxime::UiCommandType type,
                      cxxime::UiEndpointId* endpoint, cxxime::UiCommand* command) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!running_ || !pending_snapshot_ || !endpoint || !command ||
            pending_snapshot_->snapshot.session_id != session_id) {
            return false;
        }
        const cxxime::UiPresentationSnapshot& snapshot = pending_snapshot_->snapshot;
        *endpoint = pending_snapshot_->endpoint;
        *command = cxxime::UiCommand{};
        command->session_id = snapshot.session_id;
        command->session_generation = snapshot.session_generation;
        command->target_generation = snapshot.target_generation;
        command->composition_generation = snapshot.composition_generation;
        command->presentation_generation = snapshot.presentation_generation;
        command->candidate_revision = snapshot.candidate_revision;
        command->type = type;
        return true;
    }

    void set_expanded_view(std::uint32_t session_id, const cxxime::ExpandedCandidateView& view) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!running_) return;
        // One view per session: every program's session answers its own requests, and one with
        // its panel off must not take the place of the session the window shows.
        const auto found = pending_expanded_.find(session_id);
        const cxxime::ExpandedCandidateView before =
            found != pending_expanded_.end() ? found->second : cxxime::ExpandedCandidateView{};
        // `open` too: the engine and 混输 count their revisions apart.
        const bool same = before.revision == view.revision && before.open == view.open &&
                          before.expandable == view.expandable && before.allowed == view.allowed;
        if (!view.open && !view.allowed) {
            // The panel off (style.expand_on_down off, the vertical layout, a program's own
            // list, a session ended): no view kept, as for a session never seen.
            if (found == pending_expanded_.end()) return;
            pending_expanded_.erase(found);
        } else {
            pending_expanded_[session_id] = view;
        }
        // No redraw for the same view (the next snapshot's draw takes it, with its candidate
        // revision) or for a session the window does not show.
        if (same || !pending_snapshot_ || pending_snapshot_->snapshot.session_id != session_id) {
            return;
        }
        ++presentation_revision_;
        SetEvent(update_event_);
    }

    void set_mixed_view(std::uint32_t session_id, const cxxime::MixedView& view) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!running_) return;
        const auto found = pending_mixed_.find(session_id);
        if (found == pending_mixed_.end() ? !view.open : found->second == view) return;
        if (view.open) pending_mixed_[session_id] = view;
        else pending_mixed_.erase(session_id);  // the line or the session ended
        if (!pending_snapshot_ || pending_snapshot_->snapshot.session_id != session_id) return;
        ++presentation_revision_;
        SetEvent(update_event_);
    }

    void update_config(const std::shared_ptr<const cxxime::Config>& config) {
        if (!config) {
            return;
        }
        std::lock_guard<std::mutex> lock(mutex_);
        if (!running_) {
            return;
        }
        pending_config_ = config;
        trace_enabled_.store(ui_timeline_enabled(*config), std::memory_order_relaxed);
        ++config_revision_;
        SetEvent(update_event_);
    }

    std::uint32_t visible_candidate_count(
        std::uint32_t session_id, const cxxime::CandidateUiContext& context) const {
        std::lock_guard<std::mutex> lock(visible_candidate_mutex_);
        if (visible_candidate_session_id_ != session_id ||
            visible_candidate_session_generation_ != context.session_generation ||
            visible_candidate_target_generation_ != context.target_generation ||
            visible_candidate_composition_generation_ != context.composition_generation ||
            visible_candidate_presentation_generation_ != context.presentation_generation) {
            return 0;
        }
        return visible_candidate_count_;
    }

private:
    void close_events() {
        if (update_event_) {
            CloseHandle(update_event_);
            update_event_ = nullptr;
        }
        if (stop_event_) {
            CloseHandle(stop_event_);
            stop_event_ = nullptr;
        }
    }

    void dispatch_command(cxxime::UiCommandType type, std::uint32_t candidate_index = 0,
                          std::uint32_t value = 0) {
        if (!rendered_presentation_) {
            return;
        }
        CommandHandler handler;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            handler = command_handler_;
        }
        if (handler) {
            const cxxime::UiPresentationSnapshot& snapshot = rendered_presentation_->snapshot;
            cxxime::UiCommand command;
            command.session_id = snapshot.session_id;
            command.session_generation = snapshot.session_generation;
            command.target_generation = snapshot.target_generation;
            command.composition_generation = snapshot.composition_generation;
            command.presentation_generation = snapshot.presentation_generation;
            command.type = type;
            command.candidate_index = candidate_index;
            command.value = value;
            command.candidate_revision = snapshot.candidate_revision;
            handler(rendered_presentation_->endpoint, command);
        }
    }

    void configure_window_callbacks() {
        candidate_window_.set_candidate_selection_callback([this](std::size_t index) {
            dispatch_command(cxxime::UiCommandType::kSelectCandidate,
                             static_cast<std::uint32_t>(index));
        });
        candidate_window_.set_expanded_selection_callback([this](std::size_t global_index) {
            dispatch_command(cxxime::UiCommandType::kSelectGlobalCandidate,
                             static_cast<std::uint32_t>(global_index));
        });
        candidate_window_.set_expanded_action_callback([this](cxxime::ExpandedPanelAction action) {
            dispatch_command(cxxime::UiCommandType::kExpandedPanel, 0,
                             static_cast<std::uint32_t>(action));
        });
        candidate_window_.set_page_callback([this](cxxime::CandidatePageDirection direction) {
            dispatch_command(direction == cxxime::CandidatePageDirection::Previous
                                 ? cxxime::UiCommandType::kPagePrevious
                                 : cxxime::UiCommandType::kPageNext);
        });
        candidate_window_.set_layout_changed_callback([this]() {
            if (applying_presentation_ || !rendered_presentation_ ||
                !candidate_window_.is_visible()) {
                return;
            }
            store_visible_candidate_count(rendered_presentation_->snapshot);
        });
    }

    void apply_config(const std::shared_ptr<const cxxime::Config>& config) {
        if (!config) {
            return;
        }
        current_config_ = config;
        candidate_window_.set_config(*current_config_);
        candidate_window_.set_layout(current_config_->layout);
    }

    void apply_presentation(const std::optional<RoutedPresentation>& presentation,
                            std::uint64_t candidate_placement_cycle) {
        if (candidate_placement_cycle != applied_candidate_placement_cycle_) {
            candidate_window_.reset_placement();
            applied_candidate_placement_cycle_ = candidate_placement_cycle;
        }
        if (!presentation) {
            candidate_window_.hide();
            clear_visible_candidate_count();
            rendered_presentation_.reset();
            return;
        }

        const cxxime::UiPresentationSnapshot& current = presentation->snapshot;
        AppliedPresentation applied;
        applied.source_caret = current.caret;
        applied.caret = current.caret;

        applied.candidate_requested =
            current.ownership == cxxime::UiOwnership::kExternal &&
            has_flag(current, cxxime::UiSnapshotFlag::kCandidateVisible) &&
            has_flag(current, cxxime::UiSnapshotFlag::kHasCaret) &&
            !has_flag(current, cxxime::UiSnapshotFlag::kTsfLocalCandidate);
        applied.candidate_visible = applied.candidate_requested;
        if (applied.candidate_visible) {
            applied.caret_transformed =
                transform_caret_to_physical(current.target_window, &applied.caret);
            applied.candidate_visible = applied.caret_transformed;
        }
        if (!applied.candidate_visible) {
            candidate_window_.hide();
            clear_visible_candidate_count();
            rendered_presentation_.reset();
            trace_presentation(*presentation, applied);
            return;
        }

        // Bind the popup to the active TSF view before showing it so ordinary
        // desktop hosts keep the candidate window in their owner hierarchy.
        const HWND candidate_owner = reinterpret_cast<HWND>(current.target_window);
        bool owner_binding_fallback = false;
        if (!candidate_window_.ensure_created_with_ownerless_fallback(
                candidate_owner, &owner_binding_fallback)) {
            applied.candidate_visible = false;
            candidate_window_.hide();
            clear_visible_candidate_count();
            rendered_presentation_.reset();
            trace_presentation(*presentation, applied);
            return;
        }
        applied.candidate_ownerless = candidate_owner == nullptr || owner_binding_fallback;
        candidate_window_.set_page_info(static_cast<int>(current.candidate_page.page_current),
                                        static_cast<int>(current.candidate_page.page_total));
        if (has_flag(current, cxxime::UiSnapshotFlag::kHasPreedit)) {
            std::size_t focused_start = current.focused_preedit_start_bytes;
            std::size_t focused_end = current.focused_preedit_end_bytes;
            if (focused_start == 0 && focused_end == 0) {
                if (current.ime_status.input_mode == cxxime::InputMode::PINYIN) {
                    focused_start = current.converted_prefix_bytes;
                    focused_end = current.preedit_length;
                } else {
                    focused_start = current.preedit_length;
                    focused_end = current.preedit_length;
                }
            }
            candidate_window_.set_preedit(
                packet_text(current.preedit, current.preedit_length, sizeof(current.preedit)),
                static_cast<std::size_t>(current.preedit_cursor),
                static_cast<std::size_t>(current.converted_prefix_bytes),
                focused_start, focused_end,
                (current.preedit_presentation_flags &
                 cxxime::preedit_presentation_flag(
                     cxxime::PreeditPresentationFlag::SyllableBoundaries)) != 0);
        } else {
            candidate_window_.set_preedit({});
        }
        // A guessed caret (or, from older modules, no view window): no skin decorations next to
        // it, which keep clear of the line typed on.
        candidate_window_.set_caret_reliable(current.target_window != 0 &&
                                             (current.caret_flags & cxxime::kUiCaretGuessed) == 0);
        candidate_window_.move_to_caret(applied.caret);
        candidate_window_.set_letter_labels(
            (current.preedit_presentation_flags &
             cxxime::preedit_presentation_flag(cxxime::PreeditPresentationFlag::LetterLabels)) != 0);
        candidate_window_.set_aux_code(
            has_flag(current, cxxime::UiSnapshotFlag::kHasPreedit) ? current.aux_suffix_bytes : 0,
            (current.preedit_presentation_flags &
             cxxime::preedit_presentation_flag(cxxime::PreeditPresentationFlag::AuxError)) != 0);
        const bool has_preedit = has_flag(current, cxxime::UiSnapshotFlag::kHasPreedit);
        candidate_window_.set_corrected_keys(has_preedit ? current.corrected_preedit_start_bytes : 0,
                                             has_preedit ? current.corrected_preedit_end_bytes : 0);
        // Issue #69: the expanded panel of this very session and page; else the plain bar.
        const cxxime::ExpandedCandidateView expanded = expanded_view_for_snapshot(
            applied_expanded_session_, applied_expanded_, shown_expanded_session_,
            shown_expanded_, current.session_id, current.candidate_revision,
            static_cast<int>(current.candidate_page.offset));
        shown_expanded_session_ = current.session_id;
        shown_expanded_ = expanded;
        candidate_window_.set_expanded(expanded);
        // 混输: this session's open line, drawn over the page (the words of a group).
        if (shown_mixed_session_ != current.session_id) shown_mixed_ = {};
        shown_mixed_session_ = current.session_id;
        shown_mixed_ = mixed_view_for_snapshot(applied_mixed_, shown_mixed_, current.candidate_revision);
        candidate_window_.set_mixed(
            shown_mixed_, shown_mixed_.open ? mixed_texts(cxxime::ime_ui_table(current_config_->ui_language))
                                            : cxxime::MixedTexts{});
        candidate_window_.update(cxxime::candidate_page_from_snapshot(current));
        candidate_window_.show();
        applied.candidate_visible = candidate_window_.is_visible();
        if (!applied.candidate_visible) {
            candidate_window_.hide();
            clear_visible_candidate_count();
            rendered_presentation_.reset();
            trace_presentation(*presentation, applied);
            return;
        }
        rendered_presentation_ = presentation;
        store_visible_candidate_count(current);
        trace_presentation(*presentation, applied);
    }

    void trace_presentation(const RoutedPresentation& presentation,
                            const AppliedPresentation& applied) {
        const cxxime::UiPresentationSnapshot& snapshot = presentation.snapshot;
        if (!trace_enabled_.load(std::memory_order_relaxed) ||
            presentation.received_time_100ns == 0) {
            return;
        }

        RECT candidate_rect = {};
        const bool candidate_rect_valid =
            applied.candidate_visible && candidate_window_.get_window_rect(&candidate_rect);
        cxxime::UiPresentationTrace trace;
        trace.private_box = !has_flag(snapshot, cxxime::UiSnapshotFlag::kTypedMayBeLogged);
        const std::uint64_t applied_time_100ns = cxxime::ui_presentation_timestamp_100ns();
        trace.timestamp_100ns = applied_time_100ns;
        trace.server_received_100ns = presentation.received_time_100ns;
        trace.server_queue_us =
            applied_time_100ns >= trace.server_received_100ns
                ? (applied_time_100ns - trace.server_received_100ns) / 10
                : 0;
        trace.session = snapshot.session_id;
        trace.session_generation = snapshot.session_generation;
        trace.target_generation = snapshot.target_generation;
        trace.composition_generation = snapshot.composition_generation;
        trace.immersive_mode =
            has_flag(snapshot, cxxime::UiSnapshotFlag::kImmersiveMode);
        trace.tsf_local_candidate =
            has_flag(snapshot, cxxime::UiSnapshotFlag::kTsfLocalCandidate);
        trace.candidate_ownerless =
            applied.candidate_ownerless && applied.candidate_visible;
        trace.candidate_requested = applied.candidate_requested;
        trace.candidate_visible = applied.candidate_visible;
        trace.source_caret = applied.source_caret;
        trace.caret = applied.caret;
        trace.caret_transformed = applied.caret_transformed;
        trace.candidate_rect = candidate_rect;
        trace.candidate_rect_valid = candidate_rect_valid;
        trace.candidate_dpi = candidate_window_.dpi();
        trace.candidates = snapshot.candidate_page.count;
        trace.preedit_bytes = snapshot.preedit_length;
        cxxime::enqueue_ui_presentation_trace(trace);
    }

    void clear_visible_candidate_count() {
        std::lock_guard<std::mutex> lock(visible_candidate_mutex_);
        visible_candidate_session_id_ = 0;
        visible_candidate_session_generation_ = 0;
        visible_candidate_target_generation_ = 0;
        visible_candidate_composition_generation_ = 0;
        visible_candidate_presentation_generation_ = 0;
        visible_candidate_count_ = 0;
    }

    void store_visible_candidate_count(const cxxime::UiPresentationSnapshot& snapshot) {
        const std::uint32_t visible_count =
            static_cast<std::uint32_t>(candidate_window_.visible_candidate_count());
        if (visible_count == 0) {
            clear_visible_candidate_count();
            return;
        }

        std::lock_guard<std::mutex> lock(visible_candidate_mutex_);
        visible_candidate_session_id_ = snapshot.session_id;
        visible_candidate_session_generation_ = snapshot.session_generation;
        visible_candidate_target_generation_ = snapshot.target_generation;
        visible_candidate_composition_generation_ = snapshot.composition_generation;
        visible_candidate_presentation_generation_ = snapshot.presentation_generation;
        visible_candidate_count_ = visible_count;
    }

    void consume_pending_updates() {
        std::shared_ptr<const cxxime::Config> config;
        std::optional<RoutedPresentation> snapshot;
        std::uint64_t config_revision = 0;
        std::uint64_t presentation_revision = 0;
        std::uint64_t candidate_placement_cycle = 0;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            ResetEvent(update_event_);
            config = pending_config_;
            snapshot = pending_snapshot_;
            config_revision = config_revision_;
            presentation_revision = presentation_revision_;
            candidate_placement_cycle = pending_candidate_placement_cycle_;
            // The view of the session the snapshot shows (none: the panel off for it).
            applied_expanded_session_ = snapshot ? snapshot->snapshot.session_id : 0;
            const auto found = pending_expanded_.find(
                static_cast<std::uint32_t>(applied_expanded_session_));
            applied_expanded_ = found != pending_expanded_.end() ? found->second
                                                                 : cxxime::ExpandedCandidateView{};
            const auto mixed = pending_mixed_.find(static_cast<std::uint32_t>(applied_expanded_session_));
            applied_mixed_ = mixed != pending_mixed_.end() ? mixed->second : cxxime::MixedView{};
        }
        const bool config_changed = config_revision != applied_config_revision_;
        // Window geometry callbacks must not reconcile against the previous target
        // while configuration or presentation for a new target is being applied.
        applying_presentation_ = true;
        if (config_changed) {
            apply_config(config);
            applied_config_revision_ = config_revision;
        }
        if (config_changed || presentation_revision != applied_presentation_revision_) {
            apply_presentation(snapshot, candidate_placement_cycle);
            applied_presentation_revision_ = presentation_revision;
        }
        applying_presentation_ = false;
    }

    void run() {
        const DPI_AWARENESS_CONTEXT previous_dpi_context =
            SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        const HRESULT com_result = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        std::shared_ptr<const cxxime::Config> initial_config;
        std::uint64_t initial_config_revision = 0;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            initial_config = pending_config_;
            initial_config_revision = config_revision_;
        }

        const bool candidate_created =
            initial_config && candidate_window_.create(nullptr, *initial_config);
        if (candidate_created) {
            configure_window_callbacks();
            candidate_window_.hide();
            apply_config(initial_config);
            applied_config_revision_ = initial_config_revision;
        }

        {
            std::lock_guard<std::mutex> lock(mutex_);
            initialization_succeeded_ = candidate_created;
            initialized_ = true;
        }
        initialized_cv_.notify_all();

        if (candidate_created) {
            HANDLE handles[] = {stop_event_, update_event_};
            bool stopping = false;
            while (!stopping) {
                const DWORD result =
                    MsgWaitForMultipleObjects(2, handles, FALSE, INFINITE, QS_ALLINPUT);
                if (result == WAIT_OBJECT_0) {
                    stopping = true;
                } else if (result == WAIT_OBJECT_0 + 1) {
                    consume_pending_updates();
                } else if (result == WAIT_OBJECT_0 + 2) {
                    MSG message;
                    while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
                        if (message.message == WM_QUIT) {
                            stopping = true;
                            break;
                        }
                        TranslateMessage(&message);
                        DispatchMessageW(&message);
                    }
                } else {
                    stopping = true;
                }
            }
        }

        candidate_window_.destroy();
        current_config_.reset();
        if (SUCCEEDED(com_result)) {
            CoUninitialize();
        }
        if (previous_dpi_context) {
            SetThreadDpiAwarenessContext(previous_dpi_context);
        }
    }

    std::mutex mutex_;
    std::condition_variable initialized_cv_;
    bool running_ = false;
    bool initialized_ = false;
    bool initialization_succeeded_ = false;
    std::atomic<bool> trace_enabled_{false};
    HANDLE stop_event_ = nullptr;
    HANDLE update_event_ = nullptr;
    std::thread thread_;
    CommandHandler command_handler_;
    std::shared_ptr<const cxxime::Config> pending_config_;
    std::shared_ptr<const cxxime::Config> current_config_;
    std::optional<RoutedPresentation> pending_snapshot_;
    std::optional<RoutedPresentation> rendered_presentation_;
    // Issue #69: each session's latest expanded panel (set_expanded_view; under mutex_; only
    // sessions with the panel on) and the one applied (UI thread).
    std::unordered_map<std::uint32_t, cxxime::ExpandedCandidateView> pending_expanded_;
    std::uint64_t applied_expanded_session_ = 0;
    cxxime::ExpandedCandidateView applied_expanded_;
    // The one the window draws now (expanded_view_for_snapshot; UI thread).
    std::uint64_t shown_expanded_session_ = 0;
    cxxime::ExpandedCandidateView shown_expanded_;
    // 混输: each session's open line (set_mixed_view; under mutex_).
    std::unordered_map<std::uint32_t, cxxime::MixedView> pending_mixed_;
    // The one of the snapshot's session and the one the window draws (mixed_view_for_snapshot; UI thread).
    cxxime::MixedView applied_mixed_;
    std::uint64_t shown_mixed_session_ = 0;
    cxxime::MixedView shown_mixed_;
    bool applying_presentation_ = false;
    std::uint64_t config_revision_ = 1;
    std::uint64_t presentation_revision_ = 0;
    std::uint64_t applied_config_revision_ = 0;
    std::uint64_t applied_presentation_revision_ = 0;
    std::uint64_t pending_router_revision_ = 0;
    std::uint64_t pending_candidate_placement_cycle_ = 0;
    std::uint64_t applied_candidate_placement_cycle_ = 0;
    mutable std::mutex visible_candidate_mutex_;
    std::uint64_t visible_candidate_session_id_ = 0;
    std::uint64_t visible_candidate_session_generation_ = 0;
    std::uint64_t visible_candidate_target_generation_ = 0;
    std::uint64_t visible_candidate_composition_generation_ = 0;
    std::uint64_t visible_candidate_presentation_generation_ = 0;
    std::uint32_t visible_candidate_count_ = 0;
    cxxime::CandidateWindow candidate_window_;

};

UiPresentationController::UiPresentationController()
    : impl_(new Impl()) {}

UiPresentationController::~UiPresentationController() = default;

bool UiPresentationController::start(const std::shared_ptr<const cxxime::Config>& config,
                                     CommandHandler command_handler) {
    return impl_->start(config, std::move(command_handler));
}

void UiPresentationController::stop() { impl_->stop(); }

void UiPresentationController::present(cxxime::UiEndpointId endpoint,
                                       const cxxime::UiPresentationSnapshot* snapshot,
                                       std::uint64_t candidate_placement_cycle,
                                       std::uint64_t router_revision) {
    impl_->present(endpoint, snapshot, candidate_placement_cycle, router_revision);
}

void UiPresentationController::update_config(const std::shared_ptr<const cxxime::Config>& config) {
    impl_->update_config(config);
}

bool UiPresentationController::make_command(std::uint32_t session_id, cxxime::UiCommandType type,
                                            cxxime::UiEndpointId* endpoint,
                                            cxxime::UiCommand* command) const {
    return impl_->make_command(session_id, type, endpoint, command);
}

void UiPresentationController::add_glosses(
    const std::vector<std::pair<std::string, std::string>>& glosses) {
    impl_->add_glosses(glosses);
}

bool fill_expanded_glosses(cxxime::ExpandedCandidateView& view,
                           const std::vector<std::pair<std::string, std::string>>& glosses) {
    const int row = cxxime::expanded_view_highlight_row(view);
    if (row < 0) return false;
    bool filled = false;
    const std::size_t count = (std::min)(view.cells.size(), view.places.size());
    for (std::size_t i = 0; i < count; ++i) {
        cxxime::Candidate& cell = view.cells[i];
        if (view.places[i].row != row || !cell.gloss.empty()) continue;
        for (const auto& [source, translation] : glosses) {
            if (source != cell.text || translation.empty()) continue;
            cell.gloss = translation;
            filled = true;
            break;
        }
    }
    return filled;
}

cxxime::ExpandedCandidateView expanded_view_for_snapshot(
    std::uint64_t latest_session, const cxxime::ExpandedCandidateView& latest,
    std::uint64_t shown_session, const cxxime::ExpandedCandidateView& shown,
    std::uint64_t snapshot_session, std::uint64_t snapshot_revision, int page_offset) {
    if (latest_session != snapshot_session) return {};
    cxxime::ExpandedCandidateView view = latest;
    if (view.candidate_revision != 0 && view.candidate_revision != snapshot_revision &&
        shown_session == snapshot_session && shown.candidate_revision == snapshot_revision) {
        view = shown;  // the client's snapshot for `latest` has not come yet
    }
    const bool own_page = view.row0_offset == page_offset &&
                          (view.candidate_revision == 0 ||
                           view.candidate_revision == snapshot_revision);
    if (view.open && !own_page) {
        cxxime::ExpandedCandidateView closed;
        closed.revision = view.revision;
        closed.candidate_revision = view.candidate_revision;
        closed.allowed = view.allowed;
        closed.expandable = view.expandable;
        view = closed;
    }
    return view;
}

cxxime::MixedView mixed_view_for_snapshot(const cxxime::MixedView& latest, const cxxime::MixedView& shown,
                                          std::uint64_t snapshot_revision) {
    if (latest.open && (latest.candidate_revision == 0 || latest.candidate_revision == snapshot_revision)) return latest;
    if (shown.open && shown.candidate_revision == snapshot_revision) return shown;
    return {};
}

cxxime::MixedTexts mixed_texts_from(const std::string& json_text) {
    const nlohmann::json table = nlohmann::json::parse(json_text, nullptr, false);
    cxxime::MixedTexts texts;
    const auto read = [&](const char* key, std::wstring* text) {
        if (!table.is_object()) return;
        const auto found = table.find(key);
        if (found != table.end() && found->is_string()) *text = wide(found->get<std::string>());
    };
    read("mixed.hint_convert", &texts.convert);
    read("mixed.hint_commit", &texts.commit);
    read("mixed.hint_change", &texts.change);
    read("mixed.hint_correct", &texts.correct);
    read("mixed.hint_letters", &texts.letters);
    read("mixed.hint_done", &texts.done);
    read("mixed.hint_cancel", &texts.cancel);
    read("mixed.notice_loading", &texts.loading);
    read("mixed.notice_not_used", &texts.not_used);
    read("mixed.notice_starting", &texts.starting);
    return texts;
}

void UiPresentationController::set_expanded_view(std::uint32_t session_id,
                                                 const cxxime::ExpandedCandidateView& view) {
    impl_->set_expanded_view(session_id, view);
}

void UiPresentationController::set_mixed_view(std::uint32_t session_id, const cxxime::MixedView& view) {
    impl_->set_mixed_view(session_id, view);
}

std::uint32_t UiPresentationController::visible_candidate_count(
    std::uint32_t session_id, const cxxime::CandidateUiContext& context) const {
    return impl_->visible_candidate_count(session_id, context);
}
