// The Keys page (INVENTORY §3.4): the five switch keys, the voice key's mode and the candidate page
// keys of the Win32 page (editor_general_panel.cc create_keys_panel, key_capture.cc), same config
// keys. A box captures a key: in the window the program's keyboard hook reads it first (before
// other programs' hotkeys and the IME, as the Win32 box) and sends keys.captured; without the hook
// (test mode) the page sends what it sees (keys.press / keys.tap). Every rule is in C++
// (basic_view_model.cc keys::). How a page module is written: the top of ui.js.
(function () {
  "use strict";
  var U = window.ZhiyiUI;
  var B = window.ZhiyiBridge;
  var t = U.t, esc = U.esc, label = U.label, row = U.row;

  var SLOTS = [
    { anchor: "switch-ascii", path: "shortcuts.ascii_toggle", title: "keys.switch", hint: "keys.switch_hint" },
    { anchor: "switch-style", path: "shortcuts.english_style", title: "keys.style", hint: "keys.style_hint" },
    { anchor: "switch-punct", path: "shortcuts.punct_toggle", title: "keys.punct" },
    { anchor: "switch-shape", path: "shortcuts.shape_toggle", title: "keys.shape" },
    { anchor: "switch-voice", path: "shortcuts.voice_input", title: "keys.voice", hint: "keys.voice_hint" },
  ];
  var MODIFIERS = { ShiftLeft: 1, ShiftRight: 1, ControlLeft: 1, ControlRight: 1, AltLeft: 1, AltRight: 1, MetaLeft: 1, MetaRight: 1 };
  var TAKEN_MS = 2500;  // the Win32 box's notice time

  // "Shift", "左 Shift" ("Left Shift"), "Ctrl + Shift + E", "无".
  function modText(key) { return t({ shift: "keys.mod_shift", ctrl: "keys.mod_ctrl", alt: "keys.mod_alt" }[key] || "keys.mod_shift"); }
  function tapText(key, side) {
    var mod = modText(key);
    return side === "left" ? t("keys.side_left") + " " + mod : side === "right" ? t("keys.side_right") + " " + mod : mod;
  }
  function choiceText(c) {
    if (!c || c.kind === "none") return t("keys.none");
    if (c.kind === "tap") return tapText(c.key, c.side);
    return c.text || "";
  }

  var state = {
    capturing: -1,   // the box that waits for a key
    hooked: false,   // the program's hook reads the keys (the page only shows them)
    notes: [],       // keys.notes: one per box
    notice: [],      // per box: {text, error} shown for a moment (taken, refused)
    noticeTimer: [],
    shown: "",       // the five values the notes were checked for
  };

  function box(i) { return document.querySelector('#page [data-kbox="' + i + '"]'); }
  function values() { var v = window.ZhiyiApp.view(); return (v && v.values) || {}; }

  function keyBox(i) {
    return '<div class="kbox-wrap"><div class="kbox" role="button" tabindex="0" data-kbox="' + i + '" aria-haspopup="menu"' +
      ' aria-label="' + esc(label(SLOTS[i].title)) + '"><span class="kbox-text" aria-live="polite"></span>' +
      '<button type="button" class="kbox-arrow" tabindex="-1" data-kbox-arrow="' + i + '" aria-label="' + esc(t("keys.side_either")) + '">' +
      U.svg('<path d="M3 4.5 6 7.5 9 4.5"/>', "0 0 12 12") + "</button></div></div>";
  }

  // A hint the Win32 page laid out in columns with wide spaces ("Chinese: ...　　English: ...")
  // shows its parts on lines of their own.
  function hintHtml(text) {
    return text.split(/[　 ]{2,}/).map(esc).join("<br>");
  }

  function render(p) {
    var rows = SLOTS.map(function (s, i) {
      var ctl = keyBox(i);
      if (i === 4) ctl += U.sel("voice.key_mode", "kbox-mode");
      return row({ anchor: s.anchor, cls: "kbox-row", attrs: ' data-paths="' + s.path + '"', title: esc(label(s.title)),
        desc: (s.hint ? hintHtml(t(s.hint)) : "") + '<span class="kbox-note" data-kbox-note="' + i + '"></span>', ctl: ctl });
    }).join("");
    // How to set a key is the section's note; Restore defaults is the card's own button.
    var restore = U.block({ anchor: "keys-restore", cls: "toolbar" }, U.btn(t("keys.restore"), "keys-restore"));
    var pages = U.card(
      row({ anchor: "page-up", title: esc(label("keys.page_up")), ctl: U.sel("shortcuts.page_up") }) +
      row({ anchor: "page-down", title: esc(label("keys.page_down")), ctl: U.sel("shortcuts.page_down") }) +
      '<div class="card-foot">' + esc(t("keys.page_hint")) + "</div>");
    return U.pageHead(p) + U.section(t("keys.card"), U.card(rows + restore), t("keys.capture_hint")) + U.section(t("keys.page_card"), pages);
  }

  function options(path) {
    var items = {
      "voice.key_mode": [["tap", "keys.voice_tap"], ["hold", "keys.voice_hold"]],
      "shortcuts.page_up": [["", "keys.page_none"], ["-", "keys.page_minus"], [",", "keys.page_comma"], ["[", "keys.page_left_bracket"]],
      "shortcuts.page_down": [["", "keys.page_none"], ["=", "keys.page_equal"], [".", "keys.page_period"], ["]", "keys.page_right_bracket"]],
    }[path] || [];
    return items.map(function (o) { return { v: o[0], text: label(o[1]) }; });
  }

  // ---- what the boxes show
  function paint(i) {
    var el = box(i);
    if (!el) return;
    var c = values()[SLOTS[i].path];
    var capturing = state.capturing === i;
    el.classList.toggle("capturing", capturing);
    el.classList.toggle("has-arrow", !capturing && !!c && c.kind === "tap");
    el.querySelector(".kbox-text").textContent = capturing ? t("keys.press") : choiceText(c);
    var note = document.querySelector('#page [data-kbox-note="' + i + '"]');
    if (!note) return;
    var n = state.notice[i] || null;
    var hotkey = state.notes[i] || null;
    note.className = "kbox-note";
    if (n) {
      note.textContent = n.text;
      note.classList.add(n.error ? "error" : "info");
    } else if (hotkey && !capturing) {
      note.textContent = U.msg(hotkey);
      note.classList.add(hotkey.kind === "warning" ? "warning" : "info");
    } else {
      note.textContent = "";
    }
  }
  function paintAll() { for (var i = 0; i < SLOTS.length; ++i) paint(i); }

  function notice(i, text, error, keep) {
    clearTimeout(state.noticeTimer[i]);
    state.notice[i] = text ? { text: text, error: !!error, keep: !!keep } : null;
    paint(i);
    if (text && !keep) state.noticeTimer[i] = setTimeout(function () { state.notice[i] = null; paint(i); }, TAKEN_MS);
  }

  // Hotkeys of other programs and of Windows (checked by the program each time).
  function refreshNotes() {
    B.call("keys.notes").then(function (notes) { state.notes = notes || []; paintAll(); }).catch(function () {});
  }

  // ---- capturing
  var tapCandidate = null;
  var held = {};
  function startCapture(i) {
    if (state.capturing === i) return;
    if (state.capturing >= 0) stopCapture();
    state.capturing = i;
    state.hooked = false;
    tapCandidate = null;
    held = {};
    notice(i, "");
    paint(i);
    B.call("keys.captureStart", { slot: i }).then(function (r) {
      if (state.capturing === i) state.hooked = !!(r && r.hooked);
    }).catch(function () { if (state.capturing === i) { state.capturing = -1; paint(i); } });
  }
  function stopCapture() {
    var i = state.capturing;
    if (i < 0) return;
    state.capturing = -1;
    state.hooked = false;
    B.call("keys.captureStop", { slot: i }).catch(function () {});
    // Why the last key was refused belongs to the capture (the Win32 box's stop_capture).
    if (state.notice[i] && state.notice[i].keep) state.notice[i] = null;
    paint(i);
  }

  // The program's answer to a key (keys.press / keys.tap / keys.set, or the hook's keys.captured).
  function result(r) {
    if (!r || typeof r.slot !== "number") return;
    var i = r.slot;
    switch (r.outcome) {
    case "ignore":
      return;
    case "reject":
      // Still waiting for a key; the reason under the box.
      notice(i, t(r.message || "keys.unsupported"), true, true);
      return;
    case "taken":
      if (state.capturing === i) { state.capturing = -1; state.hooked = false; }
      notice(i, t("keys.taken", label(r.otherLabel || "")), true);
      return;
    case "set":
      if (state.capturing === i) { state.capturing = -1; state.hooked = false; }
      notice(i, "");
      if (r.view) window.ZhiyiApp.setView(r.view);
      refreshNotes();
      return;
    default:  // cancel
      if (state.capturing === i) { state.capturing = -1; state.hooked = false; }
      notice(i, "");
      paint(i);
    }
  }
  function send(type, args) {
    B.call(type, args).then(result).catch(function (e) { window.ZhiyiApp.footerError((e && e.text) || t("web.invalid_value")); });
  }
  function clear(i) {
    if (state.capturing === i) stopCapture();
    send("keys.set", { slot: i, choice: { kind: "none" } });
  }

  function sideMenu(i) {
    var c = values()[SLOTS[i].path];
    if (!c || c.kind !== "tap") return;
    var arrow = document.querySelector('#page [data-kbox-arrow="' + i + '"]');
    var items = [
      { v: "either", text: t("keys.side_either") },
      { v: "left", text: t("keys.side_only", tapText(c.key, "left")) },
      { v: "right", text: t("keys.side_only", tapText(c.key, "right")) },
    ];
    U.showMenu(arrow, items, c.side || "either", function (side) {
      send("keys.set", { slot: i, choice: { kind: "tap", key: c.key, side: side } });
      var el = box(i);
      if (el) el.focus();
    });
  }

  function onKeyDown(e) {
    var el = e.target.closest && e.target.closest("[data-kbox]");
    if (!el || document.querySelector("#menu-layer .menu")) return;  // the side menu has the keys
    var i = Number(el.dataset.kbox);
    if (state.capturing !== i) {
      // Not capturing: Space / Enter start, Delete / Backspace clear, Alt + Down / F4 the side menu.
      if ((e.key === " " || e.key === "Enter") && !e.ctrlKey && !e.altKey) { startCapture(i); e.preventDefault(); e.stopPropagation(); }
      else if ((e.key === "Delete" || e.key === "Backspace") && !e.ctrlKey && !e.altKey && !e.shiftKey) { clear(i); e.preventDefault(); e.stopPropagation(); }
      else if ((e.altKey && e.key === "ArrowDown") || e.key === "F4") { sideMenu(i); e.preventDefault(); e.stopPropagation(); }
      return;
    }
    if (e.key === "Tab" && !e.ctrlKey && !e.altKey && !e.shiftKey) { stopCapture(); return; }  // the focus moves on
    e.preventDefault();
    e.stopPropagation();
    if (state.hooked || e.repeat) return;  // the program has the keys
    if (MODIFIERS[e.code]) {
      tapCandidate = Object.keys(held).length === 0 ? e.code : null;
      held[e.code] = true;
      return;
    }
    tapCandidate = null;
    send("keys.press", { slot: i, code: e.code, ctrl: e.ctrlKey, alt: e.altKey, shift: e.shiftKey });
  }
  function onKeyUp(e) {
    var el = e.target.closest && e.target.closest("[data-kbox]");
    if (!el || state.capturing !== Number(el.dataset.kbox)) return;
    e.preventDefault();
    e.stopPropagation();
    var code = tapCandidate;
    tapCandidate = null;
    delete held[e.code];
    if (state.hooked || code !== e.code || /^Meta/.test(code)) return;
    send("keys.tap", { slot: state.capturing, key: code });
  }
  function onClick(e) {
    var arrow = e.target.closest("[data-kbox-arrow]");
    if (arrow) {
      e.stopPropagation();
      if (U.menuOpenFor(arrow)) U.closeMenu(false); else sideMenu(Number(arrow.dataset.kboxArrow));
      return;
    }
    var el = e.target.closest("[data-kbox]");
    if (el) { el.focus(); startCapture(Number(el.dataset.kbox)); return; }
    var act = e.target.closest('[data-act="keys-restore"]');
    if (act) {
      stopCapture();
      U.confirm(t("keys.restore"), t("keys.restore_confirm")).then(function (yes) {
        if (!yes) return;
        B.call("keys.restore").then(function (r) { if (r && r.view) window.ZhiyiApp.setView(r.view); refreshNotes(); })
          .catch(function (err) { window.ZhiyiApp.footerError((err && err.text) || t("web.invalid_value")); });
      });
    }
  }
  function onContextMenu(e) {
    var el = e.target.closest("[data-kbox]");
    if (!el) return;
    e.preventDefault();
    clear(Number(el.dataset.kbox));
  }
  function onFocusOut(e) {
    var el = e.target.closest && e.target.closest("[data-kbox]");
    if (el && state.capturing === Number(el.dataset.kbox) && !el.contains(e.relatedTarget)) stopCapture();
  }

  var root = null;
  function onCaptured(r) { if (root) result(r); }
  function mount(el) {
    root = el;
    state.capturing = -1;
    state.notes = [];
    state.notice = [];
    state.shown = "";
    el.addEventListener("keydown", onKeyDown, true);
    el.addEventListener("keyup", onKeyUp, true);
    el.addEventListener("click", onClick);
    el.addEventListener("contextmenu", onContextMenu);
    el.addEventListener("focusout", onFocusOut);
    B.on("keys.captured", onCaptured);
  }
  function unmount() {
    stopCapture();
    state.noticeTimer.forEach(clearTimeout);
    if (root) {
      root.removeEventListener("keydown", onKeyDown, true);
      root.removeEventListener("keyup", onKeyUp, true);
      root.removeEventListener("click", onClick);
      root.removeEventListener("contextmenu", onContextMenu);
      root.removeEventListener("focusout", onFocusOut);
    }
    B.off("keys.captured", onCaptured);
    root = null;
  }

  // After each view: the boxes; the hotkey notes again when a key changed.
  function update(view) {
    var v = (view && view.values) || {};
    var now = JSON.stringify(SLOTS.map(function (s) { return v[s.path]; }));
    if (now !== state.shown) { state.shown = now; refreshNotes(); }
    paintAll();
  }

  // Settings search (search.js): one entry per row, `id` = the row's anchor (U.row({anchor})).
  var search = [
    { id: "switch-ascii", title: "keys.switch", desc: "keys.switch_hint", path: "shortcuts.ascii_toggle", keywords: "中英切换 切换键 快捷键 shift ctrl hotkey shortcut ascii_composer.switch_key" },
    { id: "switch-style", title: "keys.style", desc: "keys.style_hint", path: "shortcuts.english_style", keywords: "输入方式 切换 快捷键 hotkey" },
    { id: "switch-punct", title: "keys.punct", path: "shortcuts.punct_toggle", keywords: "标点 中英文标点 快捷键 punctuation hotkey" },
    { id: "switch-shape", title: "keys.shape", path: "shortcuts.shape_toggle", keywords: "全角 半角 快捷键 full width hotkey" },
    { id: "switch-voice", title: "keys.voice", desc: "keys.voice_hint", path: "voice.key_mode", options: ["keys.voice_tap", "keys.voice_hold"], keywords: "语音输入 快捷键 按住说话 voice hotkey shortcuts.voice_input" },
    { id: "keys-restore", title: "keys.restore", desc: "keys.capture_hint", keywords: "恢复默认 重置 快捷键 reset default" },
    { id: "page-up", title: "keys.page_up", desc: "keys.page_hint", path: "shortcuts.page_up", options: ["keys.page_minus", "keys.page_comma", "keys.page_left_bracket", "keys.page_none"], keywords: "翻页 上翻 page up" },
    { id: "page-down", title: "keys.page_down", path: "shortcuts.page_down", options: ["keys.page_equal", "keys.page_period", "keys.page_right_bracket", "keys.page_none"], keywords: "翻页 下翻 page down" },
  ];

  window.ZhiyiPages.register({ id: "keys", render: render, options: options, update: update, mount: mount, unmount: unmount, search: search });
})();
