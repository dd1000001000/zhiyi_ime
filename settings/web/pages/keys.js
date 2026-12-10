// The Keys page (INVENTORY §3.4): the four switch keys and the candidate page keys of the Win32 page
// (editor_general_panel.cc create_keys_panel, key_capture.cc), same config keys. 2026-12-10
// (dev/settings_models_pages/DESIGN.md 2.4): the voice key's box moved to the Voice page; a line here goes
// there. The boxes are keys_capture.js (shared with the Voice page); every rule is in C++
// (basic_view_model.cc keys::). How a page module is written: the top of ui.js.
(function () {
  "use strict";
  var U = window.ZhiyiUI;
  var t = U.t, esc = U.esc, label = U.label, row = U.row;

  var SLOTS = [
    { slot: 0, anchor: "switch-ascii", path: "shortcuts.ascii_toggle", title: "keys.switch", hint: "keys.switch_hint" },
    { slot: 1, anchor: "switch-style", path: "shortcuts.english_style", title: "keys.style", hint: "keys.style_hint" },
    { slot: 2, anchor: "switch-punct", path: "shortcuts.punct_toggle", title: "keys.punct" },
    { slot: 3, anchor: "switch-shape", path: "shortcuts.shape_toggle", title: "keys.shape" },
  ];
  var boxes = window.ZhiyiKeyBoxes.create({ page: "keys", slots: SLOTS, restore: [0, 1, 2, 3] });

  // A hint the Win32 page laid out in columns with wide spaces ("Chinese: ...　　English: ...")
  // shows its parts on lines of their own.
  function hintHtml(text) {
    return text.split(/[　 ]{2,}/).map(esc).join("<br>");
  }

  function render(p) {
    var rows = SLOTS.map(function (s) {
      return row({ anchor: s.anchor, cls: "kbox-row", attrs: ' data-paths="' + s.path + '"', title: esc(label(s.title)),
        desc: (s.hint ? hintHtml(t(s.hint)) : "") + boxes.note(s.slot), ctl: boxes.box(s.slot) });
    }).join("");
    // The voice key is on the Voice page now.
    var moved = row({ anchor: "voice-moved", title: esc(label("keys.voice")), desc: esc(t("keys.voice_moved")),
      ctl: U.btn(t("models.go"), "goto-voice") });
    // How to set a key is the section's note; Restore defaults is the card's own button.
    var restore = U.block({ anchor: "keys-restore", cls: "toolbar" }, U.btn(t("keys.restore"), "keys-restore"));
    var pages = U.card(
      row({ anchor: "page-up", title: esc(label("keys.page_up")), ctl: U.sel("shortcuts.page_up") }) +
      row({ anchor: "page-down", title: esc(label("keys.page_down")), ctl: U.sel("shortcuts.page_down") }) +
      '<div class="card-foot">' + esc(t("keys.page_hint")) + "</div>");
    return U.pageHead(p) + U.section(t("keys.card"), U.card(rows + moved + restore), t("keys.capture_hint")) + U.section(t("keys.page_card"), pages);
  }

  function options(path) {
    var items = {
      "shortcuts.page_up": [["", "keys.page_none"], ["-", "keys.page_minus"], [",", "keys.page_comma"], ["[", "keys.page_left_bracket"]],
      "shortcuts.page_down": [["", "keys.page_none"], ["=", "keys.page_equal"], [".", "keys.page_period"], ["]", "keys.page_right_bracket"]],
    }[path] || [];
    return items.map(function (o) { return { v: o[0], text: label(o[1]) }; });
  }

  var root = null;
  function onClick(e) {
    var a = e.target.closest("[data-act]");
    if (!a) return;
    if (a.dataset.act === "keys-restore") boxes.restore();
    else if (a.dataset.act === "goto-voice") window.ZhiyiApp.goTo("voice", "voice-key");
  }
  function mount(el) {
    root = el;
    boxes.mount(el);
    el.addEventListener("click", onClick);
  }
  function unmount() {
    boxes.unmount();
    if (root) root.removeEventListener("click", onClick);
    root = null;
  }
  function update(view) { boxes.update(view); }

  // Settings search (search.js): one entry per row, `id` = the row's anchor (U.row({anchor})).
  var search = [
    { id: "switch-ascii", title: "keys.switch", desc: "keys.switch_hint", path: "shortcuts.ascii_toggle", keywords: "中英切换 切换键 快捷键 shift ctrl hotkey shortcut ascii_composer.switch_key" },
    { id: "switch-style", title: "keys.style", desc: "keys.style_hint", path: "shortcuts.english_style", keywords: "输入方式 切换 快捷键 hotkey" },
    { id: "switch-punct", title: "keys.punct", path: "shortcuts.punct_toggle", keywords: "标点 中英文标点 快捷键 punctuation hotkey" },
    { id: "switch-shape", title: "keys.shape", path: "shortcuts.shape_toggle", keywords: "全角 半角 快捷键 full width hotkey" },
    { id: "keys-restore", title: "keys.restore", desc: "keys.capture_hint", keywords: "恢复默认 重置 快捷键 reset default" },
    { id: "page-up", title: "keys.page_up", desc: "keys.page_hint", path: "shortcuts.page_up", options: ["keys.page_minus", "keys.page_comma", "keys.page_left_bracket", "keys.page_none"], keywords: "翻页 上翻 page up" },
    { id: "page-down", title: "keys.page_down", path: "shortcuts.page_down", options: ["keys.page_equal", "keys.page_period", "keys.page_right_bracket", "keys.page_none"], keywords: "翻页 下翻 page down" },
  ];

  window.ZhiyiPages.register({ id: "keys", render: render, options: options, update: update, mount: mount, unmount: unmount, search: search });
})();
