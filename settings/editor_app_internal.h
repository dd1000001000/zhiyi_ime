// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#ifndef CXXIME_SETTINGS_EDITOR_APP_INTERNAL_H_
#define CXXIME_SETTINGS_EDITOR_APP_INTERNAL_H_

#include <cstdint>
#include <initializer_list>
#include <string>
#include <utility>
#include <vector>

#include <windows.h>
#include <commctrl.h>

#include <cxxime/gpu_adapters.h>
#include <cxxime/update.h>

namespace cxxime {
namespace settings {

// The graphics cards and the processor, asked once per run (editor_gpu.cc): the pages are built
// again on every DPI change (the window moved to another screen), and asking Direct3D and Vulkan
// each time made that take more than a second.
const std::vector<GpuAdapter>& cached_gpu_adapters(std::uint64_t min_memory_mb);
const std::vector<GpuAdapter>& cached_translator_gpus(std::uint64_t min_memory_mb);
const CpuInfo& cached_cpu_info();

inline constexpr int kFontPt = 14;
inline constexpr int kNavFontPt = kFontPt + 1;
// Makes the Word lists page again after an import or a removal (posted from its buttons).
inline constexpr UINT kRebuildWordListsMessage = WM_APP + 90;
// The Custom phrases page made again after a change (not from inside the click).
inline constexpr UINT kRebuildPhrasesMessage = WM_APP + 92;
// Makes all pages again in a new interface language. Posted from the language box: rebuilding
// inside its CBN_SELCHANGE destroys the box while it is still handling the click (a crash in
// COMCTL32).
inline constexpr UINT kRebuildUiMessage = WM_APP + 91;
// A model plugin was picked in a drop-down list (wparam: the list's id); posted so that the consent
// dialog does not open inside the list's notification. Delivered to on_models_import_done() like
// the messages below.
inline constexpr UINT kPluginChosenMessage = WM_APP + 93;
// Messages of the Custom models page (editor_models_panel.cc), from WM_APP + 110: the window
// procedure hands every one of them to EditorApp::on_models_import_done(wparam, lparam) with the
// message number in EditorApp::models_message_. 110..112 are the import job's (progress, done, ...).
inline constexpr UINT kModelsMessageFirst = WM_APP + 110;
inline constexpr UINT kModelsMessageLast = WM_APP + 119;
// One number each: a phrase page rebuild taken for the whole window's lost the phrase being edited.
static_assert(kRebuildWordListsMessage != kRebuildPhrasesMessage &&
                  kRebuildWordListsMessage != kRebuildUiMessage &&
                  kRebuildPhrasesMessage != kRebuildUiMessage,
              "rebuild messages share a number");

extern float g_dpi;
extern HFONT g_hFont;
extern int kListW;
extern int kPadX;
extern int kPadY;
extern int kCtrlH;
extern int kRowH;
extern int kPanelPadTop;
extern int kPanelPadLeft;
extern int kLblW;
extern int kCtlX;

int S(int value);

// Settings window colors, light or dark (editor_theme.cc; EditorApp::apply_ui_theme). Pages are
// cards on the window background: controls on a page take the card color.
struct UiColors {
    bool dark;
    COLORREF window;        // behind the cards, and the page list
    COLORREF text;
    COLORREF hint;
    COLORREF control;       // edit and list boxes
    COLORREF link;
    COLORREF accent;        // primary button, progress, focus
    COLORREF card;
    COLORREF border;        // card and button outlines
    COLORREF nav_selected;  // the selected page in the list
    COLORREF nav_selected_text;
    COLORREF button_hover;
};
const UiColors& ui_colors();
void set_ui_dark(bool dark);
HBRUSH window_brush();
HBRUSH card_brush();
HBRUSH control_brush();
void init_layout();
HFONT get_font();
HFONT get_title_font();  // card titles
HFONT get_small_font();  // secondary text drawn by hand
HFONT get_icon_font(int point);  // Segoe Fluent Icons, else Segoe MDL2 Assets
void release_shared_fonts();     // the fonts above

// Cards: a page is a column of rounded cards, each with an optional title. Controls go inside
// at x >= kPanelPadLeft; card_begin() returns the y of the first row, card_end() the top of the
// next card. The page window paints the cards (paint_panel, from PanelForwardProc).
int card_begin(HWND panel, int top, const wchar_t* title);
int card_end(HWND panel, int content_bottom);
void clear_cards();
// A page taller than the window scrolls: call before its controls are made (the bar takes
// its width), then update_panel_scroll() once they are.
void make_panel_scrollable(HWND panel);
void update_panel_scroll(HWND panel);
// Takes a page's controls and cards away (scrolled to the top) so it can be made again; returns
// how far it was scrolled, for scroll_panel() afterwards.
int clear_panel(HWND panel);
void scroll_panel(HWND panel, int position);
void set_card_visible(HWND panel, int index, bool visible);  // index in card_begin order
void paint_panel(HWND panel, HDC dc);
void fill_round_rect(HDC dc, const RECT& rect, int radius, COLORREF fill, COLORREF border);

// Push buttons are drawn by hand (BS_OWNERDRAW, draw_button from WM_DRAWITEM): rounded, with a
// hover color; a primary button is filled with the accent color.
void set_button_primary(HWND button, bool primary);
void set_button_selected(HWND button, bool selected);  // a tab: tinted like the selected page
void draw_button(const DRAWITEMSTRUCT& item);
void enable_button_hover(HWND button);
// A window of its own (the phrase dialog): the light or dark style for it and its controls.
void style_popup(HWND window);
HWND make_page_button(int id, const wchar_t* text, int x, int y, int width, int height,
                      HWND parent);

// Width of a right-aligned label column: the widest of these labels (lengths differ between
// languages).
int label_width(std::initializer_list<const char*> keys);
int make_label(const wchar_t* text, int x, int y, HWND parent);
void make_aligned_label(const wchar_t* text, int y, HWND parent);
int make_aligned_label(const wchar_t* text, int x, int width, int y, HWND parent);
HWND make_edit(int id, int x, int y, int width, HWND parent);
HWND make_combo(int id, int x, int y, int width, HWND parent);
// The mouse wheel over a closed drop-down list scrolls the page (it would otherwise change the
// selection, and on the General page start a graphics card test). make_combo does this already.
void scroll_page_on_wheel(HWND combo);
void set_combo_drop_count(HWND combo, int count);
HWND make_check(int id, const wchar_t* text, int x, int y, int width, HWND parent);
// A web link (opened in the browser; right-click copies it). Its address comes from
// web_link_url(id).
constexpr int kPrivacyDocLinkId = 5004;  // docs/privacy*.md on GitHub (ui string privacy.doc_url)
constexpr int kReleaseLinkId = 5005;     // the latest release on GitHub (update::kReleasesPage)
constexpr int kOfflinePackagesLinkId = 5007;  // the offline packages' page (update::kOfflinePackagesUrl, issue #52)
constexpr int kPluginDocLinkId = 5008;  // docs/model-plugins*.md on GitHub (ui string plugins.doc_url)
// The data location row on the Dictionary page (editor_data_folder.cc).
constexpr int kDataChangeId = 5010;
constexpr int kDataDefaultId = 5011;
// Offline translation under the Models page's translation row (editor_translator.cc); 5020 was its "on" box.
constexpr int kTranslatorDeviceId = 5021;
constexpr int kTranslatorActionId = 5022;
constexpr int kTranslatorRemoveId = 5023;
constexpr int kTranslatorImportId = 5024;
HWND make_web_link(int id, const wchar_t* text, int x, int y, int width, HWND parent);
HWND make_button(int id, const wchar_t* text, int x, int y, int width, HWND parent);
HWND make_radio(int id, const wchar_t* text, int x, int y, int width, HWND parent, bool group);
void combo_add(HWND combo, const wchar_t* text);
void combo_sel(HWND combo, const wchar_t* text);
int combo_index(HWND combo);
void combo_set_index(HWND combo, int index);

std::wstring utf8_to_wstr(const std::string& text);
std::string wstr_to_utf8(const std::wstring& text);
std::string edit_text_utf8(HWND edit);
std::wstring path_for_display(const std::string& path);
bool copy_text_to_clipboard(HWND owner, const wchar_t* text);

// The hourglass while a call to the server runs on the window thread.
class WaitCursor {
public:
    WaitCursor() : previous_(SetCursor(LoadCursorW(nullptr, IDC_WAIT))) {}
    ~WaitCursor() { SetCursor(previous_); }

private:
    HCURSOR previous_;
};

void set_edit_int(HWND edit, int value);
int get_edit_int(HWND edit);
bool get_check(HWND control);
void set_check(HWND control, bool checked);

// Offline packages (editor_offline.cc, update.h): the file dialog, then the package opened and checked (its
// signature, its files, the part it is for: `want`, or either voice model for kVoice). False, after telling the
// user why, when there is nothing to import.
bool pick_offline_package(HWND owner, update::PackageKind want, update::OfflinePackage* package);
// "{0} / {1} MB" while a package is copied in (learning.importing) instead of learning.downloading.
std::wstring offline_progress_text(bool importing, std::uint64_t done_mb, std::uint64_t total_mb);

// ---- Shared page helpers (editor_controls.cc) ----

// A row of radio buttons after a label in the label column `labels` (a card at x0), first one
// starting a group; `handles` receive the buttons in order. Spaced S(110) apart when that fits,
// else each as wide as its text. Returns the x where the buttons start; the caller adds kRowH.
int radio_row(HWND panel, int x0, int labels, int y, const char* label_key,
              std::initializer_list<std::pair<int, const char*>> items,
              std::initializer_list<HWND*> handles);

// Push buttons in a row from x, wrapped to the next row when they do not fit the card. Returns
// the y under the last row (without a gap).
struct ButtonSpec {
    int id;
    const wchar_t* text;
    bool primary;
    HWND* handle;  // may be null
};
int layout_button_row(HWND panel, int x, int y, std::initializer_list<ButtonSpec> buttons);

// The wheel over a list box that has no scroll bar of its own (all rows visible) scrolls the page;
// with more rows than fit it scrolls the list.
void scroll_page_on_wheel_unless_list_scrolls(HWND list);

// Skins and plugins are imported from a .zip file only. The Windows file dialog starts in the
// Downloads folder; false when cancelled.
bool pick_zip_file(HWND owner, std::wstring* path);
// A modal box with one line of text to edit (`text` is the start value and gets the result,
// trimmed; OK is off while it is empty). `max_chars` > 0 limits the length.
bool prompt_text(HWND owner, const wchar_t* title, const wchar_t* caption, std::wstring* text,
                 int max_chars);

LRESULT CALLBACK PanelForwardProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam,
                                  UINT_PTR subclass_id, DWORD_PTR reference_data);

} // namespace settings
} // namespace cxxime

#endif // CXXIME_SETTINGS_EDITOR_APP_INTERNAL_H_
