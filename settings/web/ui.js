// Zhiyi IME settings: texts, icons and the building blocks of the pages, from
// dev/settings_web/prototype (the approved look). Texts come from data/ui.<lang>.json through the
// host (app.init); nothing is written in here. Everything is on window.ZhiyiUI (U below).
//
// Pages (one file each: pages/<id>.js + pages/<id>.css; app.js loads every id of PAGES):
//   ZhiyiPages.register({id, render(p) -> html, options(path, view) -> items, update(view),
//                        mount(pageEl), unmount(), search: [...], panels(), reveal(idOrAnchor), key(e), home()})
//   A page with sub-pages (Languages & input) lists them (panels() -> ids) and opens one by its id or
//   by a search anchor in it (reveal; app.js goTo and the self-test); key(e) -> true: the page took a
//   key app.js would otherwise see (Esc / Alt+← back to the list).
//   home(): its sidebar entry clicked while it is open (back to the list).
//   Search entries: format in search.js. Config rows: data-path + data-kind (sw, seg, sel)
//   are synced from the view by app.js; other controls are the page's own (mount/update).
//
// Texts          t(key, args...)  msg({key, args})  label(key) (no trailing colon)  esc(text)  fill()
// Rows           row({title, desc, ctl, cls, attrs, anchor})  section(title, body, desc)  card(inner)
//                (section without a title: the first one of a page only; style.css keeps its spacing)
//                labelRows(root): a row's switch / select / segmented control is named by its
//                title and described by its description (aria-labelledby / -describedby; app.js)
//                nobreak(html): dates and number ranges in escaped text kept on one line
//                collapsible(path, inner)  pageHead(p)  tile(p)  svg(paths, viewBox)
//                anchor: the row's search id (data-anchor); search.js scrolls to it and flashes it.
//                block({anchor, id, cls}, inner): a search place that is not a row (a list, a toolbar)
// Controls       sw(path)  seg(path, [[value, key], ...])  sel(path, cls)  btn(text, act, extra)
// Menus          showMenu(button, items, current, onChoose)  closeMenu()
// List / table   list({id, cols: [{title, width}], rows: [{id, cells: [html], cls}], multi, empty, label})
//                bindList(el, {onSelect(ids), onActivate(id)}) -> {selected(), select(ids)}
//                cells are HTML: escape user and plugin text with esc().
// Confirm        sheet(title, text, [{id, text, primary, danger}]) -> Promise<id> (Esc: the last one)
//                confirm(title, text, {ok, cancel, danger, focusCancel}) -> Promise<boolean>; a danger
//                one (deleting, clearing) starts on Cancel, as the Win32 boxes' MB_DEFBUTTON2
// Drawer / sheet drawer({title, body, buttons, wide, center, onOpen(panel), onButton(id, panel)})
//                -> Promise<id> ("cancel" for Esc, the close button or the scrim). onButton returning
//                false (or a Promise of false) keeps it open. Focus is trapped; it returns on close.
//                closeDrawer(id) closes the open one from outside.
// Key capture    keyField(slot, text) -> html;  bindKeyField(el, {onKey(spec), onClear(), onCancel()})
//                spec {code: "KeyF", ctrl, alt, shift, sides: {ctrl: "left"|"right", ...}} or
//                {tap: "ShiftLeft"|"ShiftRight"|"ControlLeft"|"ControlRight"|"AltLeft"|"AltRight"}
//                (KeyboardEvent.code; the browser accelerators are off, DESIGN §4.4). keyText(spec).
//                Esc cancels, Delete / Backspace / right click clear; checks are in C++ (keys.check).
// Reorder        sortable(root, {onMove(grip, to), onPreview(grip, to), onCancel(grip)}) -> {destroy()}: rows ([data-drow])
//                move within their parent by a handle ([data-grip]) inside them, dragged (Pointer
//                Events) or Alt+↑/↓ (↑/↓ alone on the handle). onMove(grip, to): the row's new index
//                among its list's rows (the page saves it and draws the list again); onPreview while
//                dragging (to = null: dropped or cancelled). sortableKey(e): Esc cancels a drag.
// Progress       progressRow({id, title, cancel}) -> html;  trackJob(job, rowEl, {onProgress(data),
//                onDone(ok, resultOrError)}) -> {cancel()}; the host's job.progress {done, total, text}
//                / job.done events (WebApi::start_job). The row's cancel button sends job.cancel.
// Toast          toast(text, kind) (kind "error": red icon, stays longer)
// File dialogs   never from the page: the page sends its own message ("skin.import") and the host
//                opens the dialog (WebApiHost::pick_file, web_api.h); the page shows the result.
(function () {
  "use strict";

  var strings = {};
  var missing = new Set();  // keys asked for but not in the strings (the self-test reports them)

  function fill(s, args) {
    return s.replace(/\{(\d+)\}/g, function (m, i) { return args[i] !== undefined ? String(args[i]) : m; });
  }
  function t(key) {
    var args = Array.prototype.slice.call(arguments, 1);
    var s = strings[key];
    if (typeof s !== "string") { missing.add(key); s = key; }
    return fill(s, args);
  }
  // A {key, args} message from the host; args may nest the same form (aux_status).
  function msg(m) {
    if (!m || typeof m !== "object") return "";
    var args = (m.args || []).map(function (a) { return a && typeof a === "object" ? msg(a) : a; });
    return t.apply(null, [m.key].concat(args));
  }
  // "中文输入：" -> "中文输入" (the Win32 labels end with a colon; rows do not).
  function label(key) { return t(key).replace(/\s*[:：]\s*$/, ""); }
  function esc(s) {
    return String(s).replace(/[&<>"']/g, function (c) {
      return { "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;", "'": "&#39;" }[c];
    });
  }

  var ICON = {
    input: '<path d="M3.5 6.5h9M8 4.5v2M5.2 6.5c.9 3.6 3.4 6.4 6.6 7.6M10.8 6.5c-.9 3.6-3.4 6.4-6.6 7.6"/><path d="M13.5 20l3.4-8.5 3.4 8.5M14.7 17.2h4.4"/>',
    general: '<path d="M4 7h9M17 7h3M4 17h3M11 17h9"/><circle cx="15" cy="7" r="2"/><circle cx="9" cy="17" r="2"/>',
    skin: '<path d="M12 3.5a8.5 8.5 0 1 0 0 17c1 0 1.5-.7 1.5-1.5 0-.8-.6-1.2-.6-2 0-.9.7-1.5 1.5-1.5h2.1a4 4 0 0 0 4-4C20.5 7 16.7 3.5 12 3.5z"/><path d="M7.5 11.5h0M10 7.8h0M14.5 7.8h0" stroke-width="2.6"/>',
    keys: '<rect x="3" y="6.5" width="18" height="11" rx="2.2"/><path d="M7 10.5h0M10.3 10.5h0M13.7 10.5h0M17 10.5h0" stroke-width="2.2"/><path d="M8 14.3h8"/>',
    dictionary: '<path d="M5.5 18.5V5.2c0-.9.7-1.7 1.7-1.7H18.5v13.2H7.2c-.9 0-1.7.8-1.7 1.8s.8 1.9 1.7 1.9h11.3"/><path d="M9.5 8h5"/>',
    wordlists: '<path d="M9.5 6.5h10M9.5 12h10M9.5 17.5h10"/><path d="M5 6.5h0M5 12h0M5 17.5h0" stroke-width="2.6"/>',
    phrases: '<path d="M13.2 3.5 5.5 13.2h5.8l-1 7.3 7.7-9.7h-5.8z"/>',
    voice: '<rect x="9" y="3.5" width="6" height="10.5" rx="3"/><path d="M5.8 11.2a6.2 6.2 0 0 0 12.4 0M12 17.5v3"/>',
    learning: '<path d="M2.5 9.2 12 4.5l9.5 4.7L12 14z"/><path d="M6.5 11.2v4.6c0 1.4 2.5 2.9 5.5 2.9s5.5-1.5 5.5-2.9v-4.6M21.5 9.2v5"/>',
    models: '<path d="M11 3.5l1.7 4.8 4.8 1.7-4.8 1.7L11 16.5l-1.7-4.8L4.5 10l4.8-1.7z"/><path d="M18 14.5l.8 2.2 2.2.8-2.2.8-.8 2.2-.8-2.2-2.2-.8 2.2-.8z"/>',
    playground: '<path d="M9.3 3.5h5.4M10.4 3.5v5.7l-5 8.7a1.7 1.7 0 0 0 1.5 2.6h10.2a1.7 1.7 0 0 0 1.5-2.6l-5-8.7V3.5"/><path d="M8 14.8h8"/>',
    advanced: '<path d="M14.6 6.2a3.9 3.9 0 0 0-5.2 4.9l-5 5a1.6 1.6 0 0 0 2.3 2.3l5-5a3.9 3.9 0 0 0 4.9-5.2l-2.4 2.4-2.1-.5-.5-2.1z"/>',
    profile: '<circle cx="12" cy="8.5" r="3.8"/><path d="M4.8 20c.9-3.7 3.7-5.8 7.2-5.8s6.3 2.1 7.2 5.8"/>',
    privacy: '<path d="M12 3.2 19 6v5.2c0 4.6-3.1 8-7 9.6-3.9-1.6-7-5-7-9.6V6z"/><path d="m9 12 2.1 2.1L15.2 10"/>',
    update: '<path d="M19.5 11A7.5 7.5 0 0 0 6 6.6M4.5 3.8v3.4h3.4M4.5 13A7.5 7.5 0 0 0 18 17.4M19.5 20.2v-3.4h-3.4"/>',
    about: '<circle cx="12" cy="12" r="8.5"/><path d="M12 11v5.2"/><path d="M12 7.8h0" stroke-width="2.4"/>',
  };
  var I = {
    chevron: '<path d="M3 4.5 6 7.5 9 4.5"/>',
    check: '<path d="M3 8.5 6.5 12 13 4.5"/>',
    ok: '<path d="M4 10.5 8 14.5 16 6"/>',
    error: '<circle cx="10" cy="10" r="7.5"/><path d="M10 6v5"/><path d="M10 14h0" stroke-width="2.4"/>',
  };
  function svg(paths, vb) { return '<svg viewBox="' + (vb || "0 0 24 24") + '" aria-hidden="true">' + paths + "</svg>"; }

  // The 16 pages (settings_pages.h kWebPageIds: Languages & input first (issue #62; it took the Fuzzy page's
  // place), Voice since 2026-12-10, Profile since issue #78, Playground); `sep` draws a line after one.
  var PAGES = [
    { id: "input", key: "nav.input" },
    { id: "general", key: "nav.general" },
    { id: "skin", key: "nav.skin" },
    { id: "keys", key: "nav.keys", sep: true },
    { id: "dictionary", key: "nav.dictionary" },
    { id: "wordlists", key: "nav.wordlists" },
    { id: "phrases", key: "nav.phrases" },
    { id: "voice", key: "nav.voice" },
    { id: "learning", key: "nav.learning", sep: true },
    { id: "models", key: "nav.models" },
    { id: "advanced", key: "nav.advanced" },
    { id: "playground", key: "nav.playground", sep: true },
    { id: "profile", key: "nav.profile" },
    { id: "privacy", key: "nav.privacy" },
    { id: "update", key: "nav.update" },
    { id: "about", key: "nav.about" },
  ];
  function tile(p) { return '<span class="tile t-' + p.id + '">' + svg(ICON[p.id]) + "</span>"; }
  function pageHead(p) {
    return '<div class="page-head">' + tile(p) + '<div><h1 class="page-title">' + esc(t(p.key)) + "</h1></div></div>";
  }

  // ---- building blocks; `path` is the config path (settings_view_model.h general::paths())
  function sw(path) {
    return '<button class="switch" type="button" role="switch" data-path="' + path + '" data-kind="switch" aria-checked="false"></button>';
  }
  // options: [[value, textKey], ...]; values may be strings or booleans.
  // A radio group (DESIGN §8): one Tab stop, the arrows choose (app.js); app.js sync() sets
  // aria-checked and moves the stop to the chosen one.
  function seg(path, options) {
    return '<div class="seg no-anim" role="radiogroup" data-path="' + path + '" data-kind="seg"><span class="seg-thumb"></span>' +
      options.map(function (o, i) {
        return '<button type="button" role="radio" data-v="' + esc(JSON.stringify(o[0])) + '" aria-checked="false" tabindex="' + (i ? "-1" : "0") + '">' + esc(label(o[1])) + "</button>";
      }).join("") + "</div>";
  }
  function sel(path, cls) {
    return '<button type="button" class="select ' + (cls || "") + '" data-path="' + path + '" data-kind="select" aria-haspopup="listbox" aria-expanded="false"><span class="val"></span>' +
      svg(I.chevron, "0 0 12 12") + "</button>";
  }
  function btn(text, act, extra) {
    return '<button type="button" class="btn small" data-act="' + act + '"' + (extra || "") + ">" + esc(text) + "</button>";
  }
  function row(o) {
    var ctl = o.ctl || "";
    var stack = /class="(select|seg|num)/.test(ctl) ? " stack" : "";
    var anchor = o.anchor ? ' data-anchor="' + esc(o.anchor) + '"' : "";
    return '<div class="row ' + (o.cls || "") + stack + '"' + anchor + (o.attrs || "") + '><div class="row-text"><div class="row-title">' + o.title + "</div>" +
      (o.desc ? '<div class="row-desc' + (o.descCls ? " " + o.descCls : "") + '"' + (o.descAttrs || "") + ">" + o.desc + "</div>" : "") +
      '</div><div class="row-ctl">' + ctl + "</div></div>";
  }
  function section(title, body, desc) {
    return '<section class="section">' + (title ? '<h2 class="section-title">' + esc(title) + "</h2>" : "") +
      (desc ? '<p class="section-desc">' + esc(desc) + "</p>" : "") + body + "</section>";
  }
  // A row's control without a name of its own (a switch, a list button showing its value, a
  // segmented group) is named by the row's title and described by its description (DESIGN §8).
  var labelSeq = 0;
  function idOf(el, suffix) {
    if (!el.id) el.id = "lbl-" + (++labelSeq) + suffix;
    return el.id;
  }
  function labelRows(root) {
    (root || document).querySelectorAll(".row:not([data-labelled])").forEach(function (r) {
      r.setAttribute("data-labelled", "");
      var title = r.querySelector(":scope > .row-text > .row-title");
      var desc = r.querySelector(":scope > .row-text > .row-desc");
      if (!title || !title.textContent.trim()) return;
      r.querySelectorAll(":scope > .row-ctl > [role=switch], :scope > .row-ctl > .select, :scope > .row-ctl > .seg").forEach(function (c) {
        if (c.hasAttribute("aria-label") || c.hasAttribute("aria-labelledby")) return;
        var ids = idOf(title, "t");
        var val = c.classList.contains("select") && c.querySelector(".val");
        if (val) ids += " " + idOf(val, "v");  // the title, then the value shown
        c.setAttribute("aria-labelledby", ids);
        if (desc && desc.textContent.trim()) c.setAttribute("aria-describedby", idOf(desc, "d"));
      });
    });
  }
  // Escaped text with its dates ("2026-12-09 12:00") and number ranges ("0–1024") kept on one line.
  function nobreak(html) {
    return String(html).replace(/\d{4}-\d{1,2}-\d{1,2}(?: \d{1,2}:\d{2}(?::\d{2})?)?|\d+[–~～-]\d+/g, function (m) {
      return '<span class="nowrap">' + m + "</span>";
    });
  }
  function card(inner) { return '<div class="card">' + inner + "</div>"; }
  function block(o, inner) {
    return "<div" + (o.id ? ' id="' + esc(o.id) + '"' : "") + (o.cls ? ' class="' + esc(o.cls) + '"' : "") +
      (o.anchor ? ' data-anchor="' + esc(o.anchor) + '"' : "") + ">" + (inner || "") + "</div>";
  }
  function collapsible(path, inner) {
    return '<div class="collapsible" data-show="' + path + '"><div class="inner">' + inner + "</div></div>";
  }

  // ---- segmented thumbs
  function placeThumbs(noAnim) {
    document.querySelectorAll(".seg").forEach(function (s) {
      var on = s.querySelector('button[aria-checked="true"], button[aria-pressed="true"], button[aria-selected="true"]');
      var th = s.querySelector(".seg-thumb");
      if (!th) return;
      if (!on) { th.style.width = "0"; return; }
      if (noAnim) s.classList.add("no-anim");
      th.style.width = on.offsetWidth + "px";
      th.style.transform = "translateX(" + on.offsetLeft + "px)";
      if (noAnim) setTimeout(function () { s.classList.remove("no-anim"); }, 50);
    });
  }

  // ---- list menus (a listbox under the button; keyboard as the prototype)
  var openMenu = null;
  function closeMenu(focusButton) {
    if (!openMenu) return;
    var b = openMenu.button;
    b.setAttribute("aria-expanded", "false");
    b.removeAttribute("aria-activedescendant");
    b.removeAttribute("aria-controls");
    document.getElementById("menu-layer").innerHTML = "";
    openMenu = null;
    if (focusButton) b.focus();
  }
  // items: [{v, text, sub, disabled} | {sep: true}]; onChoose(v); a disabled item is shown, never chosen.
  function showMenu(button, items, current, onChoose) {
    closeMenu(false);
    var r = button.getBoundingClientRect();
    var layer = document.getElementById("menu-layer");
    layer.innerHTML = '<div class="menu" role="listbox" id="menu-list">' + items.map(function (o, i) {
      if (o.sep) return '<div class="menu-sep" role="separator"></div>';
      var on = JSON.stringify(o.v) === JSON.stringify(current);
      return '<button type="button" class="menu-item" role="option" id="menu-item-' + i + '" tabindex="-1" data-i="' + i + '" aria-selected="' + on + '"' + (o.disabled ? ' aria-disabled="true"' : "") + '><span class="check">' +
        (on ? svg(I.check, "0 0 16 16") : "") + "</span><span>" + esc(o.text) + (o.sub ? "<small>" + esc(o.sub) + "</small>" : "") + "</span></button>";
    }).join("") + "</div>";
    var menu = layer.querySelector(".menu");
    menu.style.minWidth = r.width + "px";
    var h = menu.offsetHeight, w = menu.offsetWidth;
    var below = window.innerHeight - r.bottom;
    menu.style.top = (below > h + 12 ? r.bottom + 4 : Math.max(8, r.top - h - 4)) + "px";
    menu.style.left = Math.max(8, Math.min(r.left, window.innerWidth - w - 8)) + "px";
    button.setAttribute("aria-expanded", "true");
    button.setAttribute("aria-controls", "menu-list");
    var buttons = Array.prototype.slice.call(menu.querySelectorAll(".menu-item"));
    var active = Math.max(0, buttons.findIndex(function (x) { return x.getAttribute("aria-selected") === "true"; }));
    // The focus stays on the button; a screen reader follows the active item (aria-activedescendant).
    function setActive(i) {
      active = i;
      buttons.forEach(function (x, j) { x.classList.toggle("active", j === i); });
      if (buttons[i]) {
        buttons[i].scrollIntoView({ block: "nearest" });
        button.setAttribute("aria-activedescendant", buttons[i].id);
      }
    }
    setActive(active);
    buttons.forEach(function (x, j) {
      x.addEventListener("mouseenter", function () { setActive(j); });
      x.addEventListener("click", function () {
        if (items[+x.dataset.i].disabled) return;
        var v = items[+x.dataset.i].v;
        closeMenu(true);
        onChoose(v);
      });
    });
    openMenu = {
      button: button,
      key: function (e) {
        var n = buttons.length;
        if (!n) return false;
        if (e.key === "ArrowDown") setActive((active + 1) % n);
        else if (e.key === "ArrowUp") setActive((active - 1 + n) % n);
        else if (e.key === "Enter" || e.key === " ") buttons[active].click();
        else if (e.key === "Escape" || e.key === "Tab") closeMenu(true);
        else return false;
        return true;
      },
    };
  }
  function menuKey(e) { return openMenu ? openMenu.key(e) : false; }
  function menuOpenFor(button) { return !!openMenu && openMenu.button === button; }
  document.addEventListener("mousedown", function (e) {
    if (openMenu && !e.target.closest(".menu") && !e.target.closest("[data-kind=select]")) closeMenu(false);
  });
  // mousedown on the open menu's own button leaves it open: the click then closes it (toggle).

  // ---- in-page confirm (DESIGN §13 item 6). buttons: [{id, text, primary}]; resolves with an id
  // (Escape: the last button, which is the cancel one).
  var sheetOpen = null;
  function sheet(title, text, buttons) {
    return new Promise(function (resolve) {
      closeMenu(false);
      var layer = document.getElementById("sheet-layer");
      var before = document.activeElement;
      layer.innerHTML = '<div class="sheet" role="alertdialog" aria-modal="true" aria-labelledby="sheet-title" aria-describedby="sheet-text">' +
        '<h2 id="sheet-title">' + esc(title) + '</h2><div class="sheet-text" id="sheet-text">' + esc(text) + '</div><div class="sheet-buttons">' +
        buttons.map(function (b) {
          return '<button type="button" class="btn' + (b.primary ? " btn-primary" : "") + (b.danger ? " danger" : "") + '" data-sheet="' + esc(b.id) + '"' + (b.focus ? " data-focus" : "") + ">" + esc(b.text) + "</button>";
        }).join("") + "</div></div>";
      layer.hidden = false;
      function done(id) {
        layer.hidden = true;
        layer.innerHTML = "";
        sheetOpen = null;
        if (before && before.focus) before.focus();
        resolve(id);
      }
      layer.querySelectorAll("[data-sheet]").forEach(function (b) {
        b.addEventListener("click", function () { done(b.dataset.sheet); });
      });
      sheetOpen = { cancel: function () { done(buttons[buttons.length - 1].id); }, layer: layer };
      // The button with `focus` (a "No" default, as MB_DEFBUTTON2), else the primary one.
      var primary = layer.querySelector("[data-focus]") || layer.querySelector(".btn-primary") || layer.querySelector("[data-sheet]");
      if (primary) primary.focus();
    });
  }
  function sheetKey(e) {
    if (!sheetOpen) return false;
    if (e.key === "Escape") { sheetOpen.cancel(); return true; }
    if (e.key === "Tab") { trapTab(sheetOpen.layer, e); return true; }  // keep the focus in the sheet
    return false;
  }
  function sheetIsOpen() { return !!sheetOpen; }
  function confirm(title, text, o) {
    o = o || {};
    return sheet(title, text, [
      { id: "ok", text: o.ok || t("button.ok"), primary: !o.danger, danger: !!o.danger },
      // Deleting or clearing starts on Cancel: Enter alone never loses data (MB_DEFBUTTON2).
      { id: "cancel", text: o.cancel || t("button.cancel"), focus: !!(o.focusCancel || o.danger) },
    ]).then(function (id) { return id === "ok"; });
  }

  // ---- focus inside a layer
  function focusables(root) {
    return Array.prototype.slice.call(root.querySelectorAll(
      'button, [href], input, select, textarea, [tabindex]:not([tabindex="-1"])')).filter(function (e) {
      // Not a roving item's other stops (tabindex -1: arrows reach them) nor a folded-away control.
      return !e.disabled && e.getAttribute("aria-hidden") !== "true" && e.getAttribute("tabindex") !== "-1" &&
        e.getClientRects().length > 0 && getComputedStyle(e).visibility !== "hidden";
    });
  }
  function trapTab(root, e) {
    var items = focusables(root);
    if (!items.length) return;
    var i = items.indexOf(document.activeElement);
    var next = e.shiftKey ? (i <= 0 ? items.length - 1 : i - 1) : (i + 1) % items.length;
    items[next].focus();
  }

  // ---- drawer: an in-page panel over the page (the old modal dialogs: phrase editor, add words,
  // my word table, punctuation table, scheme manager). Right side; `center` for a centred sheet.
  var drawerOpen = null;
  function drawer(o) {
    return new Promise(function (resolve) {
      closeMenu(false);
      if (drawerOpen) drawerOpen.close("cancel");
      var layer = document.getElementById("drawer-layer");
      var before = document.activeElement;
      var buttons = o.buttons || [];
      layer.className = "drawer-layer" + (o.center ? " center" : "");
      layer.innerHTML = '<div class="drawer-scrim" data-drawer-scrim></div><div class="drawer' + (o.wide ? " wide" : "") +
        '" role="dialog" aria-modal="true" aria-labelledby="drawer-title"><div class="drawer-head"><h2 id="drawer-title">' + esc(o.title || "") +
        '</h2><button type="button" class="drawer-x" data-drawer-close aria-label="' + esc(t("button.cancel")) + '">' +
        svg('<path d="M5 5l10 10M15 5 5 15"/>', "0 0 20 20") + '</button></div><div class="drawer-body">' + (o.body || "") + "</div>" +
        (buttons.length ? '<div class="drawer-foot">' + buttons.map(function (b) {
          return '<button type="button" class="btn' + (b.primary ? " btn-primary" : "") + (b.danger ? " danger" : "") + '" data-drawer="' + esc(b.id) + '">' + esc(b.text) + "</button>";
        }).join("") + "</div>" : "") + "</div>";
      layer.hidden = false;
      var panel = layer.querySelector(".drawer");
      var closed = false;
      function close(id) {
        if (closed) return;
        closed = true;
        layer.hidden = true;
        layer.innerHTML = "";
        drawerOpen = null;
        if (before && before.focus && document.contains(before)) before.focus();
        resolve(id);
      }
      function press(id) {
        var keep = o.onButton ? o.onButton(id, panel) : true;
        Promise.resolve(keep).then(function (k) { if (k !== false) close(id); });
      }
      layer.querySelector("[data-drawer-scrim]").addEventListener("click", function () { close("cancel"); });
      layer.querySelector("[data-drawer-close]").addEventListener("click", function () { close("cancel"); });
      layer.querySelectorAll("[data-drawer]").forEach(function (b) {
        b.addEventListener("click", function () { press(b.dataset.drawer); });
      });
      drawerOpen = { close: close, layer: layer, panel: panel };
      if (o.onOpen) o.onOpen(panel);
      var first = focusables(panel.querySelector(".drawer-body"))[0] || panel.querySelector(".btn-primary") || panel.querySelector("[data-drawer-close]");
      if (first) first.focus();
    });
  }
  function closeDrawer(id) { if (drawerOpen) drawerOpen.close(id || "cancel"); }
  function drawerIsOpen() { return !!drawerOpen; }
  function drawerKey(e) {
    if (!drawerOpen || sheetOpen) return false;
    if (e.key === "Escape") { if (!openMenu) drawerOpen.close("cancel"); return !openMenu; }
    if (e.key === "Tab") { trapTab(drawerOpen.panel, e); return true; }
    return false;
  }

  // ---- list / table with selection (role listbox; rows are options with cells)
  function list(o) {
    var cols = o.cols || [];
    var head = cols.some(function (c) { return c.title; }) ? '<div class="list-head" aria-hidden="true">' +
      cols.map(function (c) { return '<span class="list-cell">' + esc(c.title || "") + "</span>"; }).join("") + "</div>" : "";
    var rows = (o.rows || []).map(function (r, i) {
      return '<div class="list-row ' + (r.cls || "") + '" role="option" id="' + esc(o.id + "-r" + i) + '" data-id="' + esc(r.id) +
        '" aria-selected="false">' + (r.cells || []).map(function (c) { return '<span class="list-cell">' + c + "</span>"; }).join("") + "</div>";
    }).join("");
    return '<div class="list" data-list="' + esc(o.id) + '" data-cols="' + esc(cols.map(function (c) { return c.width || "1fr"; }).join(" ")) + '">' + head +
      '<div class="list-body" role="listbox" tabindex="0"' + (o.multi ? ' aria-multiselectable="true"' : "") +
      (o.label ? ' aria-label="' + esc(o.label) + '"' : "") + ">" +
      (rows || '<div class="list-empty">' + esc(o.empty || "") + "</div>") + "</div></div>";
  }
  function bindList(el, h) {
    h = h || {};
    var body = el.querySelector(".list-body");
    var multi = body.getAttribute("aria-multiselectable") === "true";
    // Column widths through the CSSOM (the CSP blocks style attributes, not this).
    var widths = el.dataset.cols;
    el.querySelectorAll(".list-head, .list-row").forEach(function (r) { r.style.gridTemplateColumns = widths; });
    var rows = function () { return Array.prototype.slice.call(body.querySelectorAll(".list-row")); };
    var anchorIndex = -1, active = -1;
    function selected() { return rows().filter(function (r) { return r.getAttribute("aria-selected") === "true"; }).map(function (r) { return r.dataset.id; }); }
    function setActive(i) {
      var all = rows();
      if (!all.length) return;
      active = Math.max(0, Math.min(i, all.length - 1));
      all.forEach(function (r, j) { r.classList.toggle("active", j === active); });
      body.setAttribute("aria-activedescendant", all[active].id);
      all[active].scrollIntoView({ block: "nearest" });
    }
    function select(ids, notify) {
      rows().forEach(function (r) { r.setAttribute("aria-selected", String(ids.indexOf(r.dataset.id) >= 0)); });
      if (notify !== false && h.onSelect) h.onSelect(selected());
    }
    function pick(i, e) {
      var all = rows();
      if (!all[i]) return;
      var id = all[i].dataset.id;
      if (multi && e && (e.ctrlKey || e.metaKey)) {
        var now = selected();
        select(now.indexOf(id) >= 0 ? now.filter(function (x) { return x !== id; }) : now.concat([id]));
        anchorIndex = i;
      } else if (multi && e && e.shiftKey && anchorIndex >= 0) {
        var a = Math.min(anchorIndex, i), b = Math.max(anchorIndex, i);
        select(all.slice(a, b + 1).map(function (r) { return r.dataset.id; }));
      } else {
        select([id]);
        anchorIndex = i;
      }
      setActive(i);
    }
    body.addEventListener("click", function (e) {
      var r = e.target.closest(".list-row");
      if (r && !e.target.closest("button, a, input")) pick(rows().indexOf(r), e);
    });
    body.addEventListener("dblclick", function (e) {
      var r = e.target.closest(".list-row");
      if (r && h.onActivate && !e.target.closest("button, a, input")) h.onActivate(r.dataset.id);
    });
    body.addEventListener("keydown", function (e) {
      var n = rows().length;
      if (!n) return;
      var i = active < 0 ? 0 : active;
      if (e.key === "ArrowDown") pick(Math.min(n - 1, active < 0 ? 0 : i + 1), multi && e.shiftKey ? e : null);
      else if (e.key === "ArrowUp") pick(Math.max(0, i - 1), multi && e.shiftKey ? e : null);
      else if (e.key === "Home") pick(0, null);
      else if (e.key === "End") pick(n - 1, null);
      else if (e.key === " " && multi) pick(i, { ctrlKey: true });
      else if (e.key === "Enter" && h.onActivate && active >= 0) h.onActivate(rows()[active].dataset.id);
      else if ((e.key === "a" || e.key === "A") && e.ctrlKey && multi) select(rows().map(function (r) { return r.dataset.id; }));
      else return;
      e.preventDefault();
      e.stopPropagation();
    });
    return { selected: selected, select: function (ids) { select(ids, false); } };
  }

  // ---- key capture field (DESIGN §5.4): focusable, not editable, so the IME does not compose in it
  var MODIFIER_CODES = { ShiftLeft: 1, ShiftRight: 1, ControlLeft: 1, ControlRight: 1, AltLeft: 1, AltRight: 1, MetaLeft: 1, MetaRight: 1 };
  function keyField(slot, text) {
    return '<div class="keyfield" role="button" tabindex="0" data-keyfield="' + esc(slot) + '" aria-live="polite"><span class="keyfield-text">' + esc(text || "") + "</span></div>";
  }
  function keyText(spec) {
    if (!spec) return "";
    var side = function (code) { return /Right$/.test(code) ? " (" + t("keys.side_right") + ")" : /Left$/.test(code) ? " (" + t("keys.side_left") + ")" : ""; };
    var name = function (code) {
      if (/^Key[A-Z]$/.test(code)) return code.slice(3);
      if (/^Digit\d$/.test(code)) return code.slice(5);
      if (/^Numpad/.test(code)) return "Num " + code.slice(6);
      return ({ ShiftLeft: "Shift", ShiftRight: "Shift", ControlLeft: "Ctrl", ControlRight: "Ctrl", AltLeft: "Alt", AltRight: "Alt",
        Space: "Space", Backquote: "`", Minus: "-", Equal: "=", BracketLeft: "[", BracketRight: "]", Backslash: "\\", Semicolon: ";",
        Quote: "'", Comma: ",", Period: ".", Slash: "/", CapsLock: "CapsLock" })[code] || code;
    };
    if (spec.tap) return name(spec.tap) + side(spec.tap);
    var parts = [];
    if (spec.ctrl) parts.push("Ctrl");
    if (spec.alt) parts.push("Alt");
    if (spec.shift) parts.push("Shift");
    parts.push(name(spec.code));
    return parts.join(" + ");
  }
  function bindKeyField(el, h) {
    h = h || {};
    var down = {};      // modifier codes held
    var tapCandidate = null;
    el.addEventListener("keydown", function (e) {
      if (e.key === "Tab" && !e.ctrlKey && !e.altKey) return;  // the focus moves on
      e.preventDefault();
      e.stopPropagation();
      if (e.repeat) return;
      var mods = e.ctrlKey || e.altKey || e.shiftKey || e.metaKey;
      if (e.code === "Escape" && !mods) { tapCandidate = null; if (h.onCancel) h.onCancel(); return; }
      if ((e.code === "Delete" || e.code === "Backspace") && !mods) { tapCandidate = null; if (h.onClear) h.onClear(); return; }
      if (MODIFIER_CODES[e.code]) {
        // Pressed alone so far: a tap if it is let go before any other key.
        tapCandidate = Object.keys(down).length === 0 ? e.code : null;
        down[e.code] = true;
        return;
      }
      tapCandidate = null;
      var sides = {};
      Object.keys(down).forEach(function (code) {
        var m = /^(Shift|Control|Alt)(Left|Right)$/.exec(code);
        if (m) sides[{ Shift: "shift", Control: "ctrl", Alt: "alt" }[m[1]]] = m[2].toLowerCase();
      });
      if (h.onKey) h.onKey({ code: e.code, ctrl: e.ctrlKey, alt: e.altKey, shift: e.shiftKey, sides: sides });
    });
    el.addEventListener("keyup", function (e) {
      e.preventDefault();
      e.stopPropagation();
      if (tapCandidate && e.code === tapCandidate && h.onKey) h.onKey({ tap: e.code });
      tapCandidate = null;
      delete down[e.code];
    });
    el.addEventListener("blur", function () { down = {}; tapCandidate = null; el.classList.remove("capturing"); });
    el.addEventListener("focus", function () { el.classList.add("capturing"); });
    el.addEventListener("contextmenu", function (e) { e.preventDefault(); if (h.onClear) h.onClear(); });
  }

  // ---- progress row for a job (WebApi::start_job): bar, text, cancel
  function progressRow(o) {
    return '<div class="progress-row" data-progress="' + esc(o.id) + '" hidden><div class="progress-text"><span class="progress-title">' + esc(o.title || "") +
      '</span><span class="progress-detail" aria-live="polite"></span></div><div class="progress" role="progressbar" aria-valuemin="0" aria-valuemax="100"><i></i></div>' +
      (o.cancel === false ? "" : '<button type="button" class="btn small" data-job-cancel>' + esc(t("button.cancel")) + "</button>") + "</div>";
  }
  function trackJob(job, row, h) {
    h = h || {};
    var B = window.ZhiyiBridge;
    var bar = row && row.querySelector(".progress > i");
    var detail = row && row.querySelector(".progress-detail");
    var cancelButton = row && row.querySelector("[data-job-cancel]");
    if (row) { row.hidden = false; if (bar) bar.style.width = "0"; if (detail) detail.textContent = ""; }
    function onProgress(d) {
      if (!d || d.job !== job) return;
      if (row) {
        var pct = typeof d.percent === "number" ? d.percent : (d.total > 0 ? 100 * d.done / d.total : null);
        var track = row.querySelector(".progress");
        if (pct === null) track.classList.add("indeterminate");
        else { track.classList.remove("indeterminate"); bar.style.width = Math.max(0, Math.min(100, pct)) + "%"; track.setAttribute("aria-valuenow", String(Math.round(pct))); }
        if (detail && typeof d.text === "string") detail.textContent = d.text;
      }
      if (h.onProgress) h.onProgress(d);
    }
    function onDone(d) {
      if (!d || d.job !== job) return;
      B.off("job.progress", onProgress);
      B.off("job.done", onDone);
      if (row) row.hidden = true;
      if (cancelButton) cancelButton.removeEventListener("click", cancel);
      if (h.onDone) h.onDone(!!d.ok, d.ok ? d.result : d.error);
    }
    function cancel() { B.call("job.cancel", { job: job }).catch(function () {}); }
    B.on("job.progress", onProgress);
    B.on("job.done", onDone);
    if (cancelButton) cancelButton.addEventListener("click", cancel);
    return { cancel: cancel };
  }

  // ---- drag to reorder (issue #62, settings/DESIGN.zh-CN.md §3.2; the mockup's code). A press on a
  // handle lifts its row after 4 px; the other rows make room, a dashed slot shows where it lands
  // (by the rows' middles); letting go saves, Esc or pointercancel puts it back.
  var dragging = null;
  function sortable(root, o) {
    function rowsOf(list) {
      return Array.prototype.filter.call(list.children, function (c) { return c.hasAttribute("data-drow"); });
    }
    function lift(d) {
      d.list = d.row.parentElement;
      d.rows = rowsOf(d.list);
      d.from = d.rows.indexOf(d.row);
      d.tops = d.rows.map(function (r) { return r.offsetTop; });
      d.heights = d.rows.map(function (r) { return r.offsetHeight; });
      d.h = d.heights[d.from];
      d.to = d.from;
      d.slot = document.createElement("div");
      d.slot.className = "drop-slot";
      d.slot.style.top = d.tops[d.from] + "px";
      d.slot.style.height = d.h + "px";
      d.list.insertBefore(d.slot, d.list.firstChild);
      d.list.classList.add("dragging");
      d.row.classList.add("lifted");
      document.body.classList.add("grabbing");
      d.started = true;
    }
    function move(d, y) {
      var last = d.rows.length - 1;
      var minDy = -d.tops[d.from], maxDy = d.tops[last] + d.heights[last] - d.h - d.tops[d.from];
      var dy = Math.max(minDy - 8, Math.min(maxDy + 8, y - d.y0));
      d.row.style.transform = "translateY(" + dy + "px)";
      // Up: above every row whose middle the row's top passed; down: below every row whose middle its
      // bottom passed (rows of different heights: a tall row still passes a short one).
      var top = d.tops[d.from] + dy, bottom = top + d.h, to = d.from;
      d.rows.forEach(function (r, i) {
        var middle = d.tops[i] + d.heights[i] / 2;
        if (i < d.from && top < middle && to === d.from) to = i;
        if (i > d.from && bottom > middle) to = i;
      });
      if (to === d.to) return;
      d.to = to;
      d.rows.forEach(function (r, i) {
        if (i === d.from) return;
        var shift = d.from < to && i > d.from && i <= to ? -d.h : d.from > to && i >= to && i < d.from ? d.h : 0;
        r.style.transform = shift ? "translateY(" + shift + "px)" : "";
      });
      d.slot.style.top = (to <= d.from ? d.tops[to] : d.tops[to] + d.heights[to] - d.h) + "px";
      if (o.onPreview) o.onPreview(d.grip, to);
    }
    function end(d, commit) {
      dragging = null;
      d.grip.removeEventListener("pointermove", d.onMove);
      d.grip.removeEventListener("pointerup", d.onUp);
      d.grip.removeEventListener("pointercancel", d.onCancel);
      document.body.classList.remove("grabbing");
      if (!d.started) return;
      d.slot.remove();
      d.list.classList.remove("dragging");
      d.row.classList.remove("lifted");
      d.rows.forEach(function (r) { r.style.transform = ""; });
      if (o.onPreview) o.onPreview(d.grip, null);
      if (commit && d.to !== d.from) o.onMove(d.grip, d.to);
      else if (o.onCancel) o.onCancel(d.grip);
    }
    function onDown(e) {
      var grip = e.target.closest && e.target.closest("[data-grip]");
      if (!grip || e.button !== 0 || !root.contains(grip)) return;
      e.preventDefault();  // no text selection, and the page's click handling never sees a drag
      grip.focus();
      try { grip.setPointerCapture(e.pointerId); } catch (err) { /* the pointer is gone already */ }
      var d = { grip: grip, row: grip.closest("[data-drow]"), y0: e.clientY, started: false };
      d.onMove = function (ev) { if (!d.started && Math.abs(ev.clientY - d.y0) < 4) return; if (!d.started) lift(d); move(d, ev.clientY); };
      d.onUp = function () { end(d, true); };
      d.onCancel = function () { end(d, false); };
      d.end = function (commit) { end(d, commit); };
      grip.addEventListener("pointermove", d.onMove);
      grip.addEventListener("pointerup", d.onUp);
      grip.addEventListener("pointercancel", d.onCancel);
      dragging = d;
    }
    // Alt+↑/↓ anywhere on the handle, or ↑/↓ alone: one place up or down.
    function onKey(e) {
      var grip = e.target.closest && e.target.closest("[data-grip]");
      if (!grip || (e.key !== "ArrowUp" && e.key !== "ArrowDown") || e.ctrlKey || e.shiftKey) return;
      e.preventDefault();
      if (dragging) return;
      var row = grip.closest("[data-drow]");
      var rows = rowsOf(row.parentElement);
      var to = rows.indexOf(row) + (e.key === "ArrowUp" ? -1 : 1);
      if (to >= 0 && to < rows.length) o.onMove(grip, to);
    }
    root.addEventListener("pointerdown", onDown);
    root.addEventListener("keydown", onKey);
    return {
      destroy: function () {
        if (dragging) dragging.end(false);
        root.removeEventListener("pointerdown", onDown);
        root.removeEventListener("keydown", onKey);
      },
    };
  }
  function sortableKey(e) {
    if (!dragging || e.key !== "Escape") return false;
    dragging.end(false);
    return true;
  }

  // ---- page modules (pages/<id>.js)
  var pageDefs = {};
  window.ZhiyiPages = {
    register: function (def) { if (def && def.id) pageDefs[def.id] = def; },
    get: function (id) { return pageDefs[id]; },
    all: function () { return pageDefs; },
  };

  function toast(text, kind) {
    var el = document.getElementById("toast");
    var error = kind === "error";
    el.innerHTML = svg(error ? I.error : I.ok, "0 0 20 20") + esc(text);
    el.classList.toggle("error", error);
    el.classList.add("show");
    clearTimeout(toast.timer);
    toast.timer = setTimeout(function () { el.classList.remove("show"); }, error ? 4000 : 1600);
  }

  window.ZhiyiUI = {
    setStrings: function (s) { strings = s || {}; },
    missingKeys: function () { return Array.from(missing); },
    t: t, msg: msg, label: label, esc: esc, fill: fill, svg: svg,
    PAGES: PAGES, tile: tile, pageHead: pageHead,
    sw: sw, seg: seg, sel: sel, btn: btn, row: row, section: section, card: card, collapsible: collapsible,
    labelRows: labelRows, nobreak: nobreak, block: block,
    placeThumbs: placeThumbs, showMenu: showMenu, closeMenu: closeMenu, menuKey: menuKey, menuOpenFor: menuOpenFor,
    sheet: sheet, sheetKey: sheetKey, sheetIsOpen: sheetIsOpen, confirm: confirm, toast: toast,
    drawer: drawer, closeDrawer: closeDrawer, drawerKey: drawerKey, drawerIsOpen: drawerIsOpen,
    list: list, bindList: bindList, keyField: keyField, bindKeyField: bindKeyField, keyText: keyText,
    progressRow: progressRow, trackJob: trackJob, sortable: sortable, sortableKey: sortableKey,
  };
})();
