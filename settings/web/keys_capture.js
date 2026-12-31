// The switch-key boxes, shared by the Keys page (the four switch keys), the Voice page (the voice key,
// 2026-12-10: dev/settings_models_pages/DESIGN.md 2.4) and 高级模型 (改错 and 混输). A box captures a key: in the window the program's
// keyboard hook reads it first (before other programs' hotkeys and the IME, as the Win32 box) and sends
// keys.captured; without the hook (test mode) the page sends what it sees (keys.press / keys.tap). Every rule
// is in C++ (basic_view_model.cc keys::). Slots are the program's: 0 中英切换, 1 输入方式, 2 标点, 3 全/半角,
// 4 语音, 5 改错, 6 混输.
//
//   var boxes = ZhiyiKeyBoxes.create({ page: "keys", slots: [{slot, path, title}], restore: [slots], confirm: key })
//   boxes.box(slot) -> html of the box;  boxes.note(slot) -> html of its note line
//   boxes.mount(pageEl) / unmount() / update(view)
//   boxes.restore() asks, restores `restore` (keys.restore {slots}) and says which box of the other page it
//   cleared (with a button to go there)
(function () {
  "use strict";
  var U = window.ZhiyiUI;
  var B = window.ZhiyiBridge;
  var t = U.t, esc = U.esc, label = U.label;

  var MODIFIERS = { ShiftLeft: 1, ShiftRight: 1, ControlLeft: 1, ControlRight: 1, AltLeft: 1, AltRight: 1, MetaLeft: 1, MetaRight: 1 };
  var TAKEN_MS = 2500;  // the Win32 box's notice time
  var PAGE_ANCHOR = { keys: "switch-ascii", voice: "voice-key", playground: "uni-correct-key" };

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
  function app() { return window.ZhiyiApp; }

  function create(o) {
    var page = o.page;
    var slots = o.slots;
    var bySlot = {};
    slots.forEach(function (s) { bySlot[s.slot] = s; });
    var state = {
      capturing: -1,   // the box that waits for a key
      hooked: false,   // the program's hook reads the keys (the page only shows them)
      notes: [],       // keys.notes: one per slot
      notice: {},      // per slot: {text, error, keep} shown for a moment (taken, refused)
      noticeTimer: {},
      shown: "",       // the values the notes were checked for
    };
    var root = null;

    function el(i) { return root ? root.querySelector('[data-kbox="' + i + '"]') : null; }
    function values() { var v = app().view(); return (v && v.values) || {}; }

    function box(i) {
      return '<div class="kbox-wrap"><div class="kbox" role="button" tabindex="0" data-kbox="' + i + '" aria-haspopup="menu"' +
        ' aria-label="' + esc(label(bySlot[i].title)) + '"><span class="kbox-text" aria-live="polite"></span>' +
        '<button type="button" class="kbox-arrow" tabindex="-1" data-kbox-arrow="' + i + '" aria-label="' + esc(t("keys.side_either")) + '">' +
        U.svg('<path d="M3 4.5 6 7.5 9 4.5"/>', "0 0 12 12") + "</button></div></div>";
    }
    function note(i) { return '<span class="kbox-note" data-kbox-note="' + i + '"></span>'; }

    // ---- what the boxes show
    function paint(i) {
      var b = el(i);
      if (!b) return;
      var c = values()[bySlot[i].path];
      var capturing = state.capturing === i;
      b.classList.toggle("capturing", capturing);
      b.classList.toggle("has-arrow", !capturing && !!c && c.kind === "tap");
      b.querySelector(".kbox-text").textContent = capturing ? t("keys.press") : choiceText(c);
      var n = root.querySelector('[data-kbox-note="' + i + '"]');
      if (!n) return;
      var shown = state.notice[i] || null;
      var hotkey = state.notes[i] || null;
      n.className = "kbox-note";
      if (shown) {
        n.textContent = shown.text;
        n.classList.add(shown.error ? "error" : "info");
      } else if (hotkey && !capturing) {
        n.textContent = U.msg(hotkey);
        n.classList.add(hotkey.kind === "warning" ? "warning" : "info");
      } else {
        n.textContent = "";
      }
    }
    function paintAll() { slots.forEach(function (s) { paint(s.slot); }); }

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

    // "Taken by …": the box on another page says which page it is on.
    function takenText(r) {
      var other = label(r.otherLabel || "");
      if (r.otherPage && r.otherPage !== page) return t("keys.taken_on_page", other, t("nav." + r.otherPage));
      return t("keys.taken", other);
    }

    // The program's answer to a key (keys.press / keys.tap / keys.set, or the hook's keys.captured).
    function result(r) {
      if (!r || typeof r.slot !== "number" || !bySlot[r.slot]) return;
      var i = r.slot;
      switch (r.outcome) {
      case "ignore":
        return;
      case "reject":
        // Still waiting for a key; the reason under the box.
        notice(i, t(r.message || "keys.unsupported"), true, state.capturing === i);
        return;
      case "taken":
        if (state.capturing === i) { state.capturing = -1; state.hooked = false; }
        notice(i, takenText(r), true);
        return;
      case "set":
        if (state.capturing === i) { state.capturing = -1; state.hooked = false; }
        notice(i, "");
        if (r.view) app().setView(r.view);
        refreshNotes();
        return;
      default:  // cancel
        if (state.capturing === i) { state.capturing = -1; state.hooked = false; }
        notice(i, "");
        paint(i);
      }
    }
    function send(type, args) {
      B.call(type, args).then(result).catch(function (e) { app().footerError((e && e.text) || t("web.invalid_value")); });
    }
    function clear(i) {
      if (state.capturing === i) stopCapture();
      send("keys.set", { slot: i, choice: { kind: "none" } });
    }

    function sideMenu(i) {
      var c = values()[bySlot[i].path];
      if (!c || c.kind !== "tap") return;
      var arrow = root.querySelector('[data-kbox-arrow="' + i + '"]');
      var items = [
        { v: "either", text: t("keys.side_either") },
        { v: "left", text: t("keys.side_only", tapText(c.key, "left")) },
        { v: "right", text: t("keys.side_only", tapText(c.key, "right")) },
      ];
      U.showMenu(arrow, items, c.side || "either", function (side) {
        send("keys.set", { slot: i, choice: { kind: "tap", key: c.key, side: side } });
        var b = el(i);
        if (b) b.focus();
      });
    }

    // Restore defaults: only this page's boxes; a box of the other page that had one of these keys is
    // cleared by the program and named here, with a button to go and set it again.
    function restore() {
      stopCapture();
      return U.confirm(t("keys.restore"), t(o.confirm || "keys.restore_confirm")).then(function (yes) {
        if (!yes) return;
        return B.call("keys.restore", { slots: o.restore }).then(function (r) {
          if (r && r.blocked) {
            var why = r.blocked.other < 0 ? t("keys.conflict") : takenText(r.blocked);
            if (bySlot[r.blocked.slot]) notice(r.blocked.slot, why, true);
            else app().footerError(why);
            return;
          }
          if (r && r.view) app().setView(r.view);
          o.restore.forEach(function (slot) { notice(slot, ""); });
          refreshNotes();
          var gone = (r && r.cleared) || [];
          if (!gone.length) return;
          var first = gone[0];
          var text = first.slot === 4 ? t("keys.voice_cleared")
            : t("keys.other_cleared", label(first.label), t("nav." + first.page));
          return U.sheet(t("keys.restore"), text, [
            { id: "go", text: t("models.go"), primary: true },
            { id: "ok", text: t("button.ok") },
          ]).then(function (id) { if (id === "go") app().goTo(first.page, PAGE_ANCHOR[first.page]); });
        });
      }).catch(function (err) { app().footerError((err && err.text) || t("web.invalid_value")); });
    }

    function onKeyDown(e) {
      var b = e.target.closest && e.target.closest("[data-kbox]");
      if (!b || document.querySelector("#menu-layer .menu")) return;  // the side menu has the keys
      var i = Number(b.dataset.kbox);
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
      var b = e.target.closest && e.target.closest("[data-kbox]");
      if (!b || state.capturing !== Number(b.dataset.kbox)) return;
      e.preventDefault();
      e.stopPropagation();
      var code = tapCandidate;
      tapCandidate = null;
      delete held[e.code];
      if (state.hooked || code !== e.code || /^Meta/.test(code)) return;
      send("keys.tap", { slot: state.capturing, key: code });
    }
    function edit(i) {
      var b = el(i);
      if (b) { b.focus(); startCapture(i); }
    }
    function onClick(e) {
      var arrow = e.target.closest("[data-kbox-arrow]");
      if (arrow) {
        e.stopPropagation();
        if (U.menuOpenFor(arrow)) U.closeMenu(false); else sideMenu(Number(arrow.dataset.kboxArrow));
        return;
      }
      var b = e.target.closest("[data-kbox]");
      if (b) edit(Number(b.dataset.kbox));
    }
    function onContextMenu(e) {
      var b = e.target.closest("[data-kbox]");
      if (!b) return;
      e.preventDefault();
      clear(Number(b.dataset.kbox));
    }
    function onFocusOut(e) {
      var b = e.target.closest && e.target.closest("[data-kbox]");
      if (b && state.capturing === Number(b.dataset.kbox) && !b.contains(e.relatedTarget)) stopCapture();
    }
    // The hook's keys.captured goes to the page that captures (the one mounted).
    function onCaptured(r) { if (root) result(r); }

    function mount(pageEl) {
      root = pageEl;
      state.capturing = -1;
      state.notes = [];
      state.notice = {};
      state.shown = "";
      pageEl.addEventListener("keydown", onKeyDown, true);
      pageEl.addEventListener("keyup", onKeyUp, true);
      pageEl.addEventListener("click", onClick);
      pageEl.addEventListener("contextmenu", onContextMenu);
      pageEl.addEventListener("focusout", onFocusOut);
      B.on("keys.captured", onCaptured);
    }
    function unmount() {
      stopCapture();
      Object.keys(state.noticeTimer).forEach(function (k) { clearTimeout(state.noticeTimer[k]); });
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
      if (!root) return;
      var v = (view && view.values) || {};
      var now = JSON.stringify(slots.map(function (s) { return v[s.path]; }));
      if (now !== state.shown) { state.shown = now; refreshNotes(); }
      paintAll();
    }

    return { box: box, note: note, edit: edit, mount: mount, unmount: unmount, update: update, restore: restore };
  }

  window.ZhiyiKeyBoxes = { create: create, choiceText: choiceText };
})();
