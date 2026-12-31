// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#ifndef CXXIME_IPC_PROTOCOL_H_
#define CXXIME_IPC_PROTOCOL_H_

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <type_traits>

#include <cxxime/candidate.h>
#include <cxxime/input_limits.h>
#include <cxxime/key_ranges.h>

namespace cxxime {

constexpr uint32_t IPC_WIRE_MAGIC = 0x43584950;  // "CXIP"
constexpr uint16_t IPC_WIRE_MIN_COMPATIBLE_VERSION = 1;
constexpr uint16_t IPC_WIRE_VERSION = 1;
constexpr uint32_t IPC_REQUEST_BASELINE_SIZE = 576;
constexpr uint32_t IPC_RESPONSE_BASELINE_SIZE = 3176;

// The framed wire protocol starts at 0.4.0; the 0.3.0 raw-struct format is intentionally
// unsupported. Payloads are append-only from this baseline. Existing fields and offsets must
// never be removed or reordered. Readers accept larger payloads and ignore unknown tails.

struct IPCWireHeader {
    uint32_t magic = IPC_WIRE_MAGIC;
    uint16_t version = IPC_WIRE_VERSION;
    uint16_t header_size = 12;
    uint32_t payload_size = 0;
};

static_assert(sizeof(IPCWireHeader) == 12, "IPCWireHeader layout changed");

enum class InputMode : uint32_t {
    PINYIN = 0,
    WUBI = 1,
    MIXED = 2,
};

// Chinese pinyin input style (InputMode::PINYIN): full pinyin or
// shuangpin in the scheme chosen in settings (engine.shuangpin_scheme).
enum class PinyinStyle : uint32_t {
    kFull = 0,
    kInitials = 1,  // Legacy wire value. The server maps it to full pinyin.
    kShuangpin = 2,
};

enum class ImeStatusFlag : uint32_t {
    CHINESE_MODE = 1u << 0,
    CAPS_LOCK = 1u << 1,
    FULL_SHAPE = 1u << 2,
    CHINESE_PUNCT = 1u << 3,
    // English mode style: word completion (set) or plain letter-by-letter input (clear).
    ENGLISH_WORDS = 1u << 4,
    // Reserved for older clients that supported initials-only input.
    PINYIN_INITIALS = 1u << 5,
    // Chinese pinyin style: shuangpin (PINYIN_INITIALS clear), in the scheme numbered by the
    // three SHUANGPIN_SCHEME bits (0 Microsoft, 1 Xiaohe, 2 Ziranma, 3 Sogou, 4 Smart ABC,
    // 5 Shoudao).
    SHUANGPIN = 1u << 6,
    SHUANGPIN_SCHEME_LOW = 1u << 7,
    SHUANGPIN_SCHEME_HIGH = 1u << 8,
    SHUANGPIN_SCHEME_TOP = 1u << 9,
    // Issue #62: the Chinese typed is Traditional (CHINESE_MODE set too). Older clients ignore it
    // and show Chinese.
    TRADITIONAL = 1u << 10,
    // Issue #62 Z7 / J4: Traditional's method is zhuyin or 粵拼 (else its pinyin style says it).
    // Older clients ignore them and show full pinyin.
    ZHUYIN = 1u << 11,
    JYUTPING = 1u << 12,
    // Issue #76 S11: the table a table method (InputMode::WUBI) types with, numbered by the three
    // TABLE bits: kStatusTableMethods (0 Wubi 86, 1-4 Traditional's built-in tables) or
    // kStatusImportedTable. Older clients ignore them and show Wubi.
    TABLE_LOW = 1u << 13,
    TABLE_HIGH = 1u << 14,
    TABLE_TOP = 1u << 15,
    // 混输 is the language typed (CHINESE_MODE set too, TRADITIONAL its script). Older clients ignore it and show
    // 中 / 繁. Not InputMode::MIXED, an old Wubi + pinyin mode.
    MIXED_TYPING = 1u << 16,
    // 混输 can be used: it is ticked, its keys lead in and out (active_mixed_shortcut), and 高级模型 is on with its file
    // for 混输 (or a plugin) installed. The menu lists it.
    MIXED_READY = 1u << 17,
    // With MIXED_TYPING: its lines are 英文, whatever is typed.
    MIXED_ENGLISH = 1u << 18,
};

// The table methods ImeStatus::table() and SET_INPUT_STYLE bit 5 number (Wubi 86 in either
// language, Traditional's built-in tables); any other table method is kStatusImportedTable.
inline constexpr const char* kStatusTableMethods[] = {"wubi", "table:cangjie5", "table:cangjie3",
                                                      "table:quick3", "table:array30"};
inline constexpr uint32_t kStatusTableCount = 5;
inline constexpr uint32_t kStatusImportedTable = 5;

inline uint32_t status_table_number(std::string_view method) {
    for (uint32_t i = 0; i < kStatusTableCount; ++i) {
        if (method == kStatusTableMethods[i]) return i;
    }
    return kStatusImportedTable;
}

constexpr uint32_t ime_status_flag(ImeStatusFlag flag) noexcept {
    return static_cast<uint32_t>(flag);
}

struct ImeStatus {
    uint32_t flags = ime_status_flag(ImeStatusFlag::CHINESE_MODE) |
                     ime_status_flag(ImeStatusFlag::CHINESE_PUNCT) |
                     ime_status_flag(ImeStatusFlag::ENGLISH_WORDS) |
                     ime_status_flag(ImeStatusFlag::SHUANGPIN_SCHEME_LOW);  // Xiaohe
    InputMode input_mode = InputMode::PINYIN;
    uint64_t revision = 0;

    bool has_flag(ImeStatusFlag flag) const noexcept {
        return (flags & ime_status_flag(flag)) != 0;
    }

    void set_flag(ImeStatusFlag flag, bool enabled) noexcept {
        const uint32_t mask = ime_status_flag(flag);
        if (enabled) {
            flags |= mask;
        } else {
            flags &= ~mask;
        }
    }

    bool chinese_mode() const noexcept {
        return has_flag(ImeStatusFlag::CHINESE_MODE);
    }

    void set_chinese_mode(bool enabled) noexcept {
        set_flag(ImeStatusFlag::CHINESE_MODE, enabled);
    }

    bool traditional() const noexcept {
        return has_flag(ImeStatusFlag::TRADITIONAL);
    }

    void set_traditional(bool enabled) noexcept {
        set_flag(ImeStatusFlag::TRADITIONAL, enabled);
    }

    bool zhuyin() const noexcept { return has_flag(ImeStatusFlag::ZHUYIN); }
    bool jyutping() const noexcept { return has_flag(ImeStatusFlag::JYUTPING); }

    void set_hant_method(bool zhuyin, bool jyutping) noexcept {
        set_flag(ImeStatusFlag::ZHUYIN, zhuyin);
        set_flag(ImeStatusFlag::JYUTPING, jyutping);
    }

    bool mixed_typing() const noexcept { return has_flag(ImeStatusFlag::MIXED_TYPING); }
    bool mixed_english() const noexcept { return mixed_typing() && has_flag(ImeStatusFlag::MIXED_ENGLISH); }
    bool mixed_ready() const noexcept { return has_flag(ImeStatusFlag::MIXED_READY); }

    bool caps_lock() const noexcept {
        return has_flag(ImeStatusFlag::CAPS_LOCK);
    }

    void set_caps_lock(bool enabled) noexcept {
        set_flag(ImeStatusFlag::CAPS_LOCK, enabled);
    }

    bool full_shape() const noexcept {
        return has_flag(ImeStatusFlag::FULL_SHAPE);
    }

    void set_full_shape(bool enabled) noexcept {
        set_flag(ImeStatusFlag::FULL_SHAPE, enabled);
    }

    bool chinese_punct() const noexcept {
        return has_flag(ImeStatusFlag::CHINESE_PUNCT);
    }

    void set_chinese_punct(bool enabled) noexcept {
        set_flag(ImeStatusFlag::CHINESE_PUNCT, enabled);
    }

    bool english_words() const noexcept {
        return has_flag(ImeStatusFlag::ENGLISH_WORDS);
    }

    void set_english_words(bool enabled) noexcept {
        set_flag(ImeStatusFlag::ENGLISH_WORDS, enabled);
    }

    bool pinyin_initials() const noexcept {
        return has_flag(ImeStatusFlag::PINYIN_INITIALS);
    }

    void set_pinyin_initials(bool enabled) noexcept {
        set_flag(ImeStatusFlag::PINYIN_INITIALS, enabled);
    }

    PinyinStyle pinyin_style() const noexcept {
        return has_flag(ImeStatusFlag::SHUANGPIN)         ? PinyinStyle::kShuangpin
               : has_flag(ImeStatusFlag::PINYIN_INITIALS) ? PinyinStyle::kInitials
                                                          : PinyinStyle::kFull;
    }

    void set_pinyin_style(PinyinStyle style) noexcept {
        set_flag(ImeStatusFlag::PINYIN_INITIALS, style == PinyinStyle::kInitials);
        set_flag(ImeStatusFlag::SHUANGPIN, style == PinyinStyle::kShuangpin);
    }

    // The table typed with (see TABLE), shown in the taskbar menu.
    uint32_t table() const noexcept {
        return (has_flag(ImeStatusFlag::TABLE_LOW) ? 1u : 0u) | (has_flag(ImeStatusFlag::TABLE_HIGH) ? 2u : 0u) |
               (has_flag(ImeStatusFlag::TABLE_TOP) ? 4u : 0u);
    }

    void set_table(uint32_t number) noexcept {
        set_flag(ImeStatusFlag::TABLE_LOW, (number & 1u) != 0);
        set_flag(ImeStatusFlag::TABLE_HIGH, (number & 2u) != 0);
        set_flag(ImeStatusFlag::TABLE_TOP, (number & 4u) != 0);
    }

    // The shuangpin scheme (0-5, see SHUANGPIN), shown in the taskbar menu.
    uint32_t shuangpin_scheme() const noexcept {
        return (has_flag(ImeStatusFlag::SHUANGPIN_SCHEME_LOW) ? 1u : 0u) |
               (has_flag(ImeStatusFlag::SHUANGPIN_SCHEME_HIGH) ? 2u : 0u) |
               (has_flag(ImeStatusFlag::SHUANGPIN_SCHEME_TOP) ? 4u : 0u);
    }

    void set_shuangpin_scheme(uint32_t index) noexcept {
        set_flag(ImeStatusFlag::SHUANGPIN_SCHEME_LOW, (index & 1u) != 0);
        set_flag(ImeStatusFlag::SHUANGPIN_SCHEME_HIGH, (index & 2u) != 0);
        set_flag(ImeStatusFlag::SHUANGPIN_SCHEME_TOP, (index & 4u) != 0);
    }
};

static_assert(std::is_standard_layout<ImeStatus>::value, "ImeStatus must use standard layout");
static_assert(std::is_trivially_copyable<ImeStatus>::value,
              "ImeStatus must remain trivially copyable");
static_assert(alignof(ImeStatus) == 8, "ImeStatus alignment changed");
static_assert(sizeof(ImeStatus) == 16, "ImeStatus size changed");
static_assert(offsetof(ImeStatus, flags) == 0, "ImeStatus::flags offset changed");
static_assert(offsetof(ImeStatus, input_mode) == 4, "ImeStatus::input_mode offset changed");
static_assert(offsetof(ImeStatus, revision) == 8, "ImeStatus::revision offset changed");

enum class IPCCommand : uint32_t {
    START_SESSION = 1,
    END_SESSION = 2,
    PROCESS_KEY = 3,
    SELECT_CANDIDATE = 4,
    COMMIT_COMPOSITION = 5,
    CLEAR_COMPOSITION = 6,
    FOCUS_IN = 7,
    FOCUS_OUT = 8,
    TOGGLE_CHINESE = 9,
    TOGGLE_SHAPE = 10,
    TOGGLE_PUNCT = 11,
    SWITCH_INPUT_MODE = 12,
    GET_STATUS = 13,
    SYNC_CAPS_LOCK = 16,
    PING = 22,
    SET_CHINESE_MODE = 24,
    SEARCH_CANDIDATES = 25,
    SEARCH_CANDIDATE_RESULT = 26,
    OPEN_SETTINGS = 27,
    // The program and window title of the focused input (search_query: program file name,
    // search_result: window title, UTF-8). Sent only while input collection is allowed.
    SET_INPUT_TARGET = 28,
    // The pinyin style (full pinyin / shuangpin) or the English style (word completion /
    // letter by letter), from the taskbar menu. candidate_index: bit 0 selects the English
    // style, bit 1 is English word completion (formerly initials for Chinese), bit 2 shuangpin;
    // issue #62: bit 3 Traditional's zhuyin, bit 4 its 粵拼 (an older server reads full pinyin);
    // issue #76 S11: bit 5 Traditional's table method kStatusTableMethods[bits >> 8].
    SET_INPUT_STYLE = 29,
    // The text before the caret, read when a composition starts (UTF-8, search_query then
    // search_result continuing it, both cut from the end on character boundaries; since F4 an
    // older part, the head, after the struct: context_head_offset / context_head_bytes,
    // cxxime/context_wire.h). candidate_index: kContextTextRead = the text was read and
    // replaces the context; kContextNewInputBox = another input box (an unreadable one clears
    // the context remembered from the previous box).
    SET_CONTEXT = 30,
    // Exit from the taskbar menu: the server closes (like at sign-out) after answering.
    EXIT_SERVER = 31,
    // The session's composition and candidates as they are now, no key: the client asks after
    // the server's UiCommandType::kRefreshCandidates (the continuation model's sentences came in
    // after the key). ERR_ENGINE_PROCESS_FAILED when nothing is being composed.
    REFRESH_CANDIDATES = 32,
    // Voice input (docs/voice-input.md), after a key answered with voice_state kVoiceListening:
    // where the session's voice input is (voice_state), with the text once it is done
    // (voice_text; given once, then the session's keys reach the input box again).
    // candidate_index: kVoiceStatusTextInBox = the client shows the text while speaking in the
    // input box: voice_text then holds the text so far while listening and recognizing.
    VOICE_STATUS = 33,
    // The client drops the session's voice input (its input box lost the focus).
    VOICE_CANCEL = 34,
    // F8: the names of the shuangpin scheme loaded, for the taskbar menu when ImeStatus says 7
    // (an imported scheme): commit_text the Chinese short name, preedit the English one (UTF-8,
    // set_scheme_name_response). An older server answers ERR_UNKNOWN_COMMAND ("custom").
    GET_SCHEME_NAME = 35,
    // Issue #69: a click on a cell of the expanded candidate panel. candidate_index: the
    // candidate's global index (its page offset, ExpandedCandidateView), candidate_revision as
    // for SELECT_CANDIDATE. Answered like SELECT_CANDIDATE.
    SELECT_GLOBAL_CANDIDATE = 36,
    // Issue #69: the expanded panel's button or the mouse wheel over it. candidate_index: an
    // ExpandedPanelAction; candidate_ui as for PROCESS_KEY. Answered like PROCESS_KEY (no commit).
    EXPANDED_PANEL = 37,
    // Issue #62: switch the language. candidate_index: a LanguageCommand. Answered like
    // SET_CHINESE_MODE (the letters being typed are committed as they are).
    SET_LANGUAGE = 38,
    // 高级模型: the text after the caret, at most 510 bytes UTF-8 in search_query and search_result continuing it. Sent
    // where SET_CONTEXT is, behind it, when 高级选词, 高级联想, 混输 or 改错 reads it and there is some; empty: takes back
    // the last one, when SET_CONTEXT was not sent (it forgets the last one itself). Never the text of a private input
    // box. An older server answers ERR_UNKNOWN_COMMAND, which is ignored.
    SET_TEXT_AFTER_CARET = 39,
    // 改错 (cxxime/correction_wire.h). An older server answers ERR_UNKNOWN_COMMAND.
    CORRECTION = 40,
    // From a text service that draws the popups itself (kClientCapabilityLocalPopups): candidate_index is a PopupId,
    // key_code a PopupTarget, modifiers its item (cxxime/popup_views.h). kNone asks only for the views, which come with
    // the answer (popup_wire.h).
    POPUP = 41,
};

// Issue #62: SET_LANGUAGE's candidate_index. kNext: the next ticked language (as a tapped Shift).
enum class LanguageCommand : uint32_t {
    kSimplified = 0,
    kEnglish = 1,
    kTraditional = 2,
    kMixedTyping = 3,  // 混输
    kToggleMixed = 4,  // 进入混输或恢复进入前的输入状态
    kNext = 0xFF,
};

// Issue #69: EXPANDED_PANEL's candidate_index and UiCommandType::kExpandedPanel's value.
enum class ExpandedPanelAction : uint32_t {
    kNone = 0,
    kOpen = 1,          // the button while the panel is closed (as Down would)
    kClose = 2,         // the button while it is open (as Esc's first press)
    kStepNext = 3,      // wheel down: the next candidate, as Tab
    kStepPrevious = 4,  // wheel up: the previous candidate, as Shift+Tab
};

// IPCResponse::voice_state.
constexpr uint32_t kVoiceIdle = 0;        // nothing (never started, dropped, or nothing heard)
constexpr uint32_t kVoiceListening = 1;   // recording
constexpr uint32_t kVoiceRecognizing = 2; // turning the recording into text
constexpr uint32_t kVoiceDone = 3;        // voice_text holds the text
// As kVoiceDone, and the text goes in at once: recording ended by itself after a pause
// (voice.auto_stop_ms). Only to clients with kClientCapabilityVoiceKey.
constexpr uint32_t kVoiceDoneCommit = 4;
constexpr std::size_t kVoiceTextCapacity = 2048;
constexpr std::size_t kVoiceTextRestCapacity = 6144;
// The longest text of a recording in bytes of UTF-8, about 2660 Chinese characters: voice_text (which may end a few bytes
// early, at a character edge) and voice_text_rest hold it.
constexpr std::size_t kMaxVoiceTextBytes = 8000;
static_assert(kMaxVoiceTextBytes + 3 <= (kVoiceTextCapacity - 1) + (kVoiceTextRestCapacity - 1));
// VOICE_STATUS's candidate_index (issue #117, voice.text_in_box). Older clients send 0.
constexpr uint32_t kVoiceStatusTextInBox = 1;

constexpr uint32_t kContextTextRead = 1u << 0;
constexpr uint32_t kContextNewInputBox = 1u << 1;
// A password or other private input box: no text before the caret, nothing kept or given to
// model plugins.
constexpr uint32_t kContextPrivate = 1u << 2;

// On PROCESS_KEY and input state commands client_capabilities carries flags.
// #134. Only a known private box prevents remembering a switch in a known app.
// Older clients send no flags. No text or context permissions are inferred.
constexpr uint64_t kAppLanguagePrivate = 1ULL << 58;
// IMM forwards raw shortcuts via PROCESS_KEY. TSF sends SET_LANGUAGE directly.
constexpr uint64_t kLegacyShortcut = 1ULL << 59;
constexpr uint64_t kLegacyShortcutRepeat = 1ULL << 60;

enum class IPCStatus : uint32_t {
    OK = 0,
    ERR_UNKNOWN_COMMAND = 1,
    ERR_INVALID_SESSION = 2,
    ERR_ENGINE_NOT_INITIALIZED = 100,
    ERR_ENGINE_PROCESS_FAILED = 101,
    ERR_STALE_CANDIDATE = 102,
};

constexpr uint64_t kClientCapabilitySegmentedSelection = 1ULL << 0;
constexpr uint64_t kClientCapabilitySegmentedPreeditPresentation = 1ULL << 1;
// The client fetches the candidates again on UiCommandType::kRefreshCandidates
// (REFRESH_CANDIDATES): only its sessions get the continuation model's sentences after the key.
constexpr uint64_t kClientCapabilityCandidateRefresh = 1ULL << 2;
// Voice input (docs/voice-input.md): the client shows the text on UiCommandType::kVoiceResult
// (VOICE_RESULT). Recording starts only for such clients.
constexpr uint64_t kClientCapabilityVoiceInput = 1ULL << 3;
// The client reads the voice key itself (tap or long press, docs/key-gestures.md) and sends
// kVoiceKeyPress / kVoiceKeyRelease / kVoiceKeyCancel: the engine leaves the voice shortcut and
// a tapped modifier bound to toggle_voice alone for its sessions.
constexpr uint64_t kClientCapabilityVoiceKey = 1ULL << 4;
// Next words (联想, docs/next-words.md): the client shows a page of candidates with no composition
// (IPCResponse::predicting) after a commit and fetches it on UiCommandType::kRefreshCandidates;
// only its sessions get them (an older client keeps every key as before).
constexpr uint64_t kClientCapabilityNextWords = 1ULL << 5;
// Aux codes (辅助码, docs/aux-code.md): the client understands PreeditPresentationFlag::AuxSuffix
// and AuxError (IPCResponse::aux_suffix_bytes) and commits the typed text, not a candidate, when
// the codes match nothing. An older client gets neither flag, and the server ignores its
// select_candidate in that state (its Space would pick a greyed candidate).
constexpr uint64_t kClientCapabilityAuxCode = 1ULL << 6;
// F4: the client sends SET_CONTEXT with a head (up to 1024 UTF-16 units read before the caret).
// Correctness does not depend on it (an older server drops the head); for the log.
constexpr uint64_t kClientCapabilityLongContext = 1ULL << 7;
// Issue #69: the client sends the expanded panel's mouse actions (UiCommandType
// kSelectGlobalCandidate / kExpandedPanel as SELECT_GLOBAL_CANDIDATE / EXPANDED_PANEL). Only its
// sessions get the panel: an older DLL still loaded in a running program would drop the clicks.
constexpr uint64_t kClientCapabilityExpandedPanel = 1ULL << 8;
// Next words (docs/next-words.md): the arrow keys move a highlight over the page and Space types the
// highlighted word; the client understands PreeditPresentationFlag::NoHighlight (the page before an
// arrow key). An older DLL still loaded in a running program keeps the page as before (arrow keys close it).
constexpr uint64_t kClientCapabilityNextWordKeys = 1ULL << 9;
// PR #88: the client understands PreeditPresentationFlag::CompositionOnly. An older DLL still
// loaded in a running program gets no such flag (and shows the typed text in its window as before).
constexpr uint64_t kClientCapabilityCompositionOnly = 1ULL << 10;
// The client reads IPCResponse::long_text: a line of 混输 can be longer than commit_text and preedit hold. Another
// client gets lines of at most 80 keys.
constexpr uint64_t kClientCapabilityLongText = 1ULL << 11;
// 改错: the client sends CORRECTION and writes the changes on UiCommandType::kApplyCorrection.
constexpr uint64_t kClientCapabilityCorrection = 1ULL << 12;
// Issue #103: the client understands PreeditPresentationFlag::Sentence. Only its sessions get word editing.
constexpr uint64_t kClientCapabilityWordEditing = 1ULL << 13;
// Issue #115: the client puts in the commit text of SWITCH_INPUT_MODE and SET_INPUT_STYLE. An older DLL still loaded in
// a running program would drop it, so its letters go on in the new method as before.
constexpr uint64_t kClientCapabilityMethodCommit = 1ULL << 14;
// Issue #124: the client reads IPCResponse::voice_text_rest. An older DLL still loaded in a running program gets a text
// that fits voice_text alone.
constexpr uint64_t kClientCapabilityLongVoiceText = 1ULL << 15;
// The client draws the candidate window itself (Windows' search box, a program run as administrator): its answers carry
// the line of 混输 and the expanded panel after IPCResponse (view_bytes, view_wire.h), and its sessions get the panel.
constexpr uint64_t kClientCapabilityLocalView = 1ULL << 16;
// The client draws the popups beside the candidate box itself (issue #131: Windows' search box and other immersive
// programs, which no window of the server can stand over): its answers carry them (popup_wire.h), it sends POPUP and
// asks for them on UiCommandType::kPopupsChanged.
constexpr uint64_t kClientCapabilityLocalPopups = 1ULL << 17;
// #150. The TSF client handles the dedicated mixed shortcut. Older DLLs
// forward the raw key and require the server to recognize it.
constexpr uint64_t kClientCapabilityMixedShortcut = 1ULL << 18;

enum class PreeditPresentationFlag : uint32_t {
    SyllableBoundaries = 1u << 0,
    // The candidates are labelled a, b, c ... (V mode, whose digits are input; uv_mode.h).
    LetterLabels = 1u << 1,
    // The last aux_suffix_bytes of the preedit are the aux-code lead key and letters (drawn apart).
    AuxSuffix = 1u << 2,
    // The aux codes match no candidate: nothing is highlighted, Space and digits do not commit,
    // Enter commits the typed text (only with AuxSuffix).
    AuxError = 1u << 3,
    // The page has no highlight: the next words before an arrow key (sent only to a client with
    // kClientCapabilityNextWordKeys; IPCResponse and UiPresentationSnapshot alike).
    NoHighlight = 1u << 4,
    // PR #88: nothing to offer but the text typed (English begun by Shift+letter, no candidates):
    // no candidate window while the document shows the composition (sent only to a client with
    // kClientCapabilityCompositionOnly; IPCResponse only).
    CompositionOnly = 1u << 5,
    // Issue #103: the text is a sentence whose words are being edited, shown as it stands and never replaced by a
    // candidate (sent only to a client with kClientCapabilityWordEditing; IPCResponse only).
    Sentence = 1u << 6,
};

constexpr uint32_t preedit_presentation_flag(PreeditPresentationFlag flag) noexcept {
    return static_cast<uint32_t>(flag);
}

struct CandidateUiContext {
    enum class Presenter : uint32_t {
        NONE = 0,
        SERVER = 1,
        LOCAL = 2,
        HOST = 3,
    };

    uint64_t session_generation = 0;
    uint64_t target_generation = 0;
    uint64_t composition_generation = 0;
    uint64_t presentation_generation = 0;
    uint32_t local_visible_candidate_count = 0;
    Presenter presenter = Presenter::NONE;
};

static_assert(std::is_standard_layout<CandidateUiContext>::value,
              "CandidateUiContext must use standard layout");
static_assert(std::is_trivially_copyable<CandidateUiContext>::value,
              "CandidateUiContext must remain trivially copyable");
static_assert(alignof(CandidateUiContext) == 8, "CandidateUiContext alignment changed");
static_assert(sizeof(CandidateUiContext) == 40, "CandidateUiContext size changed");

constexpr uint32_t candidate_ui_visible_count(const CandidateUiContext& context,
                                              uint32_t server_visible_count) noexcept {
    const uint32_t capacity = static_cast<uint32_t>(kCandidateCapacity);
    if (context.presenter == CandidateUiContext::Presenter::LOCAL) {
        return context.local_visible_candidate_count == 0
                   ? 1
                   : (context.local_visible_candidate_count < capacity
                          ? context.local_visible_candidate_count
                          : capacity);
    }
    if (context.presenter == CandidateUiContext::Presenter::SERVER) {
        return server_visible_count == 0
                   ? 1
                   : (server_visible_count < capacity ? server_visible_count : capacity);
    }
    return 0;
}

struct IPCRequest {
    IPCCommand command;
    uint32_t session_id = 0;
    uint32_t key_code = 0;
    uint32_t modifiers = 0;
    uint32_t candidate_index = 0;  // Candidate, input mode, or settings panel by command.
    uint32_t is_key_up = 0;
    CandidateUiContext candidate_ui;
    // UTF-8 query for SEARCH_CANDIDATES; unused by input-session commands.
    char search_query[256] = {};
    char search_result[256] = {};
    // Fields after search_result form the 0.5 append-only extension.
    uint64_t client_capabilities = 0;
    uint64_t candidate_revision = 0;
    // F4: SET_CONTEXT only. The older part of the text before the caret ("head", UTF-8, at most
    // kMaxContextHeadBytes) travels after this struct in the same message; search_query +
    // search_result keep the ~510 bytes nearest the caret, as before (cxxime/context_wire.h). An
    // older server copies only the struct and never sees the head.
    uint32_t context_head_offset = 0;  // from the start of the payload; 0 = no head
    uint32_t context_head_bytes = 0;
    // Fields appended after this point read as 0 in a SET_CONTEXT that carries a head: a client built
    // before them put its head where they would be, so the server zeroes the request from
    // context_head_offset on whenever the head starts inside the bytes it copied
    // (cxxime::request_field_bytes, context_wire.h). A SET_CONTEXT that needs such a field must send
    // its head after the grown struct.
    // Issue #63, PROCESS_KEY: the characters on either side of the caret, read by the client for
    // pairing symbols (docs/punctuation.md, CaretText below). An older client sends 0: no pairing.
    uint32_t caret_text_flags = 0;  // kCaretTextRead
    uint32_t caret_char_before = 0;
    uint32_t caret_char_after = 0;
    uint32_t key_flags = 0;  // PROCESS_KEY: kKeyTypedMayBeLogged
};

static_assert(std::is_standard_layout<IPCRequest>::value,
              "IPCRequest must use standard layout");
static_assert(std::is_trivially_copyable<IPCRequest>::value,
              "IPCRequest must remain trivially copyable");
static_assert(alignof(IPCRequest) == 8, "IPCRequest alignment changed");
static_assert(sizeof(IPCRequest) >= IPC_REQUEST_BASELINE_SIZE,
              "IPCRequest dropped fields from the 0.4.0 baseline");
static_assert(offsetof(IPCRequest, is_key_up) == 20, "IPCRequest::is_key_up offset changed");
static_assert(offsetof(IPCRequest, candidate_ui) == 24,
              "IPCRequest::candidate_ui offset changed");
static_assert(offsetof(IPCRequest, search_query) == 64,
              "IPCRequest::search_query offset changed");
static_assert(offsetof(IPCRequest, search_result) == 320,
              "IPCRequest::search_result offset changed");
static_assert(offsetof(IPCRequest, client_capabilities) == IPC_REQUEST_BASELINE_SIZE,
              "IPCRequest 0.5 extension moved into the 0.4 baseline");
static_assert(offsetof(IPCRequest, context_head_offset) == IPC_REQUEST_BASELINE_SIZE + 16,
              "IPCRequest F4 head fields must follow candidate_revision");
static_assert(offsetof(IPCRequest, caret_text_flags) == IPC_REQUEST_BASELINE_SIZE + 24,
              "IPCRequest caret fields must follow the F4 head fields");
static_assert(sizeof(IPCRequest) == IPC_REQUEST_BASELINE_SIZE + 40, "IPCRequest size changed");
// The longest head a SET_CONTEXT may carry after the struct.
constexpr uint32_t kMaxContextHeadBytes = 4096;

// Issue #63: IPCRequest::caret_text_flags. The client read the text around the caret (an input
// box whose text it can read: not an IMM document, not a password box, nothing selected).
constexpr uint32_t kCaretTextRead = 1u << 0;
// engine.auto_space: only the character before the caret is known (taken from the text read
// before it, caret_char_after 0 and unknown); an older server ignores it.
constexpr uint32_t kCaretTextBeforeOnly = 1u << 1;

// IPCRequest::key_flags. The client asked the input box and it is not a private one: the diagnostic log
// may hold the code typed there. Without it (a private box, one that could not be asked, an older client)
// the server logs the times only.
constexpr uint32_t kKeyTypedMayBeLogged = 1u << 0;

// The characters on either side of the caret (UTF-16 units, or a whole code point taken from the
// text before the caret; while composing, on either side of the composition). 0: the start or the
// end of the text. `readable` false: not read, no pairing.
struct CaretText {
    bool readable = false;
    uint32_t before = 0;
    uint32_t after = 0;
    // engine.auto_space (word_gap.h): only `before` is known; `after` is not, so it never pairs a
    // symbol (pairing reads `readable` alone).
    bool before_only = false;
    bool before_known() const { return readable || before_only; }
};

inline void set_caret_text(IPCRequest& request, const CaretText& caret) {
    request.caret_text_flags = caret.readable ? kCaretTextRead : caret.before_only ? kCaretTextBeforeOnly : 0;
    request.caret_char_before = caret.before_known() ? caret.before : 0;
    request.caret_char_after = caret.readable ? caret.after : 0;
}

inline CaretText caret_text(const IPCRequest& request) {
    CaretText caret;
    caret.readable = (request.caret_text_flags & kCaretTextRead) != 0;
    caret.before_only = !caret.readable && (request.caret_text_flags & kCaretTextBeforeOnly) != 0;
    if (caret.before_known()) caret.before = request.caret_char_before;
    if (caret.readable) caret.after = request.caret_char_after;
    return caret;
}

// IPCResponse::long_text_kind.
constexpr uint32_t kLongTextNone = 0;
constexpr uint32_t kLongTextCommit = 1;   // long_text is the whole of commit_text
constexpr uint32_t kLongTextPreedit = 2;  // ... of preedit
constexpr std::size_t kLongTextCapacity = 1024;

struct IPCResponse {
    IPCStatus status = IPCStatus::OK;
    char commit_text[256] = {};
    char preedit[256] = {};
    uint32_t preedit_cursor = 0;
    uint32_t candidate_count = 0;
    uint32_t candidate_offset = 0;
    uint32_t candidate_total = 0;
    char candidates[kCandidateCapacity][kCandidateTextCapacity] = {};
    char candidate_hints[kCandidateCapacity][4] = {};  // Unused (candidate_comments); kept for the layout.
    uint32_t highlighted = 0;
    uint32_t ascii_mode = 0;
    uint32_t composing = 0;
    ImeStatus ime_status;
    uint32_t page_current = 1;
    uint32_t page_total = 1;
    uint32_t key_handled = 0;
    uint32_t server_process_id = 0;
    // Fields after server_process_id form the 0.5 append-only extension.
    uint64_t candidate_revision = 0;
    uint32_t converted_prefix_bytes = 0;
    uint32_t focused_preedit_start_bytes = 0;
    uint32_t focused_preedit_end_bytes = 0;
    uint32_t preedit_presentation_flags = 0;
    uint32_t candidate_known_count = 0;
    CandidateExtentState candidate_extent_state = CandidateExtentState::kExhausted;
    uint32_t candidate_extent_complete = 1;
    // Bit i: candidates[i] is the Laya recommendation (sparkle mark).
    uint32_t candidate_recommended_mask = 0;
    // Text shown after candidates[i]: the Wubi remaining code or the correct pinyin of a fuzzy
    // match ("zhong guo").
    char candidate_comments[kCandidateCapacity][kCandidateCommentCapacity] = {};
    // Bit i: candidates[i] was learned from the user's selections.
    uint32_t candidate_learned_mask = 0;
    // Learning mode translation of candidates[i] (encoded senses, candidate_presentation.h).
    char candidate_glosses[kCandidateCapacity][kCandidateGlossCapacity] = {};
    // Voice input: kVoice* (after a key: kVoiceListening when it started recording), and the
    // text (UTF-8) when kVoiceDone; with kVoiceStatusTextInBox also the text so far before that.
    uint32_t voice_state = kVoiceIdle;
    char voice_text[kVoiceTextCapacity] = {};
    // Next words: 1 when the candidates are the words that may follow the last commit, with no
    // composition (composing 0): the client shows them at the caret; digits pick one.
    uint32_t predicting = 0;
    // Aux codes: bytes at the end of preedit that are the lead key and letters (the flag AuxSuffix),
    // 0 otherwise.
    uint32_t aux_suffix_bytes = 0;
    // Issue #63: after commit_text goes in, the caret moves this many UTF-16 units (negative: to
    // the left, back between a pair just typed; positive: to the right, over a closing symbol;
    // with no commit_text that is all the key does). Only with composing 0.
    int32_t caret_shift = 0;
    // Issue #64: the typed keys the highlighted candidate reads as other letters, bytes
    // [start, end) of preedit (drawn faded); equal: none; more_corrected_keys has the others. After
    // caret_shift's complete payload (an older server does not clear its tail padding); 0 when the
    // payload ends before them.
    alignas(8) uint32_t corrected_preedit_start_bytes = 0;
    uint32_t corrected_preedit_end_bytes = 0;
    // A commit or preedit of over 255 bytes, for a client with kClientCapabilityLongText: the whole text here (UTF-8,
    // long_text_bytes of it), and commit_text or preedit holds its start, cut at a character edge and never empty.
    alignas(8) uint32_t long_text_kind = kLongTextNone;
    uint32_t long_text_bytes = 0;
    char long_text[kLongTextCapacity] = {};
    // Issue #124: what follows voice_text when that cannot hold the whole text (set_voice_text). Only for a client with
    // kClientCapabilityLongVoiceText.
    char voice_text_rest[kVoiceTextRestCapacity] = {};
    // How many of the payload's bytes, its last ones, are a LocalView (view_wire.h) and not this struct. Only for a
    // client with kClientCapabilityLocalView; another one ignores what follows the struct it knows.
    uint32_t view_bytes = 0;
    uint32_t view_reserved = 0;
    // The other ranges of keys read as others, after the one in corrected_preedit_*_bytes (key_ranges.h).
    WireKeyRange more_corrected_keys[kMoreCorrectedKeys] = {};
};
// A server from before more_corrected_keys may send a LocalView right after this many bytes.
constexpr std::size_t kIpcResponseBeforeMoreCorrectedKeys = offsetof(IPCResponse, more_corrected_keys);

static_assert(std::is_standard_layout<IPCResponse>::value,
              "IPCResponse must use standard layout");
static_assert(std::is_trivially_copyable<IPCResponse>::value,
              "IPCResponse must remain trivially copyable");
static_assert(alignof(IPCResponse) == 8, "IPCResponse alignment changed");
static_assert(offsetof(IPCResponse, candidates) == 532,
              "IPCResponse::candidates offset changed");
static_assert(offsetof(IPCResponse, ascii_mode) == 3136,
              "IPCResponse::ascii_mode offset changed");
static_assert(offsetof(IPCResponse, composing) == 3140,
              "IPCResponse::composing offset changed");
static_assert(offsetof(IPCResponse, ime_status) == 3144,
              "IPCResponse::ime_status offset changed");
static_assert(offsetof(IPCResponse, page_current) == 3160,
              "IPCResponse::page_current offset changed");
static_assert(offsetof(IPCResponse, key_handled) == 3168,
              "IPCResponse::key_handled offset changed");
static_assert(sizeof(IPCResponse) >= IPC_RESPONSE_BASELINE_SIZE,
              "IPCResponse dropped fields from the 0.4.0 baseline");
static_assert(offsetof(IPCResponse, candidate_revision) == IPC_RESPONSE_BASELINE_SIZE,
              "IPCResponse 0.5 extension moved into the 0.4 baseline");
static_assert(offsetof(IPCResponse, focused_preedit_start_bytes) ==
                  IPC_RESPONSE_BASELINE_SIZE + 12,
              "IPCResponse focused preedit extension moved");
static_assert(offsetof(IPCResponse, focused_preedit_end_bytes) ==
                  IPC_RESPONSE_BASELINE_SIZE + 16,
              "IPCResponse focused preedit end extension moved");
static_assert(offsetof(IPCResponse, preedit_presentation_flags) ==
                  IPC_RESPONSE_BASELINE_SIZE + 20,
              "IPCResponse preedit presentation flags extension moved");
static_assert(offsetof(IPCResponse, candidate_known_count) ==
                IPC_RESPONSE_BASELINE_SIZE + 24,
              "IPCResponse candidate known count extension moved");
static_assert(offsetof(IPCResponse, candidate_extent_state) ==
                IPC_RESPONSE_BASELINE_SIZE + 28,
              "IPCResponse candidate extent extension moved");
static_assert(offsetof(IPCResponse, candidate_extent_complete) ==
                  IPC_RESPONSE_BASELINE_SIZE + 32,
              "IPCResponse candidate extent completeness extension moved");
static_assert(offsetof(IPCResponse, candidate_comments) == IPC_RESPONSE_BASELINE_SIZE + 40,
              "IPCResponse candidate comments extension moved");
static_assert(offsetof(IPCResponse, aux_suffix_bytes) ==
                  offsetof(IPCResponse, predicting) + sizeof(uint32_t),
              "IPCResponse aux-code extension must follow predicting");
static_assert(offsetof(IPCResponse, caret_shift) ==
                  offsetof(IPCResponse, aux_suffix_bytes) + sizeof(uint32_t),
              "IPCResponse caret_shift must follow aux_suffix_bytes");
static_assert(offsetof(IPCResponse, corrected_preedit_start_bytes) % 8 == 0 &&
                  offsetof(IPCResponse, corrected_preedit_start_bytes) >=
                      offsetof(IPCResponse, caret_shift) + sizeof(int32_t),
              "IPCResponse corrected keys must follow caret_shift's padding");
static_assert(offsetof(IPCResponse, long_text_kind) ==
                  offsetof(IPCResponse, corrected_preedit_end_bytes) + sizeof(uint32_t),
              "IPCResponse long text must follow the corrected keys");
static_assert(offsetof(IPCResponse, long_text_bytes) == offsetof(IPCResponse, long_text_kind) + sizeof(uint32_t) &&
                  offsetof(IPCResponse, long_text) == offsetof(IPCResponse, long_text_bytes) + sizeof(uint32_t),
              "IPCResponse long text layout changed");
static_assert(offsetof(IPCResponse, voice_text_rest) == offsetof(IPCResponse, long_text) + kLongTextCapacity &&
                  offsetof(IPCResponse, view_bytes) == offsetof(IPCResponse, voice_text_rest) + kVoiceTextRestCapacity,
              "IPCResponse voice text rest must follow long_text without padding");
static_assert(offsetof(IPCResponse, more_corrected_keys) == offsetof(IPCResponse, view_bytes) + 2 * sizeof(uint32_t) &&
                  sizeof(IPCResponse) == offsetof(IPCResponse, more_corrected_keys) + kMoreCorrectedKeys * sizeof(WireKeyRange),
              "IPCResponse more corrected keys must follow the view bytes and end the struct without padding");
// Header, struct and what follows it: no client reads more of an answer.
constexpr std::size_t kMaxIpcResponseWire = 65536;

// How many of the first `most` bytes of `text` (UTF-8) are whole characters.
inline std::size_t whole_characters(const std::string& text, std::size_t most) {
    if (text.size() <= most) return text.size();
    while (most > 0 && (static_cast<unsigned char>(text[most]) & 0xC0) == 0x80) --most;
    return most;
}

// VOICE_STATUS: a text of at most kMaxVoiceTextBytes into voice_text and, what does not fit there, voice_text_rest.
inline bool set_voice_text(IPCResponse& response, const std::string& text) {
    if (text.size() > kMaxVoiceTextBytes) return false;
    const std::size_t first = whole_characters(text, kVoiceTextCapacity - 1);
    std::memcpy(response.voice_text, text.data(), first);
    response.voice_text[first] = 0;
    std::memcpy(response.voice_text_rest, text.data() + first, text.size() - first);
    response.voice_text_rest[text.size() - first] = 0;
    return true;
}

inline std::string voice_text_of(const IPCResponse& response) {
    return std::string(response.voice_text, strnlen(response.voice_text, kVoiceTextCapacity)) +
           std::string(response.voice_text_rest, strnlen(response.voice_text_rest, kVoiceTextRestCapacity));
}

// GET_SCHEME_NAME: the names into commit_text (Chinese) and preedit (English), each cut on a
// UTF-8 character boundary to fit with its terminating zero.
inline void set_scheme_name_response(IPCResponse& response, const std::string& chinese,
                                     const std::string& english) {
    const auto put = [](char* out, std::size_t capacity, const std::string& text) {
        std::size_t n = text.size() < capacity - 1 ? text.size() : capacity - 1;
        while (n > 0 && n < text.size() && (static_cast<unsigned char>(text[n]) & 0xC0) == 0x80) --n;
        std::memcpy(out, text.data(), n);
        out[n] = 0;
    };
    put(response.commit_text, sizeof(response.commit_text), chinese);
    put(response.preedit, sizeof(response.preedit), english);
}

} // namespace cxxime

#endif // CXXIME_IPC_PROTOCOL_H_
