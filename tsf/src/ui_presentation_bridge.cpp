// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#include "text_service.h"

#include <algorithm>
#include <cstring>
#include <new>

#include <cxxime/candidate_window.h>
#include <cxxime/ime_menu.h>
#include <cxxime/popups/indicator_menu.h>
#include <cxxime/popups/language_notice.h>
#include <cxxime/popups/popups.h>
#include <cxxime/window_position.h>

#include "config_coordinator.h"

namespace {

constexpr std::size_t kMaxPendingUiCommands = 64;

bool has_flag(const cxxime::UiPresentationSnapshot& snapshot, cxxime::UiSnapshotFlag flag) {
    return (snapshot.flags & cxxime::ui_snapshot_flag(flag)) != 0;
}

cxxime::UiOwnership ui_ownership(cxxime_tsf::CandidateOwnership ownership) {
    switch (ownership) {
    case cxxime_tsf::CandidateOwnership::kExternal:
        return cxxime::UiOwnership::kExternal;
    case cxxime_tsf::CandidateOwnership::kHost:
        return cxxime::UiOwnership::kHost;
    case cxxime_tsf::CandidateOwnership::kNone:
    default:
        return cxxime::UiOwnership::kNone;
    }
}

// What the field cannot hold is left out, from a character on.
void copy_packet_text(char* destination, std::size_t capacity, std::uint32_t* length,
                      const std::string& source) {
    std::size_t copied = (std::min)(capacity, source.size());
    while (copied > 0 && copied < source.size() &&
           (static_cast<unsigned char>(source[copied]) & 0xc0) == 0x80) {
        --copied;
    }
    if (copied > 0) {
        std::memcpy(destination, source.data(), copied);
    }
    *length = static_cast<std::uint32_t>(copied);
}

// By UAC, above the user's other programs and zhiyi-server. Without UAC, or for the built-in Administrator, all of them
// are elevated alike (TokenElevationTypeDefault).
bool current_process_is_elevated() {
    static const bool elevated = []() {
        HANDLE token = nullptr;
        if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
            return false;
        }

        TOKEN_ELEVATION_TYPE type = TokenElevationTypeDefault;
        DWORD returned_size = 0;
        const bool result = GetTokenInformation(token, TokenElevationType, &type, sizeof(type),
                                                &returned_size) != FALSE &&
            type == TokenElevationTypeFull;
        CloseHandle(token);
        return result;
    }();
    return elevated;
}

} // namespace

// The server's window cannot stand over an immersive program's or an elevated one's.
bool TextService::_draws_candidate_window() const {
    return is_immersive_mode() || current_process_is_elevated();
}

// Not in an elevated program: the server's popups stay there as they always were.
bool TextService::_draws_popups() const { return is_immersive_mode(); }

HWND TextService::_local_window_owner() const {
    const HWND view = reinterpret_cast<HWND>(_effectiveEditTarget.view_window);
    const HWND owner = IsWindow(view) ? view : GetFocus();
    return IsWindow(owner) ? owner : nullptr;
}

void TextService::_show_local_language_notice(const cxxime::ImeStatus& status) {
    const HWND owner = _local_window_owner();
    if (!owner) {
        _localLanguageNotice.reset();
        return;
    }
    if (!_localLanguageNotice) _localLanguageNotice.reset(new (std::nothrow) cxxime::LanguageNotice());
    if (!_localLanguageNotice) return;
    // The caret goes by the owner, as the candidate window's: the view's own window may be gone.
    _localLanguageNotice->show(owner, owner, _languageNotice.caret, cxxime::ime_status_language(status), _config,
                               _languageNotice.since);
}

bool TextService::_present_local_candidate_window(const cxxime::CandidatePresentationPage& page,
                                                  int page_current, int page_total,
                                                  const std::string& preedit,
                                                  std::size_t preedit_cursor,
                                                  const RECT& caret) {
    if (_localCandidateWindow &&
        _localCandidatePlacementTargetGeneration != _uiTargetGeneration) {
        _localCandidateWindow->reset_placement();
    }
    _localCandidatePlacementTargetGeneration = _uiTargetGeneration;
    const HWND owner = _local_window_owner();
    if (!owner) {
        return false;
    }

    if (!_localCandidateWindow) {
        _localCandidateWindow = std::make_unique<cxxime::CandidateWindow>();
        if (!_localCandidateWindow->create(owner, _config) ||
            !_localCandidateWindow->owner_matches(owner)) {
            _localCandidateWindow.reset();
            return false;
        }
        _localCandidateWindow->set_candidate_selection_callback(
            [this](std::size_t index) {
                select_candidate_from_ui(
                    static_cast<UINT>(index), _candidatePresentation.candidate_revision());
            });
        _localCandidateWindow->set_page_callback(
            [this](cxxime::CandidatePageDirection direction) {
                navigate_candidate_page_from_ui(
                    direction == cxxime::CandidatePageDirection::Previous);
            });
        _localCandidateWindow->set_expanded_selection_callback([this](std::size_t index) {
            select_global_candidate_from_ui(static_cast<uint32_t>(index),
                                            _candidatePresentation.candidate_revision());
        });
        _localCandidateWindow->set_expanded_action_callback(
            [this](cxxime::ExpandedPanelAction action) { expanded_panel_from_ui(action); });
        _localCandidateWindow->set_layout_changed_callback([this]() {
            if (!_localCandidateWindow || !_localCandidateWindow->is_visible() ||
                _candidatePresentation.presenter() !=
                    cxxime_tsf::CandidatePresenter::kLocal) {
                return;
            }
            _candidatePresentation.set_local_visible_candidate_count(
                static_cast<std::size_t>(
                    _localCandidateWindow->visible_candidate_count()));
        });
    } else if (!_localCandidateWindow->ensure_created(owner)) {
        return false;
    }

    // The layout orientation is configuration state. Apply it on every presentation: the local
    // fallback window never goes through the server's set_layout call, so without this it would
    // keep CandidateWindow's default horizontal layout no matter what the settings say.
    _localCandidateWindow->set_layout(_config.layout);
    _localCandidateWindow->set_page_info(page_current, page_total);
    _localCandidateWindow->set_preedit(
        preedit, preedit_cursor, _candidatePresentation.converted_prefix_bytes(),
        _candidatePresentation.focused_preedit_start(),
        _candidatePresentation.focused_preedit_end(),
        _candidatePresentation.has_syllable_boundaries());
    _localCandidateWindow->set_caret_reliable(!_caret_is_guess());
    // As the server does: the caret of a program that is not aware of the screen's scale.
    RECT physical_caret = caret;
    cxxime::logical_screen_rect_to_physical(owner, caret, &physical_caret);
    _localCandidateWindow->move_to_caret(physical_caret);
    _localCandidateWindow->set_letter_labels(_candidatePresentation.letter_labels());
    _localCandidateWindow->set_aux_code(_candidatePresentation.aux_suffix_bytes(),
                                        _candidatePresentation.aux_error());
    _localCandidateWindow->set_corrected_keys(_candidatePresentation.corrected_keys());
    // 混输's line and the expanded panel, if they came with this page (0: they go with any).
    const auto of_this_page = [&](std::uint64_t revision) {
        return revision == 0 || revision == _candidatePresentation.candidate_revision();
    };
    cxxime::ExpandedCandidateView expanded = _localView.expanded;
    if (!of_this_page(expanded.candidate_revision) || expanded.row0_offset != page.page_offset) {
        expanded = {};
        expanded.allowed = _localView.expanded.allowed;  // the bar keeps the button's room
    }
    _localCandidateWindow->set_expanded(expanded);
    _localCandidateWindow->set_mixed(
        of_this_page(_localView.mixed.candidate_revision) ? _localView.mixed : cxxime::MixedView{}, _localView.texts);
    _localCandidateWindow->update(page);
    _localCandidateWindow->show();
    if (!_localCandidateWindow->is_visible()) {
        return false;
    }
    const HWND window = _localCandidateWindow->native_handle();
    if (_announcedCandidateWindow != window && _draws_popups()) {  // for accessibility, as PopupWindow does
        NotifyWinEvent(EVENT_OBJECT_IME_SHOW, window, OBJID_WINDOW, CHILDID_SELF);
        _announcedCandidateWindow = window;
    }
    _candidatePresentation.set_presenter(cxxime_tsf::CandidatePresenter::kLocal);
    _candidatePresentation.set_local_visible_candidate_count(
        static_cast<std::size_t>(_localCandidateWindow->visible_candidate_count()));
    return true;
}

void TextService::_hide_local_candidate_window() {
    _candidatePresentation.set_local_visible_candidate_count(0);
    if (_localCandidateWindow) {
        _localCandidateWindow->hide();
    }
    if (_announcedCandidateWindow) {
        NotifyWinEvent(EVENT_OBJECT_IME_HIDE, _announcedCandidateWindow, OBJID_WINDOW, CHILDID_SELF);
        _announcedCandidateWindow = nullptr;
    }
}

bool TextService::_start_ui_presentation_channel() {
    if (_uiChannel.is_running()) {
        return true;
    }
    if (!_configWindow) {
        return false;
    }
    return _uiChannel.start(
        [this](const cxxime::UiCommand& command) { _queue_ui_command(command); });
}

void TextService::_stop_ui_presentation_channel() {
    _hide_local_candidate_window();
    _localLanguageNotice.reset();
    _hide_popups();
    _popups.reset();
    _indicatorMenu.reset();
    _stop_input_indicator_refresh_retry();
    _uiChannel.stop();
    std::lock_guard<std::mutex> lock(_uiCommandMutex);
    _uiCommands.clear();
    _pendingInputIndicatorRefreshCommand.reset();
    _pendingPopupsCommand.reset();
}

void TextService::_publish_ui_presentation() {
    if (!_uiChannel.is_running() || _sessionId == 0 || _uiSessionGeneration == 0) {
        return;
    }
    if (_uiPresentationBatchDepth != 0) {
        _uiPresentationPublishPending = true;
        return;
    }

    cxxime::UiPresentationSnapshot snapshot;
    snapshot.session_id = _sessionId;
    snapshot.session_generation = _uiSessionGeneration;
    snapshot.target_generation = _uiTargetGeneration;
    snapshot.composition_generation = _candidatePresentation.generation();
    snapshot.ownership = ui_ownership(_candidatePresentation.ownership());
    {
        std::lock_guard<std::mutex> lock(_lastImeStatusMutex);
        snapshot.ime_status = _shown_status(_lastImeStatus);
    }

    if (_composing) {
        snapshot.flags |= cxxime::ui_snapshot_flag(cxxime::UiSnapshotFlag::kComposing);
    }
    if (is_immersive_mode()) {
        snapshot.flags |= cxxime::ui_snapshot_flag(cxxime::UiSnapshotFlag::kImmersiveMode);
    }
    snapshot.target_window = _effectiveEditTarget.view_window;

    if (cxxime_tsf::is_valid_caret_rect(_caretRect)) {
        snapshot.caret = _caretRect;
        snapshot.flags |= cxxime::ui_snapshot_flag(cxxime::UiSnapshotFlag::kHasCaret);
        if (_caret_is_guess()) snapshot.caret_flags |= cxxime::kUiCaretGuessed;
    }

    // A line of 混输 can be longer than the packet's preedit: every offset stays inside what is sent.
    const auto in_preedit = [&snapshot](std::size_t offset) {
        return static_cast<std::uint32_t>(
            (std::min)(offset, static_cast<std::size_t>(snapshot.preedit_length)));
    };
    const std::string& preedit = _candidatePresentation.popup_preedit();
    if (!preedit.empty()) {
        copy_packet_text(snapshot.preedit, sizeof(snapshot.preedit), &snapshot.preedit_length,
                         preedit);
        snapshot.preedit_cursor = in_preedit(_candidatePresentation.popup_preedit_cursor());
        snapshot.flags |= cxxime::ui_snapshot_flag(cxxime::UiSnapshotFlag::kHasPreedit);
    }

    const cxxime::CandidatePresentationPage& page = _candidatePresentation.page();
    snapshot.candidate_page.count = static_cast<std::uint32_t>(
        (std::min)(page.items.size(), static_cast<std::size_t>(cxxime::kCandidateCapacity)));
    snapshot.candidate_page.offset = static_cast<std::uint32_t>((std::max)(0, page.page_offset));
    const int returned_end = page.page_offset + static_cast<int>(snapshot.candidate_page.count);
    snapshot.candidate_known_count = static_cast<std::uint32_t>(
        (std::max)(page.extent.known_count, returned_end));
    snapshot.candidate_extent_state = page.extent.state;
    snapshot.candidate_extent_complete = page.extent.complete ? 1u : 0u;
    snapshot.candidate_page.total = static_cast<std::uint32_t>((std::max)(
        0, cxxime::legacy_candidate_total(page.extent, returned_end)));
    snapshot.candidate_page.highlighted =
        snapshot.candidate_page.count == 0
            ? 0
            : static_cast<std::uint32_t>(
                (std::max)(0, (std::min)(page.highlighted,
                                         static_cast<int>(snapshot.candidate_page.count - 1))));
    snapshot.candidate_page.page_current =
        static_cast<std::uint32_t>((std::max)(1, _candidatePresentation.page_current()));
    snapshot.candidate_page.page_total = static_cast<std::uint32_t>(
        (std::max)(snapshot.candidate_page.page_current,
                   static_cast<std::uint32_t>((std::max)(1, _candidatePresentation.page_total()))));
    for (std::uint32_t index = 0; index < snapshot.candidate_page.count; ++index) {
        const cxxime::CandidatePresentationItem& candidate = page.items[index];
        cxxime::UiCandidate& target = snapshot.candidate_page.candidates[index];
        if (candidate.recommended) snapshot.candidate_recommended_mask |= 1u << index;
        if (candidate.learned) snapshot.candidate_learned_mask |= 1u << index;
        copy_packet_text(target.text, sizeof(target.text), &target.text_length, candidate.text);
        // Short hints (Wubi codes) fit the hint field; the full text goes to the comments.
        if (candidate.hint.size() <= sizeof(target.hint)) {
            copy_packet_text(target.hint, sizeof(target.hint), &target.hint_length, candidate.hint);
        }
        cxxime::UiCandidateComment& comment = snapshot.candidate_comments[index];
        std::string full = candidate.hint;
        if (full.size() > sizeof(comment.text)) {
            std::size_t end = sizeof(comment.text);
            while (end > 0 && (static_cast<unsigned char>(full[end]) & 0xc0) == 0x80) --end;
            full.resize(end);
        }
        copy_packet_text(comment.text, sizeof(comment.text), &comment.length, full);
        cxxime::UiCandidateGloss& gloss = snapshot.candidate_glosses[index];
        const std::string fitted = cxxime::fit_candidate_gloss(candidate.gloss, sizeof(gloss.text));
        copy_packet_text(gloss.text, sizeof(gloss.text), &gloss.length, fitted);
    }
    if (snapshot.candidate_page.count != 0) {
        snapshot.flags |= cxxime::ui_snapshot_flag(cxxime::UiSnapshotFlag::kHasCandidates);
    }
    snapshot.candidate_revision = _candidatePresentation.candidate_revision();
    snapshot.converted_prefix_bytes = in_preedit(_candidatePresentation.converted_prefix_bytes());
    snapshot.focused_preedit_start_bytes = in_preedit(_candidatePresentation.focused_preedit_start());
    snapshot.focused_preedit_end_bytes = in_preedit(_candidatePresentation.focused_preedit_end());
    snapshot.preedit_presentation_flags = _candidatePresentation.has_syllable_boundaries()
            ? cxxime::preedit_presentation_flag(
                cxxime::PreeditPresentationFlag::SyllableBoundaries)
            : 0;
    if (_candidatePresentation.letter_labels()) {
        snapshot.preedit_presentation_flags |=
            cxxime::preedit_presentation_flag(cxxime::PreeditPresentationFlag::LetterLabels);
    }
    // F1 aux codes: the popup preedit's suffix (drawn apart) and the error state (no highlight).
    const std::size_t aux_suffix_bytes = _candidatePresentation.aux_suffix_bytes();
    if (aux_suffix_bytes != 0 && snapshot.preedit_length >= snapshot.converted_prefix_bytes &&
        aux_suffix_bytes <= snapshot.preedit_length - snapshot.converted_prefix_bytes) {
        snapshot.aux_suffix_bytes = static_cast<std::uint32_t>(aux_suffix_bytes);
        snapshot.preedit_presentation_flags |=
            cxxime::preedit_presentation_flag(cxxime::PreeditPresentationFlag::AuxSuffix);
    }
    if (_candidatePresentation.aux_error()) {
        snapshot.preedit_presentation_flags |=
            cxxime::preedit_presentation_flag(cxxime::PreeditPresentationFlag::AuxError);
    }
    // Next words before an arrow key: the page has no highlight (candidate_page.highlighted stays 0).
    if (snapshot.candidate_page.count != 0 && page.highlighted < 0) {
        snapshot.preedit_presentation_flags |=
            cxxime::preedit_presentation_flag(cxxime::PreeditPresentationFlag::NoHighlight);
    }
    // Issue #64: the faded keys of the popup preedit.
    cxxime::put_corrected_keys(cxxime::key_ranges_within(_candidatePresentation.corrected_keys(), 0, snapshot.preedit_length),
                               &snapshot);

    bool candidate_visible = snapshot.ownership == cxxime::UiOwnership::kExternal &&
                             _candidatePresentation.should_show_external_window(_composing || _predicting) &&
                             has_flag(snapshot, cxxime::UiSnapshotFlag::kHasCaret);
    if (candidate_visible) {
        const bool was_pending = _candidatePresentation.caret_jump_pending();
        snapshot.caret = _candidatePresentation.display_caret(
            _candidate_anchor_rect(), _caretSampleSerial, _uiTargetGeneration,
            cxxime_tsf::CandidatePresentation::Clock::now());
        const bool jump_pending = _candidatePresentation.caret_jump_pending();
        if (!was_pending && jump_pending) {
            trace_caret_event("jump_hold", "stabilizer", true, &_caretRect, S_FALSE, true);
        } else if (was_pending && !jump_pending) {
            if (_candidatePresentation.caret_jump_filtered()) {
                trace_caret_event("jump_filtered", "stabilizer", true, &snapshot.caret, S_OK,
                                true);
            } else {
                trace_caret_event("jump_confirm", "stabilizer", true, &snapshot.caret, S_OK,
                                true);
            }
        }
        if (was_pending != jump_pending) {
            _update_state_poll_timer();
        }
        candidate_visible = _candidatePresentation.caret_ready_to_show();
        if (candidate_visible) {
            snapshot.flags |= cxxime::ui_snapshot_flag(cxxime::UiSnapshotFlag::kCandidateVisible);
        }
    }
    const bool local_candidate_visible =
        candidate_visible && _draws_candidate_window() &&
        _present_local_candidate_window(
            page, static_cast<int>(snapshot.candidate_page.page_current),
            static_cast<int>(snapshot.candidate_page.page_total),
            _candidatePresentation.popup_preedit(),
            _candidatePresentation.popup_preedit_cursor(), snapshot.caret);
    if (local_candidate_visible) {
        snapshot.flags |=
            cxxime::ui_snapshot_flag(cxxime::UiSnapshotFlag::kTsfLocalCandidate);
        snapshot.local_candidate_window =
            reinterpret_cast<std::uint64_t>(_localCandidateWindow->native_handle());
    } else if (snapshot.ownership == cxxime::UiOwnership::kHost) {
        _hide_local_candidate_window();
        _candidatePresentation.set_presenter(cxxime_tsf::CandidatePresenter::kHost);
    } else if (candidate_visible) {
        _hide_local_candidate_window();
        _candidatePresentation.set_presenter(cxxime_tsf::CandidatePresenter::kServer);
    } else {
        _hide_local_candidate_window();
        _candidatePresentation.set_presenter(cxxime_tsf::CandidatePresenter::kNone);
    }
    const bool notice_visible = !candidate_visible && _language_notice_wanted() && !IsRectEmpty(&_languageNotice.caret);
    if (notice_visible && _draws_popups()) {
        _show_local_language_notice(snapshot.ime_status);
    } else if (_localLanguageNotice) {
        _localLanguageNotice->hide();
    } else if (notice_visible) {
        snapshot.language_notice_tick = _languageNotice.since;
        snapshot.language_notice_caret = _languageNotice.caret;
    }
    snapshot.presentation_generation = _candidatePresentation.presentation_generation();
    if (_typedMayBeLogged) {
        snapshot.flags |= cxxime::ui_snapshot_flag(cxxime::UiSnapshotFlag::kTypedMayBeLogged);
    }
    const cxxime::DiagnosticTraceMode trace_mode = _config.diagnostics.trace_mode;
    if (trace_mode == cxxime::DiagnosticTraceMode::kNormal ||
        trace_mode == cxxime::DiagnosticTraceMode::kVerbose) {
        _enqueue_ui_presentation_trace(snapshot);
    }
    _uiChannel.publish_latest(snapshot);
}

void TextService::_publish_ui_session_ended() {
    _hide_local_candidate_window();
    if (_localLanguageNotice) _localLanguageNotice->hide();
    _hide_popups();
    _hide_indicator_menu();
    if (_localCandidateWindow) {
        _localCandidateWindow->reset_placement();
    }
    _localCandidatePlacementTargetGeneration = 0;
    if (!_uiChannel.is_running() || _sessionId == 0 || _uiSessionGeneration == 0) {
        return;
    }
    cxxime::UiPresentationSnapshot snapshot;
    snapshot.session_id = _sessionId;
    snapshot.session_generation = _uiSessionGeneration;
    snapshot.target_generation = _uiTargetGeneration;
    snapshot.composition_generation = _candidatePresentation.generation();
    snapshot.presentation_generation = _candidatePresentation.presentation_generation();
    snapshot.flags = cxxime::ui_snapshot_flag(cxxime::UiSnapshotFlag::kSessionEnded);
    _uiChannel.publish_latest(snapshot);
}

void TextService::_queue_ui_command(const cxxime::UiCommand& command) {
    {
        std::lock_guard<std::mutex> lock(_uiCommandMutex);
        if (command.type == cxxime::UiCommandType::kRefreshInputIndicator) {
            _pendingInputIndicatorRefreshCommand = command;
        } else if (command.type == cxxime::UiCommandType::kPopupsChanged) {
            _pendingPopupsCommand = command;  // many are one question
        } else {
            if (_uiCommands.size() >= kMaxPendingUiCommands) {
                return;
            }
            _uiCommands.push_back(command);
        }
    }
    if (_configWindow) {
        PostMessageW(_configWindow, cxxime_tsf::WM_CXXIME_UI_COMMAND, 0, 0);
    }
}

bool TextService::_is_current_ui_command(const cxxime::UiCommand& command) const {
    if (!_activated || command.session_id != _sessionId ||
        command.session_generation != _uiSessionGeneration) {
        return false;
    }
    if (cxxime::is_session_command(command.type)) {
        return command.target_generation == 0 && command.composition_generation == 0 &&
               command.presentation_generation == 0;
    }
    if (command.target_generation != _uiTargetGeneration) {
        return false;
    }
    switch (command.type) {
    case cxxime::UiCommandType::kSelectCandidate:
    case cxxime::UiCommandType::kSelectGlobalCandidate:
    case cxxime::UiCommandType::kExpandedPanel:
    case cxxime::UiCommandType::kPagePrevious:
    case cxxime::UiCommandType::kPageNext:
        return command.composition_generation == _candidatePresentation.generation() &&
               command.presentation_generation ==
                   _candidatePresentation.presentation_generation() &&
               ((command.type != cxxime::UiCommandType::kSelectCandidate &&
                 command.type != cxxime::UiCommandType::kSelectGlobalCandidate) ||
                command.candidate_revision == _candidatePresentation.candidate_revision()) &&
               _candidatePresentation.presenter() ==
                   cxxime_tsf::CandidatePresenter::kServer;
    case cxxime::UiCommandType::kCommitComposition:
    case cxxime::UiCommandType::kCancelComposition:
    // A refresh for the presentation shown (a key since then brought newer candidates). With no
    // composition it is the next words after a commit (the server answers with none when a key
    // since has ended them): taken whatever the key-up of the committing key changed meanwhile.
    case cxxime::UiCommandType::kRefreshCandidates:
        return !_composing ||
               (command.composition_generation == _candidatePresentation.generation() &&
                command.presentation_generation ==
                    _candidatePresentation.presentation_generation());
    default:
        return true;
    }
}

void TextService::_handle_ui_command(const cxxime::UiCommand& command) {
    if (!_is_current_ui_command(command)) {
        if (command.type == cxxime::UiCommandType::kRefreshCandidates) {
            char detail[160] = {};
            snprintf(detail, sizeof(detail), "refresh dropped target=%llu/%llu composing=%d",
                     static_cast<unsigned long long>(command.target_generation),
                     static_cast<unsigned long long>(_uiTargetGeneration), _composing ? 1 : 0);
            _enqueue_event_trace("ui_command", detail);
        }
        return;
    }

    cxxime::IPCResponse response = {};
    switch (command.type) {
    case cxxime::UiCommandType::kSelectCandidate:
        select_candidate_from_ui(command.candidate_index, command.candidate_revision);
        break;
    case cxxime::UiCommandType::kSelectGlobalCandidate:
        select_global_candidate_from_ui(command.candidate_index, command.candidate_revision);
        break;
    case cxxime::UiCommandType::kExpandedPanel:
        expanded_panel_from_ui(static_cast<cxxime::ExpandedPanelAction>(command.value));
        break;
    case cxxime::UiCommandType::kPagePrevious:
        navigate_candidate_page_from_ui(true);
        break;
    case cxxime::UiCommandType::kPageNext:
        navigate_candidate_page_from_ui(false);
        break;
    case cxxime::UiCommandType::kSwitchInputMode:
        if (_ensure_ipc_session() &&
            _client.switch_input_mode(_sessionId, static_cast<cxxime::InputMode>(command.value),
                                      response) &&
            response.status == cxxime::IPCStatus::OK) {
            _apply_method_answer(response);
        }
        break;
    case cxxime::UiCommandType::kOpenDictionary:
        _handle_ime_menu_command(cxxime::ImeMenuCommand::kDictionary);
        break;
    case cxxime::UiCommandType::kOpenAbout:
        _handle_ime_menu_command(cxxime::ImeMenuCommand::kAbout);
        break;
    case cxxime::UiCommandType::kRefreshInputIndicator:
        _inputIndicatorRefreshRetryCount = 0;
        _stop_input_indicator_refresh_retry();
        _refresh_input_indicator();
        return;
    case cxxime::UiCommandType::kPopupsChanged:
        if (_draws_popups()) _ask_popups(cxxime::PopupId::kCorrection, {});
        return;
    case cxxime::UiCommandType::kCommitComposition:
        finalize_exact_candidate_ui_from_tsf();
        break;
    case cxxime::UiCommandType::kCancelComposition:
        _AbortComposition();
        break;
    case cxxime::UiCommandType::kRefreshCandidates:
        refresh_candidates_from_server();
        break;
    case cxxime::UiCommandType::kApplyCorrection:
        _ask_correction(VK_RETURN);
        break;
    case cxxime::UiCommandType::kNone:
        break;
    }
    _publish_ui_presentation();
}

void TextService::_drain_ui_commands() {
    std::deque<cxxime::UiCommand> commands;
    std::optional<cxxime::UiCommand> indicator_refresh, popups_changed;
    {
        std::lock_guard<std::mutex> lock(_uiCommandMutex);
        commands.swap(_uiCommands);
        indicator_refresh.swap(_pendingInputIndicatorRefreshCommand);
        popups_changed.swap(_pendingPopupsCommand);
    }
    if (indicator_refresh) {
        _handle_ui_command(*indicator_refresh);
    }
    if (popups_changed) {
        _handle_ui_command(*popups_changed);
    }
    for (const cxxime::UiCommand& command : commands) {
        _handle_ui_command(command);
    }
}
