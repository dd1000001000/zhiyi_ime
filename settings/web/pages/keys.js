// The Keys page (INVENTORY §3.4): the four switch keys and the candidate page keys of the Win32 page
// (editor_general_panel.cc create_keys_panel, key_capture.cc), same config keys. Issue #62: the first
// two are "switch language" and "switch input method" (the ticked ones of the Languages & input
// page), and a card says what a key tapped alone does (ascii_composer.shift_action / caps_action,
// basic_view_model.h). 2026-12-10 (dev/settings_models_pages/DESIGN.md 2.4): the voice key's box
// moved to the Voice page. The boxes are keys_capture.js (shared with the Voice page); every rule is in C++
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
    // How to set a key is the section's note; Restore defaults is the card's own button.
    var restore = U.block({ anchor: "keys-restore", cls: "toolbar" }, U.btn(t("keys.restore"), "keys-restore"));
    var pages = U.card(
      row({ anchor: "page-up", title: esc(label("keys.page_up")), ctl: U.sel("shortcuts.page_up") }) +
      row({ anchor: "page-down", title: esc(label("keys.page_down")), ctl: U.sel("shortcuts.page_down") }) +
      row({ anchor: "select-keys", title: esc(label("keys.select")), desc: esc(t("keys.select_hint")), ctl: U.sel("shortcuts.select_second_third") }) +
      '<div class="card-foot">' + esc(t("keys.page_hint")) + "</div>");
    // Issue #62 (settings DESIGN §5.2): what the language switch key, tapped, does with the letters
    // typed so far, and what Caps Lock does.
    var tap = U.card(
      row({ anchor: "shift-action", title: esc(label("keys.shift_action")), desc: esc(t("keys.shift_action_hint")), ctl: U.sel("ascii_composer.shift_action", "wide") }) +
      row({ anchor: "caps-action", title: esc(label("keys.caps_action")), ctl: U.sel("ascii_composer.caps_action", "wide") }));
    return U.pageHead(p) + U.section(t("keys.card"), U.card(rows + restore), t("keys.capture_hint")) +
      U.section(t("keys.tap_card"), tap) + U.section(t("keys.page_card"), pages);
  }

  function options(path, view) {
    var items = {
      "shortcuts.page_up": [["", "keys.page_none"], ["-", "keys.page_minus"], [",", "keys.page_comma"], ["[", "keys.page_left_bracket"]],
      "shortcuts.page_down": [["", "keys.page_none"], ["=", "keys.page_equal"], [".", "keys.page_period"], ["]", "keys.page_right_bracket"]],
      "shortcuts.select_second_third": [["", "keys.select_off"], ["semicolon_quote", "keys.select_marks"], ["shift", "keys.select_shift"], ["ctrl", "keys.select_ctrl"]],
      "ascii_composer.shift_action": [["code", "keys.shift_code"], ["clear", "keys.shift_clear"], ["candidate", "keys.shift_candidate"]],
      "ascii_composer.caps_action": [["clear", "keys.caps_clear"], ["noop", "keys.caps_noop"]],
    }[path] || [];
    var list = items.map(function (o) { return { v: o[0], text: label(o[1]) }; });
    // Another action written in the config file: shown, kept, never chosen here.
    if (view && view.values && view.values[path] === "custom") list.push({ v: "custom", text: label("keys.custom_in_file"), disabled: true });
    return list;
  }

  var root = null;
  function onClick(e) {
    var a = e.target.closest("[data-act]");
    if (!a) return;
    if (a.dataset.act === "keys-restore") boxes.restore();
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
    { id: "switch-ascii", title: "keys.switch", desc: "keys.switch_hint", path: "shortcuts.ascii_toggle", keywords: "中英切换 切换语言 切换键 快捷键 shift ctrl hotkey shortcut language switch ascii_composer.switch_key" },
    { id: "switch-style", title: "keys.style", desc: "keys.style_hint", path: "shortcuts.english_style", keywords: "输入方式切换 切换输入方式 全拼 双拼 五笔 快捷键 ctrl space hotkey method" },
    { id: "switch-punct", title: "keys.punct", path: "shortcuts.punct_toggle", keywords: "标点 中英文标点 快捷键 punctuation hotkey" },
    { id: "switch-shape", title: "keys.shape", path: "shortcuts.shape_toggle", keywords: "全角 半角 快捷键 full width hotkey" },
    { id: "shift-action", title: "keys.shift_action", desc: "keys.shift_action_hint", path: "ascii_composer.shift_action",
      options: ["keys.shift_code", "keys.shift_clear", "keys.shift_candidate"], keywords: "单按 轻按 shift 上屏 编码 清空 tap" },
    { id: "caps-action", title: "keys.caps_action", path: "ascii_composer.caps_action", options: ["keys.caps_clear", "keys.caps_noop"], keywords: "大写 大写锁定 caps lock capital" },
    { id: "keys-restore", title: "keys.restore", desc: "keys.capture_hint", keywords: "恢复默认 重置 快捷键 reset default" },
    { id: "page-up", title: "keys.page_up", desc: "keys.page_hint", path: "shortcuts.page_up", options: ["keys.page_minus", "keys.page_comma", "keys.page_left_bracket", "keys.page_none"], keywords: "翻页 上翻 page up" },
    { id: "page-down", title: "keys.page_down", path: "shortcuts.page_down", options: ["keys.page_equal", "keys.page_period", "keys.page_right_bracket", "keys.page_none"], keywords: "翻页 下翻 page down" },
    { id: "select-keys", title: "keys.select", desc: "keys.select_hint", path: "shortcuts.select_second_third", options: ["keys.select_off", "keys.select_marks", "keys.select_shift", "keys.select_ctrl"], keywords: "二三候选 次选 三选 选词键 分号 引号 shift ctrl second third candidate semicolon quote" },
  ];

  window.ZhiyiPages.register({ id: "keys", render: render, options: options, update: update, mount: mount, unmount: unmount, search: search });
})();
