// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#ifndef CXXIME_TSF_TEXT_SERVICE_H_
#define CXXIME_TSF_TEXT_SERVICE_H_

class CandidateUIElement;
class ReadingUIElement;

#include "pch.h"

#include <atomic>
#include <bitset>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include <cxxime/config.h>
#include <cxxime/control_protocol.h>
#include <cxxime/ime_menu.h>
#include <cxxime/ipc_client.h>
#include <cxxime/view_wire.h>
#include <cxxime/ipc_protocol.h>
#include <cxxime/key_gesture.h>
#include <cxxime/server_launcher.h>
#include <cxxime/text_service_profile.h>
#include <cxxime/thread_key_hook.h>
#include <cxxime/host_trace.h>
#include <cxxime/ui_channel.h>

#include "candidate_presentation.h"
#include "correction_target.h"
#include "edit_target.h"
#include "effective_edit_target.h"
#include "input_indicator_controller.h"
#include "preedit_mode.h"
#include "text_before_caret.h"
#include "typed_keys.h"

namespace cxxime {
class CandidateWindow;
class IndicatorMenu;
struct IndicatorMenuView;
class LanguageNotice;
class Popups;
enum class PopupId : std::uint32_t;
struct PopupHit;
}

namespace cxxime_tsf {

bool is_valid_caret_rect(const RECT& rect);
class UiPresentationBatch;

}  // namespace cxxime_tsf

class TextService : public ITfTextInputProcessorEx,
                    public ITfKeyEventSink,
                    public ITfCompositionSink,
                    public ITfThreadFocusSink,
                    public ITfThreadMgrEventSink,
                    public ITfInputProcessorProfileActivationSink,
                    public ITfCompartmentEventSink,
                    public ITfTextEditSink,
                    public ITfTextLayoutSink,
                    public ITfDisplayAttributeProvider,
                    public ITfFunctionProvider,
                    public ITfFnSearchCandidateProvider {
public:
    TextService();
    ~TextService();

    // IUnknown
    STDMETHODIMP QueryInterface(REFIID riid, void** ppvObj) override;
    STDMETHODIMP_(ULONG) AddRef() override;
    STDMETHODIMP_(ULONG) Release() override;

    // ITfTextInputProcessorEx
    STDMETHODIMP Activate(ITfThreadMgr* ptim, TfClientId tid) override;
    STDMETHODIMP Deactivate() override;
    STDMETHODIMP ActivateEx(ITfThreadMgr* ptim, TfClientId tid, DWORD dwFlags) override;

    // ITfKeyEventSink
    STDMETHODIMP OnSetFocus(BOOL fForeground) override;
    STDMETHODIMP OnTestKeyDown(ITfContext* pic, WPARAM wParam, LPARAM lParam, BOOL* pfEaten) override;
    STDMETHODIMP OnTestKeyUp(ITfContext* pic, WPARAM wParam, LPARAM lParam, BOOL* pfEaten) override;
    STDMETHODIMP OnKeyDown(ITfContext* pic, WPARAM wParam, LPARAM lParam, BOOL* pfEaten) override;
    STDMETHODIMP OnKeyUp(ITfContext* pic, WPARAM wParam, LPARAM lParam, BOOL* pfEaten) override;
    STDMETHODIMP OnPreservedKey(ITfContext* pic, REFGUID rguid, BOOL* pfEaten) override;

    // ITfCompositionSink
    STDMETHODIMP OnCompositionTerminated(TfEditCookie ecWrite, ITfComposition* pComposition) override;

    // ITfThreadFocusSink
    STDMETHODIMP OnSetThreadFocus() override;
    STDMETHODIMP OnKillThreadFocus() override;

    // ITfThreadMgrEventSink
    STDMETHODIMP OnInitDocumentMgr(ITfDocumentMgr* pDocMgr) override;
    STDMETHODIMP OnUninitDocumentMgr(ITfDocumentMgr* pDocMgr) override;
    STDMETHODIMP OnSetFocus(ITfDocumentMgr* pDocMgrFocus, ITfDocumentMgr* pDocMgrPrevFocus) override;
    STDMETHODIMP OnPushContext(ITfContext* pic) override;
    STDMETHODIMP OnPopContext(ITfContext* pic) override;

    // ITfInputProcessorProfileActivationSink
    STDMETHODIMP OnActivated(DWORD dwProfileType,
                             LANGID langid,
                             REFCLSID clsid,
                             REFGUID catid,
                             REFGUID guidProfile,
                             HKL hkl,
                             DWORD dwFlags) override;

    // ITfCompartmentEventSink
    STDMETHODIMP OnChange(REFGUID rguid) override;

    // ITfTextEditSink
    STDMETHODIMP OnEndEdit(ITfContext* pic,
                           TfEditCookie ecReadOnly,
                           ITfEditRecord* editRecord) override;

    // ITfTextLayoutSink
    STDMETHODIMP OnLayoutChange(ITfContext* pic,
                                TfLayoutCode lcode,
                                ITfContextView* view) override;

    // ITfDisplayAttributeProvider
    STDMETHODIMP EnumDisplayAttributeInfo(IEnumTfDisplayAttributeInfo** ppEnum) override;
    STDMETHODIMP GetDisplayAttributeInfo(REFGUID rguid, ITfDisplayAttributeInfo** ppInfo) override;

    // ITfFunctionProvider
    STDMETHODIMP GetType(GUID* guid) override;
    STDMETHODIMP GetDescription(BSTR* description) override;
    STDMETHODIMP GetFunction(REFGUID function_guid, REFIID riid, IUnknown** function) override;

    // ITfFnSearchCandidateProvider
    STDMETHODIMP GetDisplayName(BSTR* name) override;
    STDMETHODIMP GetSearchCandidates(BSTR query,
                                     BSTR application_id,
                                     ITfCandidateList** candidates) override;
    STDMETHODIMP SetResult(BSTR query, BSTR application_id, BSTR result) override;

    // Helper
    // caret_shift: the caret then moves that many UTF-16 units (issue #63, pairing symbols).
    HRESULT insert_text(const std::wstring& text, bool sync = false,
                        uint64_t* request_generation = nullptr, LONG caret_shift = 0);
    bool select_candidate_from_ui(UINT index, uint64_t candidate_revision);
    bool navigate_candidate_page_from_ui(bool previous);
    // Issue #69: a cell of the server's expanded panel (UiCommandType::kSelectGlobalCandidate),
    // and the panel's button or wheel (kExpandedPanel).
    bool select_global_candidate_from_ui(uint32_t global_index, uint64_t candidate_revision);
    bool expanded_panel_from_ui(cxxime::ExpandedPanelAction action);
    // The server's candidates changed without a key (UiCommandType::kRefreshCandidates).
    bool refresh_candidates_from_server();
    void abort_candidate_ui_from_tsf();
    HRESULT finalize_exact_candidate_ui_from_tsf();
    bool set_candidate_ui_element_shown(bool show);
    bool is_candidate_ui_element_shown() const;
    void trace_ui_element_method(const char* element, const char* method, bool important = false);
    void trace_candidate_activation_state(ITfDocumentMgr* candidate_document_mgr) const;
    uint64_t trace_input_id() const { return _hostTraceSession.input_id(); }
    uint64_t trace_composition_id() const { return _hostTraceSession.composition_id(); }
    uint64_t ensure_trace_composition_id();
    void trace_caret_event(const char* action,
                           const char* source,
                           bool resolved,
                           const RECT* rect,
                           HRESULT hr = S_OK,
                           bool important = false);
    void trace_text_ext_rect(const cxxime_tsf::TextExtRectTrace& trace);
    HRESULT update_composition(ITfContext* pic,
                               const std::wstring& preedit,
                               size_t preedit_cursor,
                               bool ensure = false,
                               DWORD edit_session_mode = TF_ES_ASYNCDONTCARE,
                               size_t converted_prefix_utf16 = 0,
                               size_t focused_start_utf16 = 0,
                               size_t focused_end_utf16 = 0,
                               bool focused_converted = false,
                               const std::optional<std::wstring>& host_termination_text =
                                   std::nullopt,
                               bool* host_edit_started = nullptr,
                               uint64_t* request_generation = nullptr,
                               const std::wstring& commit_before_preedit = L"");
    bool apply_composition_display_attributes(ITfContext* pic,
                                              ITfRange* range,
                                              TfEditCookie ec,
                                              size_t converted_prefix_utf16,
                                              size_t focused_start_utf16,
                                              size_t focused_end_utf16,
                                              bool focused_converted,
                                              size_t text_length = 0,
                                              const cxxime_tsf::CompositionMarks& marks = {});
    // Issue #62: the language of the profile this service runs under (zh-CN, zh-TW, ...),
    // written into the document with the text.
    LANGID profile_langid() const { return _profileLangId; }
    ITfComposition* get_composition() const { return _composition; }
    // Before StartComposition (edit_session.cpp): a Source 2 game reads the input method's
    // code when the composition starts (issue #94).
    void prepare_host_compatibility() { _prepare_host_candidate_compatibility(); }
    void set_composition(ITfComposition* comp) {
        if (comp != _composition) {
            _end_unlaid_dwell();  // a new composition (or none) starts without a dwell
            _compositionStartRect = {};  // and its start is measured again
        }
        _composition = comp;
    }
    ITfContext* get_composition_context() const { return _compositionContext; }
    bool is_composing() const { return _composing; }
    bool is_immersive_mode() const {
        return (_activateFlags & TF_TMF_IMMERSIVEMODE) != 0;
    }
    void set_composition_context(ITfContext* context);
    void set_composing(bool val) {
        _composing = val;
        if (val) _install_translation_key_hook();
    }
    bool empty_composition_placeholder_active() const {
        return _emptyCompositionPlaceholderActive;
    }
    void set_empty_composition_placeholder_active(bool active) {
        _emptyCompositionPlaceholderActive = active;
    }
    void set_applied_inline_composition_text(
        const std::wstring& text,
        const std::optional<std::wstring>& host_termination_text = std::nullopt) {
        _lastInlineCompositionText = text;
        _hostTerminationCompositionText =
            host_termination_text && text != *host_termination_text
                ? host_termination_text
                : std::nullopt;
    }
    void clear_applied_inline_composition_text() {
        set_applied_inline_composition_text(L"");
    }
    bool composition_requires_placeholder(const std::wstring& next_text) const;
    void set_caret_rect(const RECT& rc) {
        _caretRect = rc;
        _caretRectTargetGeneration = _uiTargetGeneration;
        _compositionCaretTick = _config.language_notice && _composing && _composition ? GetTickCount64() : 0;
        ++_caretSampleSerial;
        _end_unlaid_dwell();
    }
    // Remembers a caret rectangle that is only a guess (a viewport or window fallback), and
    // forgets it when the application reports that place itself: the server is told, to keep a
    // skin's decorations off a line it does not know.
    void note_caret_guess(const RECT& rc, bool guessed);
    // While composing, the candidate window's left edge stays where the composition starts, as
    // Microsoft Pinyin places it (docs/candidate-window.md); edit_session.cpp measures it.
    void set_composition_start(const RECT& rc) { _compositionStartRect = rc; }
    bool composition_start_measured() const { return cxxime_tsf::is_valid_caret_rect(_compositionStartRect); }
    void remember_viewport_caret(const RECT& view_rect, const RECT& caret_rect) {
        _caretViewportTracker.remember(_uiTargetGeneration, view_rect, caret_rect);
    }
    cxxime_tsf::CaretViewportFallback resolve_viewport_caret(const RECT* view_rect,
                                                             const RECT* logical_rect, bool clipped,
                                                             RECT* caret_rect) const {
        return _caretViewportTracker.resolve(_uiTargetGeneration, view_rect, logical_rect, clipped,
                                             caret_rect);
    }
    void update_candidate_position(const RECT& rc,
                                   ITfContext* context = nullptr,
                                   bool from_layout_change = false,
                                   uint64_t expected_generation = 0,
                                   bool viewport_fallback = false,
                                   bool unlaid_composition_start = false);
    bool composition_edit_request_is_current(
        uint64_t expected_generation, uintptr_t expected_context_identity) const;
    uint64_t begin_composition_edit_request();
    uint64_t invalidate_composition_edit_requests();
    void register_composition_edit() { ++_pendingCompositionEdits; }
    void release_composition_edit() { --_pendingCompositionEdits; }
    DWORD ordered_composition_edit_mode(DWORD requested) const {
        return _pendingCompositionEdits > 1 ? TF_ES_ASYNC : requested;
    }
    void handle_composition_restart_success(uint64_t expected_generation);
    bool handle_composition_edit_failure(uint64_t expected_generation,
                                         uintptr_t expected_context_identity);
    RECT _resolve_caret_rect(ITfContext* pic);

    // TSF layer trace (lightweight, no cross-module QueryTrace dependency)
    enum class TsfResult : uint8_t {
        IPC_FAILED = 0,
        COMMITTED,
        PREEDIT,
        CLEARED,
        HANDLED,
        REJECTED,
    };

    struct TsfTrace {
        uint32_t vk = 0;
        uint32_t modifiers = 0;
        TsfResult result = TsfResult::REJECTED;
        uint32_t candidate_count = 0;
        uint32_t preedit_len = 0;
        uint32_t preedit_cursor = 0;
        int64_t total_us = 0;
        int64_t ipc_us = 0;
        int64_t window_us = 0;
        bool slow = false;
        bool private_box = false;  // neither the key nor what it did is written

        const char* result_string() const;
        int to_json(char* buf, int size) const;
        bool should_log() const;
    };

private:
    friend class cxxime_tsf::UiPresentationBatch;
    friend struct TextServiceTestPeer;

    HRESULT _initialize_required_activation_sinks();
    void _initialize_optional_activation_services();
    void _synchronize_activation_focus();
    HRESULT _register_key_event_sink();
    HRESULT _unregister_key_event_sink();
    // The configured switch shortcuts are preserved keys. Where Windows' own input method
    // hotkeys still take the key first (Ctrl+Space open/close, Shift+Space full/half width,
    // Ctrl+. punctuation, in plain edit boxes), only the open/close or conversion compartment
    // changes: the switch key held at that moment is then run here
    // (_run_held_switch_key, text_service_compartment.cpp).
    void _register_switch_keys();
    void _unregister_switch_keys();
    void _register_open_close_compartment_sink();
    void _open_keyboard(const char* reason);
    void _open_keyboard_by_user(const char* reason);
    void _set_keyboard_open(bool open, const char* reason);
    void _apply_keyboard_state();
    cxxime::ImeStatus _shown_status(const cxxime::ImeStatus& status) const;
    void _unregister_open_close_compartment_sink();
    // The configured switch key (c_guidPreservedKey* order) held now, else -1.
    int _held_switch_key();
    bool _mixed_shortcut_ready();
    // True once per press: false when the same switch key was run in the last moment (the
    // key event, the preserved key and a system hotkey can all report one press).
    bool _claim_switch_key_press(int slot);
    bool _run_held_switch_key();
    // Chinese/English, punctuation or full/half width switched directly (no input box
    // needed); false for the style key or when the server did not answer.
    bool _apply_switch_key(int slot);
    // The style key (slot 1) taken by a system hotkey (Ctrl+Space by default): sent to the
    // server as a whole press, so it does what the key does when it reaches the IME; false when
    // the server did not answer.
    bool _press_switch_key(int slot);
    // Shortcut presses, taps and long presses (text_service_gesture.cpp, docs/key-gestures.md).
    // true: handled here, false: pass directly to the app, nullopt: normal engine routing.
    // A preserved key may arrive before the thread's modifier state catches up.
    void _configure_key_gestures();
    std::optional<bool> _feed_key_gesture(uint32_t vk, bool up,
                                          std::optional<uint32_t> binding_mods = std::nullopt);
    void _tick_key_gestures();
    void _end_key_gestures();  // the input box lost the focus
    void _update_key_gesture_timer();
    void _handle_key_gestures(const std::vector<cxxime::Gesture>& gestures);
    // kVoiceKeyPress / kVoiceKeyRelease / kVoiceKeyCancel to the server; the voice state after.
    uint32_t _send_voice_key(uint32_t code);
    // Alt, which TSF never hands to a text service (cxxime/thread_key_hook.h): while a tapped Alt
    // is a switch key, a thread key hook reads it and posts it to the config window, where it
    // goes through the gestures and to the engine like a tapped Shift / Ctrl.
    enum AltKeyEvent : LPARAM { kAltKeyDown, kAltKeyUp, kAltKeyTap, kAltKeyOther };
    void _update_key_hook();
    bool _take_hooked_key(const cxxime::HookedKey& key);
    void _process_alt_key(UINT vk, LPARAM event);
    bool _alt_tap_switches(uint32_t vk) const;  // VK_LMENU / VK_RMENU tapped does something
    void _note_sink_alt(WPARAM vk, bool up);
    // Issue #98: 1 or 2 when the side key vk picks the second or the third candidate, else 0.
    int _select_key_position(uint32_t vk) const;
    // Voice input (text_service_voice.cpp): asking the server where the recording is while it
    // records and recognizes, and the text it gives, shown underlined until a key decides.
    void _start_voice_poll();
    void _stop_voice_poll(bool cancel, bool keep_live = false);
    void _poll_voice();
    // Underlined until a key decides; `commit`: in at once (recording ended by a pause).
    void _show_voice_text(const std::wstring& text, bool commit);
    // voice.text_in_box (issue #117): the text so far while the user speaks. Never kept as it is.
    void _show_live_text(const std::wstring& text);
    void _drop_live_text();
    void _commit_voice_text(ITfContext* context);
    void _leave_voice_text();
    void _delete_voice_text(ITfContext* context);
    // A key while the voice text is shown: true when the key was used up (Backspace, Esc,
    // Enter); otherwise the text is kept and the key goes on as usual. Also true for the
    // auto-repeat of the Backspace / Esc that deleted the text (issue #64).
    bool _handle_voice_text_key(ITfContext* context, WPARAM key, LPARAM lParam);
    // 改错 (text_service_correction.cpp).
    void _start_correction();
    bool _close_correction();  // true when the server's window was open
    // A key while the window may be open: true when the window used it up.
    bool _handle_correction_key(WPARAM key, LPARAM lParam);
    bool _ask_correction(uint32_t key);  // a CorrectionAction::kKey
    void _apply_correction();
    bool _send_correction(cxxime::CorrectionAction action, uint32_t argument, std::string_view tail,
                          cxxime::IPCResponse& response);
    // Issue #131 (text_service_popups.cpp): the popups the server's windows cannot show here.
    void _show_popups(const std::string& tail);
    void _ask_popups(cxxime::PopupId id, cxxime::PopupHit hit);
    void _on_popup_clicked(cxxime::PopupId id, cxxime::PopupHit hit);
    void _hide_popups();
    void _forget_popups();
    void _set_popup_timer(std::uint32_t ms);  // 0: off
    void _on_popup_timer();
    // The taskbar button's menu, where Windows shows none (text_service_popups.cpp). False: Windows is to show it.
    bool _show_indicator_menu(cxxime::IndicatorMenuView view);
    void _hide_indicator_menu();
    bool _left_indicator_menu(HWND front) const;  // the user went elsewhere; `front`: the window in front now
    bool _indicator_menu_takes_key(WPARAM key);  // any key closes it; true: the key was for that alone (Esc)
    // Windows keeps a Chinese/English mode per input box (the IMM layer) and restores it when
    // the box gets focus. Like Microsoft Pinyin, the IME keeps one mode everywhere: such a
    // restore is written back over; a change by a program at another time is applied.
    void _settle_conversion_change();
    void _note_focus_change() { _focusChangeTick = GetTickCount64(); }
    // Input collection (second tier of the experience program): tells the server the program
    // and window title of the input when they changed; nothing while not allowed.
    void _report_input_target();
    // #134. A user language or punctuation command may be the first action
    // in this field, before a normal context read. Check only the input scope.
    uint64_t _app_language_flags();
    // Before the first key of a composition: the text before the caret becomes the
    // recommendation model's context (SET_CONTEXT). Returns what the read found; asked: the box
    // was asked at all (read_text_before_caret); read_text: the text read (empty unless kRead). The text after the
    // caret goes too (SET_TEXT_AFTER_CARET), at least after_units of it.
    TextBeforeCaret _send_text_before_caret(ITfContext* context, bool* asked = nullptr,
                                            std::wstring* read_text = nullptr, size_t after_units = 0);
    // Before a key typed in direct English with input collection on: no text is needed, the server only
    // hears when the box is private and the last one was not, or the other way round.
    void _report_private_box(ITfContext* context);
    // At a voice key that starts recording with a voice plugin chosen: the box in focus now is
    // reported (no typed key did it: a click into a password box), failing closed.
    void _report_box_for_voice();
    HRESULT _register_thread_mgr_event_sink();
    HRESULT _register_thread_focus_sink();
    HRESULT _register_profile_activation_sink();
    void _unregister_profile_activation_sink();
    void _read_active_profile_langid();
    void _unregister_thread_sinks();
    void _register_conversion_compartment_sink();
    void _unregister_conversion_compartment_sink();
    bool _register_display_attribute_atom();
    // With its text, or with `kept_text` left in its place.
    HRESULT _end_composition(ITfContext* pic, bool sync = false,
                             const std::wstring* kept_text = nullptr);
    HRESULT _commit_text(ITfContext* pic, const std::wstring& text, bool sync = false,
                         uint64_t* request_generation = nullptr, LONG caret_shift = 0);
    // Issue #63: the caret over a closing symbol (nothing committed), and Backspace right after a
    // pair deleting both halves (_autoPair). True when it was done.
    bool _shift_caret(ITfContext* pic, LONG units);
    bool _delete_auto_pair(ITfContext* pic, wchar_t open, wchar_t close);
    HRESULT _commit_then_restart_composition(ITfContext* pic,
                                             const std::wstring& commit_text,
                                             const std::wstring& preedit,
                                             size_t preedit_cursor,
                                             size_t converted_prefix_utf16,
                                             size_t focused_start_utf16,
                                             size_t focused_end_utf16,
                                             bool focused_converted,
                                             const std::optional<std::wstring>&
                                                 host_termination_text,
                                             uint64_t* request_generation = nullptr);
    bool _apply_engine_response(ITfContext* context,
                                const cxxime::IPCResponse& response,
                                BOOL* eaten,
                                TsfTrace* trace = nullptr);
    bool _ProcessKeyEvent(ITfContext* pic, WPARAM wParam, LPARAM lParam, BOOL* pfEaten);
    bool _defers_key_down(WPARAM key);
    bool _ProcessKeyUp(WPARAM wParam, LPARAM lParam);
    void _AbortComposition();
    void _reset_trace_composition(const char* reason);
    ITfContext* _current_edit_context_for_composition() const;
    uint32_t _get_modifiers() const;
    // Learning mode: Ctrl+1..9 types a candidate's translation (docs/learning-mode.md). Eaten
    // keys still reach Chromium apps as "processed" keys with their key code, which some (the
    // Claude app) take as their own Ctrl+1..9; while typing, a low-level keyboard hook takes the
    // keys before any program gets them and hands them to this text service.
    bool _wants_translation_keys() const;
    void _install_translation_key_hook();
    // Next words: the page of a response with predicting set, at the caret (no composition).
    bool _show_next_words(ITfContext* context, const cxxime::IPCResponse& response);
    void _remove_translation_key_hook();
    bool _take_translation_key(UINT message, const KBDLLHOOKSTRUCT& key);
    void _process_translation_key(UINT vk, bool key_up);
    static LRESULT CALLBACK _translation_key_hook_proc(int code, WPARAM wp, LPARAM lp);
    bool _is_caps_lock_on() const;
    void _sync_ime_status(const cxxime::ImeStatus& status);
    // The answer to a choice of method: what was being typed goes in first, as with another language.
    void _apply_method_answer(const cxxime::IPCResponse& response);
    void _handle_ime_menu_command(cxxime::ImeMenuCommand command);
    void _sync_conversion_mode_compartment(const cxxime::ImeStatus& status);
    HRESULT _read_conversion_mode_compartment(DWORD* conversion_mode,
                                              VARTYPE* value_type) const;
    bool _context_belongs_to_foreground(ITfContext* context) const;
    // GetForegroundWindow, or the window a test set: the real one can be none (another desktop, a
    // window being activated) or change between two reads, which must not decide a test.
    HWND _foreground_window() const {
        return _foregroundWindowForTest ? _foregroundWindowForTest : GetForegroundWindow();
    }
    bool _context_matches_effective_edit_target(ITfContext* context) const;
    bool _ensure_text_edit_sink(ITfContext* context);
    bool _bind_text_edit_sink(ITfContext* context);
    void _unadvise_text_edit_sink();
    // Next words: closes the page (the server forgets it) when shown.
    void _close_next_words(const char* reason);
    static uintptr_t input_box_of(ITfContext* context);
    bool _bind_text_layout_sink(ITfContext* context);
    void _unadvise_text_layout_sink();
    void _request_candidate_position_update(ITfContext* pic,
                                            const char* reason,
                                            bool from_layout_change = false);
    void _follow_native_caret();
    bool _resolve_native_caret_rect(RECT* out) const;
    bool _caret_is_guess() const;  // _caretRect is one of note_caret_guess's
    // Where the candidate window goes: _caretRect, with the composition start's x while composing.
    RECT _candidate_anchor_rect() const;
    // PR #60: the candidate window stays put while the host answers an unlaid composition start
    // (edit_session.cpp, RangeCaretResult), for at most CandidatePresentation::kCaretSampleMaxWait
    // in a row; then it moves to the composition start. Starts the dwell when none is running;
    // false once it has lasted that long.
    bool _unlaid_dwell_continues();
    void _end_unlaid_dwell() {
        _unlaidDwellSince.reset();
        _unlaidDwellTimeoutRequested = false;
    }
    // A dwell the 30 ms poll still has to end (by a position update) when it runs out.
    bool _unlaid_dwell_timeout_pending() const {
        return _composing && _unlaidDwellSince && !_unlaidDwellTimeoutRequested;
    }
    bool _resolve_context_native_caret_rect(ITfContext* context,
                                            RECT* out,
                                            HWND* context_window = nullptr) const;
    bool _read_context_compartment_bool(ITfContext* context, REFGUID guid, bool* value) const;
    bool _context_keyboard_disabled(ITfContext* context) const;
    const char* _input_context_block_reason(ITfContext* context) const;
    bool _context_allows_input(ITfContext* context) const;
    bool _document_allows_input(ITfDocumentMgr* doc_mgr) const;
    bool _query_input_focus_from_thread_mgr() const;
    bool _synchronize_effective_edit_target(ITfContext* event_context,
                                            ITfDocumentMgr* event_document_mgr,
                                            const char* source);
    bool _synchronize_effective_edit_target_from_thread_mgr(const char* source);
    void _clear_effective_edit_target(const char* source, bool target_unavailable = false);
    std::uintptr_t _focused_document() const;  // its identity; 0: none
    bool _suspend_composition_for_focus_gap();
    void _resume_composition_after_focus_gap(
        const cxxime_tsf::EffectiveEditTargetSnapshot& suspended);
    void _release_effective_edit_target();
    cxxime_tsf::EffectiveEditTargetBindings _effective_edit_target_bindings(
        const cxxime_tsf::EffectiveEditTargetSnapshot& target) const;
    void _trace_effective_edit_target_sync(
        const char* source,
        cxxime_tsf::EffectiveEditTargetAction action,
        const cxxime_tsf::EffectiveEditTargetSnapshot& previous,
        const cxxime_tsf::EffectiveEditTargetSnapshot& next,
        const cxxime_tsf::EffectiveEditTargetBindings& bindings,
        bool succeeded);
    bool _sync_caps_lock_state(bool caps_lock,
                               const char* source,
                               cxxime::ImeStatus* synced_status = nullptr);
    bool _refresh_caps_lock_on_focus(const char* source);
    void _focus_input_session(const char* source);
    void _schedule_caps_lock_refresh();
    bool _ensure_ipc_session();
    bool _recreate_ipc_session_preserving_status();
    // The word being typed (_typedKeys) when its session is lost, or a key gets no answer:
    // a session that has its keys, typing them again into a new one within
    // advanced.server_reply_timeout_ms in all; false when the server cannot be reached in that time.
    // `replayed`: the last answer, composing only when the word was typed again. Its page may not be
    // the one on screen.
    bool _ensure_typed_session(cxxime::IPCResponse* replayed = nullptr);
    bool _session_has_typed_keys() const;
    // For what asks the server about the open word outside a key press: when that fails, the word
    // is left as letters.
    bool _ensure_typed_session_or_leave_text(cxxime::IPCResponse* replayed = nullptr);
    // The next key after that: plan_next_key with the page on screen when it was pressed.
    cxxime_tsf::NextKeyPlan _plan_next_key(const cxxime_tsf::TypedKey& key,
                                           const cxxime::CandidatePresentationPage& shown,
                                           const cxxime::IPCResponse& replayed) const;
    // A click on the candidate `text`, `index` of its page (`global`: of all). In a new session the
    // same text is picked; not on its page: that page is shown.
    bool _select_clicked_candidate(std::string text, uint32_t index, uint64_t revision, bool global);
    // A key the server did not answer; true when it is used up.
    bool _handle_unanswered_key(ITfContext* context, const cxxime_tsf::TypedKey& key,
                                bool status_key, bool session_has_word);
    void _show_held_letters(ITfContext* context);
    // Ends the composition with its letters as plain text; the next keys start anew.
    void _leave_typed_text(ITfContext* context);
    bool _heartbeat_ipc();
    // On focus, show what another session sharing these preferences may have switched.
    void _refresh_shared_status();
    bool _refresh_input_indicator();
    void _schedule_input_indicator_refresh_retry();
    void _stop_input_indicator_refresh_retry();
    bool _has_synced_ime_status() const noexcept {
        return _hasLastImeStatus.load(std::memory_order_acquire);
    }
    // 混输 is the language typed.
    bool _mixed_typing() {
        std::lock_guard<std::mutex> lock(_lastImeStatusMutex);
        return _has_synced_ime_status() && _lastImeStatus.mixed_typing();
    }
    // Publishes the UI presentation after an input target change (traced with `reason`).
    void _refresh_ui_presentation(const char* reason);
    void _show_candidate_window(const char* reason);
    void _hide_candidate_window(const char* reason);
    void _hide_candidate_projection(const char* reason);
    void _hide_external_candidate_window(const char* reason);
    bool _publish_candidate_ui_element();
    void _sync_candidate_ui_element_snapshot();
    cxxime::CandidateUiContext _candidate_ui_context() const;
    static std::wstring utf8_to_wstring(const char* text);
    // Issue #94 (host_compatibility/): Source 2 games draw the preedit and candidates only for
    // input methods on imemanager.dll's list. Runs only for TF_TMF_UIELEMENTENABLEDONLY hosts
    // with advanced.source2_ime_fix on; prepare is cheap once applied and runs when the edit
    // target is bound, before a composition starts and before the first candidate UI element.
    void _sync_host_compatibility_runtime();
    void _start_host_compatibility_runtime();
    void _stop_host_compatibility_runtime();
    void _prepare_host_candidate_compatibility();
    void _update_reading_ui_element(ITfContext* context, const std::wstring& reading);
    void _end_reading_ui_element(const char* reason);
    void _trace_input_decision(const char* block_reason);
    void _update_state_poll_timer();
    void _stop_state_poll_timer();
    void _poll_runtime_state();
    // Issue #56: the taskbar theme may have changed (WM_CXXIME_THEME_CHANGED).
    void _on_taskbar_theme_changed();
    // TIMER_CXXIME_THEME_RECHECK: the later reads after a theme change.
    void _on_theme_recheck_timer();
    // ITfThreadMgr::IsThreadFocus; true when it cannot tell.
    bool _has_thread_focus() const;
    static VOID CALLBACK _state_poll_timer_proc(HWND hwnd, UINT msg, UINT_PTR id_event, DWORD time);
    bool _start_config_updates();
    void _stop_config_updates();
    void _apply_config_snapshot();
    void _apply_local_skin();
    // Issue #128: show the language by the caret after a user switch.
    void _note_language_switch(const cxxime::ImeStatus& before, const cxxime::ImeStatus& after);
    void _place_language_notice_later();
    void _place_language_notice();
    void _end_language_notice();
    bool _language_notice_wanted() const;
    bool _known_caret_rect(ITfContext* context, RECT* caret);
    bool _start_ui_presentation_channel();
    void _stop_ui_presentation_channel();
    void _publish_ui_presentation();
    // Whether this program's candidate window is drawn here and not by the server; known from activation on.
    bool _draws_candidate_window() const;
    // The same for the popups beside it (issue #131).
    bool _draws_popups() const;
    HWND _local_window_owner() const;  // of a window drawn here; null: there is none now
    void _show_local_language_notice(const cxxime::ImeStatus& status);
    bool _present_local_candidate_window(const cxxime::CandidatePresentationPage& page,
                                         int page_current,
                                         int page_total,
                                         const std::string& preedit,
                                         std::size_t preedit_cursor, const RECT& caret);
    void _hide_local_candidate_window();
    void _publish_ui_session_ended();
    void _queue_ui_command(const cxxime::UiCommand& command);
    void _drain_ui_commands();
    bool _is_current_ui_command(const cxxime::UiCommand& command) const;
    void _handle_ui_command(const cxxime::UiCommand& command);
    static LRESULT CALLBACK _config_window_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);

    LONG _cRef = 1;
    ITfThreadMgr* _threadMgr = nullptr;
    HWND _foregroundWindowForTest = nullptr;  // tests only (_foreground_window)
    TfClientId _clientId = TF_CLIENTID_NULL;
    ITfComposition* _composition = nullptr;
    ITfContext* _compositionContext = nullptr;
    DWORD _activateFlags = 0;
    DWORD _dwThreadFocusCookie = TF_INVALID_COOKIE;
    DWORD _dwThreadMgrEventCookie = TF_INVALID_COOKIE;
    DWORD _dwProfileActivationCookie = TF_INVALID_COOKIE;
    LANGID _profileLangId = cxxime::kTextServiceLanguageId;
    DWORD _dwConversionCompartmentCookie = TF_INVALID_COOKIE;
    DWORD _dwTextEditSinkCookie = TF_INVALID_COOKIE;
    DWORD _dwTextLayoutSinkCookie = TF_INVALID_COOKIE;
    TfGuidAtom _displayAttributeAtom = 0;
    TfGuidAtom _convertedDisplayAttributeAtom = 0;
    TfGuidAtom _focusedDisplayAttributeAtom = 0;
    TfGuidAtom _focusedConvertedDisplayAttributeAtom = 0;
    TfGuidAtom _auxErrorDisplayAttributeAtom = 0;
    TfGuidAtom _correctedDisplayAttributeAtom = 0;
    // The marks on the inline text (the F1 aux suffix, issue #64's faded keys), for the next
    // update_composition only (which takes and clears them).
    cxxime_tsf::CompositionMarks _nextCompositionMarks;
    ITfContext* _textEditSinkContext = nullptr;
    // The selection after this service's last write in _textEditSinkContext (OnEndEdit): the next
    // words stay when the program only confirms it later, and close when the selection moves.
    ITfRange* _ownSelection = nullptr;
    // The selection has left it: next words that come in late have no place any more.
    bool _caretMovedAway = false;
    ITfContext* _textLayoutSinkContext = nullptr;
    ITfDocumentMgr* _effectiveDocumentMgr = nullptr;
    ITfContext* _effectiveContext = nullptr;
    cxxime_tsf::EffectiveEditTargetSnapshot _effectiveEditTarget;
    // The document focus went to none while typing (Excel opening a cell for the first key, #45):
    // the composition and the engine keep it; the same document and context focused again
    // resume it, any other target clears it as before.
    cxxime_tsf::EffectiveEditTargetSnapshot _focusGapTarget;
    ITfCompartment* _conversionCompartment = nullptr;
    ITfSource* _conversionCompartmentSource = nullptr;
    ITfCompartment* _openCloseCompartment = nullptr;
    ITfSource* _openCloseCompartmentSource = nullptr;
    DWORD _dwOpenCloseCompartmentCookie = TF_INVALID_COOKIE;
    // The switch keys, in c_guidPreservedKey* order.
    static constexpr int kCorrectionKeySlot = 5;
    static constexpr int kMixedKeySlot = 6;
    static constexpr int kSwitchKeySlots = kMixedKeySlot + 1;
    ULONGLONG _switchKeyTicks[kSwitchKeySlots] = {};  // when each switch key was last run
    ULONGLONG _focusChangeTick = 0;       // the last focus change in this thread
    ULONGLONG _conversionChangeTick = 0;  // an outside conversion change waiting to settle
    bool _applyingDeferredConversion = false;

    cxxime::IpcClient _client;
    uint32_t _sessionId = 0;
    std::wstring _ipcPipeName = cxxime::IPC_PIPE_BASE_NAME;  // tests use their own server
    bool (*_startServer)() = cxxime::start_server_on_demand;  // tests start none
    // The word being typed; its session is a _uiSessionGeneration.
    cxxime_tsf::TypedKeys _typedKeys;
    bool _composing = false;
    // Next words (联想): the candidate window shows the words that may follow the last commit, with
    // no composition (IPCResponse::predicting); digits go to the server, which picks one.
    bool _predicting = false;
    uint64_t _compositionEditGeneration = 0;
    unsigned int _pendingCompositionEdits = 0;
    bool _emptyCompositionPlaceholderActive = false;
    bool _chinese_mode = true;
    bool _caps_lock = false;
    std::mutex _lastImeStatusMutex;
    cxxime::ImeStatus _lastImeStatus;
    std::atomic<bool> _hasLastImeStatus{false};
    bool _activated = false;
    bool _inputFocused = false;
    bool _inputTargetUnavailable = false;
    unsigned int _runtimeTargetValidationFailures = 0;
    // Keys taken in OnTestKeyDown / OnTestKeyUp whose OnKeyDown / OnKeyUp has not come yet. That
    // call, or the same test asked again, is eaten so the key is not typed twice.
    // One mark per key: with one flag for all keys, fast overlapping keys in World of Warcraft
    // 2.4.3 lost the second key (#74).
    std::bitset<256> _testKeyDownsEaten;
    std::bitset<256> _testKeyUpsEaten;
    // The key claimed in OnTestKeyDown and typed in OnKeyDown (0: none), see
    // _defers_key_down.
    WPARAM _deferredKeyDown = 0;
    std::bitset<256> _passThroughKeyUps;
    bool _hostCompatibilityRuntimeActive = false;
    bool _writingConversionCompartment = false;
    bool _writingOpenCloseCompartment = false;
    // The keyboard open/close compartment: closed by a program or a system hotkey, the input
    // method types nothing and every key goes to the program (TextService::_set_keyboard_open).
    bool _keyboardOpen = true;
    bool _handlingConversionCompartmentChange = false;
    UINT_PTR _statePollTimer = 0;
    UINT _statePollIntervalMs = 0;
    std::chrono::steady_clock::time_point _lastIpcHeartbeat = {};
    bool _ipcHealthy = true;
    std::string _lastInputBlockReason;
    std::wstring _lastInlineCompositionText;
    std::wstring _reportedInputTarget;  // program + window title last sent to the server
    uintptr_t _contextReadTarget = 0;   // the input box the context was last read from
    // Issue #63: the pair just typed, the caret between its halves (one UTF-16 unit each), in the
    // edit target `context`: a Backspace right after it deletes both. Any other key forgets it.
    struct AutoPairMark {
        uintptr_t context = 0;
        wchar_t open = 0;
        wchar_t close = 0;
    };
    AutoPairMark _autoPair;
    // The diagnostic log may hold keys and codes: it is on, and the box typed in was asked and is not a
    // private one (_ask_box_for_log). Off until the first key after the edit target changed.
    bool _typedMayBeLogged = false;
    bool _contextReportedPrivate = false;  // the last SET_CONTEXT told the server of a private box
    bool _textAfterCaretSent = false;      // the last read gave the server a text after the caret
    std::optional<std::wstring> _hostTerminationCompositionText;
    cxxime_tsf::CandidatePresentation _candidatePresentation;
    CandidateUIElement* _candidateUiElement = nullptr;
    ReadingUIElement* _readingUiElement = nullptr;
    cxxime::Config _config;
    // Registered preserved switch keys, in c_guidPreservedKey* order (disabled when unset).
    cxxime::KeyboardShortcut _preservedSwitchKeys[kSwitchKeySlots] = {};
    cxxime::KeyboardShortcut _switch_key(int slot) const;
    std::unique_ptr<cxxime::CandidateWindow> _localCandidateWindow;
    // The one accessibility was told of. Not is_visible(): that is false already when Windows cloaks a closing flyout.
    HWND _announcedCandidateWindow = nullptr;
    std::unique_ptr<cxxime::LanguageNotice> _localLanguageNotice;  // only with _draws_popups()
    std::unique_ptr<cxxime::Popups> _popups;                       // the same, once there was one to show
    std::unique_ptr<cxxime::IndicatorMenu> _indicatorMenu;         // the same
    HWND _indicatorMenuFront = nullptr;                            // the window in front when it was opened
    std::uintptr_t _indicatorMenuDocument = 0;                     // the input box then; 0: none
    cxxime::LocalView _localView;  // what came with the page shown (kClientCapabilityLocalView)
    std::uint64_t _localCandidatePlacementTargetGeneration = 0;
    cxxime::ConfigGeneration _configGeneration;
    bool _hantReady = false;
    HWND _configWindow = nullptr;
    HHOOK _translationKeyHook = nullptr;
    bool _voicePolling = false;               // the server records or recognizes for us
    cxxime::KeyGestureTracker _keyGestures;
    cxxime::KeyboardShortcut _mixedShortcut;  // validated once per config, model checked at press
    bool _mixedShortcutTaken = false;        // repeats and release follow the initial decision
    bool _keyHook = false;  // the thread key hook is installed (Alt)
    // The Alt key down / up the key event sink handled in this press: some programs hand TSF
    // their Alt keys before the hook sees them, WeChat both (the engine has the tap already),
    // Electron only the key-up (it does not).
    uint32_t _sinkAltDown = 0;
    uint32_t _sinkAltUp = 0;
    cxxime::AltTap _altTap;
    bool _keyGestureTimer = false;
    bool _voiceHoldArmed = false;  // the voice key's press started recording: a long press ends it
    std::uint64_t _voiceTargetGeneration = 0;  // the input box it is for (_uiTargetGeneration)
    bool _voiceComposition = false;           // the voice text is shown, underlined
    std::wstring _voiceText;                  // the final text, or the live text, shown
    bool _voiceLive = false;       // this recording's text may be shown while speaking, not on the bar
    bool _voiceLiveShown = false;  // the composition is live text
    int _voiceGapPolls = 0;        // polls since the focus went nowhere with live text shown
    // 改错: its text, and the input box it is for. The last voice text, until the next key: corrected as a whole.
    CorrectionTarget _correctionTarget;
    bool _correcting = false;  // the server's window may be open
    std::uint64_t _correctionTargetGeneration = 0;
    std::wstring _keptVoiceText;
    WPARAM _correctionKey = 0;  // the key the window used last, while held
    WPARAM _voiceUndoKey = 0;  // the Backspace / Esc that deleted the voice text, while held
    UINT _translationKeyDown = 0;  // a Ctrl+0..9 taken, until its key-up
    std::optional<uint32_t> _modifierOverride;  // modifiers of a key taken by the hook
    std::uint32_t _configSubscriptionId = 0;
    bool _capsLockRefreshPending = false;
    std::size_t _themeRecheckStep = 0;  // the later theme reads done since the last change

    cxxime_tsf::InputIndicatorController _inputIndicator;

    RECT _caretRect = {};
    RECT _compositionStartRect = {};  // where the composition starts; empty: not measured
    std::uint64_t _caretRectTargetGeneration = 0;
    ULONGLONG _compositionCaretTick = 0;  // only for the same box, just after composing (#128)
    RECT _guessedCaretRect = {};  // normalized; empty: none
    std::uint64_t _caretSampleSerial = 0;
    std::optional<std::chrono::steady_clock::time_point> _unlaidDwellSince;
    bool _unlaidDwellTimeoutRequested = false;  // the poll asked for the position after the dwell
    cxxime_tsf::CaretViewportTracker _caretViewportTracker;
    struct LanguageNotice {
        ULONGLONG since = 0;       // the request, then the first display; 0: none
        unsigned retries = 0;      // bounded even with a long display duration
        bool shown = false;
        bool asked = false;        // WM_CXXIME_LANGUAGE_NOTICE is on its way
        std::uint64_t target = 0;  // the input box it is shown in (_uiTargetGeneration)
        RECT caret = {};           // empty: not known (yet)
        RECT pointer = {};         // anchor at the first miss, only for this notice
    };
    LanguageNotice _languageNotice;
    bool _hostDrawsCandidates = false;  // the program did so the last time there were some

    cxxime::UiChannelClient _uiChannel;
    std::mutex _uiCommandMutex;
    std::deque<cxxime::UiCommand> _uiCommands;
    std::optional<cxxime::UiCommand> _pendingInputIndicatorRefreshCommand;
    std::optional<cxxime::UiCommand> _pendingPopupsCommand;
    std::uint64_t _uiSessionGeneration = 0;
    std::uint64_t _uiTargetGeneration = 0;
    unsigned int _inputIndicatorRefreshRetryCount = 0;
    bool _inputIndicatorRefreshRetryActive = false;
    unsigned int _uiPresentationBatchDepth = 0;
    bool _uiPresentationPublishPending = false;

    std::chrono::steady_clock::time_point _key_event_start;
    int64_t _last_ipc_us = 0;
    int64_t _last_window_update_us = 0;
    cxxime::HostTraceSession _hostTraceSession;

    // Async trace writer (bounded queue, writer thread, batch flush)
    void _enqueue_trace(const TsfTrace& trace);
    void _enqueue_event_trace(const char* event, const char* detail, bool important = false);
    // `detail` tells of the text typed (its length, a caret that moves with it): not from a private box.
    void _enqueue_typed_event_trace(const char* event, const char* detail, bool important = false);
    void _ask_box_for_log(ITfContext* context);
    // The second tier of the experience program is on: it must know of private boxes.
    bool _collects_input() const { return _config.experience_program && _config.collect_input; }
    void _enqueue_ui_presentation_trace(const cxxime::UiPresentationSnapshot& snapshot);
};

#endif // CXXIME_TSF_TEXT_SERVICE_H_
