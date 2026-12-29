// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// 改错 (高级模型) in the text service: its key reads the text (correction_target.h) and sends it to the server, whose
// window shows the changes. While that window is open, Enter, Esc, the digits, the left and right arrows and space are asked
// there first; Enter fetches the changes that are on and writes them. Any other key closes the window and does its own
// work.
#include "text_service.h"

#include <cxxime/correction_wire.h>

using cxxime::CorrectionAction;
using cxxime::CorrectionAnswer;
using cxxime::CorrectionWrite;

namespace {

bool is_modifier_key(WPARAM key) {
    return key == VK_SHIFT || key == VK_LSHIFT || key == VK_RSHIFT || key == VK_CONTROL || key == VK_LCONTROL || key == VK_RCONTROL ||
           key == VK_MENU || key == VK_LMENU || key == VK_RMENU || key == VK_CAPITAL;
}

// They are the program's unless the window used them (kEaten; always while it shows the text).
bool moves_in_correction(WPARAM key) { return key == VK_LEFT || key == VK_RIGHT || key == VK_SPACE; }

}  // namespace

// Every answer says what the popups show now.
bool TextService::_send_correction(CorrectionAction action, uint32_t argument, std::string_view tail, cxxime::IPCResponse& response) {
    const bool answered = _client.correction(_sessionId, action, argument, tail, response);
    _show_popups(_client.take_response_view());
    return answered;
}

void TextService::_start_correction() {
    if (_close_correction()) return;  // pressed again
    if (_voiceComposition) _commit_voice_text(nullptr);
    const auto place_at_caret = [this](cxxime::CorrectionStart* start) {
        if (_caretRectTargetGeneration != _uiTargetGeneration || !cxxime_tsf::is_valid_caret_rect(_caretRect)) return;
        start->left = _caretRect.left;
        start->top = _caretRect.top;
        start->right = _caretRect.right;
        start->bottom = _caretRect.bottom;
    };
    if (_composing || _voicePolling) {
        if (!_sessionId || !_client.is_connected()) return;
        // Only a message, which goes away by itself. _correcting stays off: the keys go on to the typing.
        cxxime::CorrectionStart busy;
        busy.read = cxxime::CorrectionRead::kBusy;
        place_at_caret(&busy);
        cxxime::IPCResponse response = {};
        _send_correction(CorrectionAction::kStart, 0, cxxime::encode_correction_start(busy), response);
        return;
    }
    _close_next_words("hide:correction");
    if (!_ensure_typed_session_or_leave_text()) return;
    ITfContext* context = _current_edit_context_for_composition();
    if (!context) return;
    // The server's gate is about the box it last heard of, and this key types nothing: this box is reported now. With it
    // goes the text after the caret or the selection, which is where the text to correct ends.
    const auto& numbers = _config.uni.correct;
    bool asked = false;
    _send_text_before_caret(context, &asked, nullptr, static_cast<size_t>(numbers.after_chars));
    _typedKeys.clear();  // no word begins here
    cxxime::CorrectionStart start;
    start.read = cxxime::CorrectionRead::kUnreadable;
    if (asked) {
        start = _correctionTarget.read(context, _clientId, static_cast<size_t>(numbers.max_chars), static_cast<size_t>(numbers.sentence_chars),
                                       static_cast<size_t>(numbers.before_chars), _keptVoiceText);
    }
    context->Release();
    if (start.bottom == start.top) place_at_caret(&start);
    cxxime::IPCResponse response = {};
    _correcting = _send_correction(CorrectionAction::kStart, 0, cxxime::encode_correction_start(start), response);
    _correctionTargetGeneration = _uiTargetGeneration;
    if (_correcting) {
        _publish_ui_presentation();  // a click in the window comes back for this input box
    } else {
        _correctionTarget.clear();
    }
}

bool TextService::_close_correction() {
    if (!_correcting) return false;
    _correcting = false;
    _correctionTarget.clear();
    cxxime::IPCResponse response = {};
    return _sessionId && _client.is_connected() && _send_correction(CorrectionAction::kClose, 0, {}, response) &&
           response.highlighted == static_cast<uint32_t>(CorrectionAnswer::kClosed);
}

bool TextService::_handle_correction_key(WPARAM key, LPARAM lParam) {
    // Enter held after it put the changes in must not go on to the program as a new line (or a message being sent), nor
    // a held digit switch its change on and off: as _voiceUndoKey. A held arrow goes on through the changes.
    if (_correctionKey != 0) {
        const bool arrow = key == VK_LEFT || key == VK_RIGHT;
        if (key == _correctionKey && (lParam & (1 << 30)) != 0 && !(arrow && _correcting)) return true;
        _correctionKey = 0;
    }
    if (is_modifier_key(key)) return false;
    const uint32_t modifiers = _get_modifiers() & cxxime::kShortcutModifierMask;
    const cxxime::KeyboardShortcut own = _switch_key(kCorrectionKeySlot);
    if (own.enabled() && key == own.virtual_key && modifiers == own.modifiers) return false;  // the gestures start it
    _keptVoiceText.clear();
    if (!_correcting) return false;
    if (_correctionTargetGeneration == _uiTargetGeneration && modifiers == 0) {
        const WPARAM asked = key >= VK_NUMPAD0 && key <= VK_NUMPAD9 ? '0' + (key - VK_NUMPAD0) : key;
        if (asked == VK_RETURN || asked == VK_ESCAPE || moves_in_correction(asked) || (asked >= '0' && asked <= '9')) {
            const bool used = _ask_correction(static_cast<uint32_t>(asked));
            if (used) _correctionKey = key;
            return used;
        }
    }
    _close_correction();
    return false;
}

bool TextService::_ask_correction(uint32_t key) {
    if (!_correcting) return false;
    cxxime::IPCResponse response = {};
    const bool answered = _send_correction(CorrectionAction::kKey, key, {}, response);
    const auto answer = answered ? static_cast<CorrectionAnswer>(response.highlighted) : CorrectionAnswer::kNone;
    if (answer == CorrectionAnswer::kTake) {
        _apply_correction();
    } else if (answer != CorrectionAnswer::kEaten) {
        _correcting = false;
        _correctionTarget.clear();
    }
    return moves_in_correction(key) ? answer == CorrectionAnswer::kEaten : answer != CorrectionAnswer::kNone;
}

void TextService::_apply_correction() {
    std::string bytes;
    std::size_t all = 0;
    do {
        cxxime::IPCResponse response = {};
        if (!_send_correction(CorrectionAction::kTake, static_cast<uint32_t>(bytes.size()), {}, response)) return;
        const std::string_view part = cxxime::correction_part(response, &all);
        if (part.empty()) return;
        bytes += part;
    } while (bytes.size() < all);
    std::vector<cxxime::TextEdit> edits;
    const CorrectionWrite result =
        cxxime::decode_text_edits(bytes, &edits) ? _correctionTarget.write(_clientId, edits) : CorrectionWrite::kFailed;
    cxxime::IPCResponse response = {};
    _send_correction(CorrectionAction::kResult, static_cast<uint32_t>(result), {}, response);
    if (result == CorrectionWrite::kDone) {
        _correcting = false;
        _correctionTarget.clear();
    }
}
