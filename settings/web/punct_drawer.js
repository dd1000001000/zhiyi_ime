// The punctuation table drawer, moved out of pages/advanced.js (issue #62 P8) so any page can open
// it. A drawer over the page (the old modal window, editor_punctuation.cc): it edits a copy in C++
// (punct.*, punctuation_table.cc) and OK puts it into the settings (config.set punctuation.keys),
// saved with Apply.
//
// Issue #62 (owner 2026-12-18): one table per language, each over its own defaults: Simplified
// (punctuation.keys), Traditional (punctuation.zh_hant.keys, 「」『』) and English
// (punctuation.en.keys, every key itself). "Copy from…" fills the drawer's copy with another
// language's table.
//
//   ZhiyiPunct.open(lang)   opens the drawer on the language's table (zh_hans | zh_hant | en;
//                           default zh_hans)
//   ZhiyiPunct.path(lang)   the setting the language's table is
//   ZhiyiPunct.forget()     the page that opened it went away: answers still on their way are dropped
(function () {
  "use strict";
  var U = window.ZhiyiUI;
  var B = window.ZhiyiBridge;
  var t = U.t, esc = U.esc;

  var table = null;  // {lang, keys, rows, count, editing}
  var MAX_CELL = 40;  // characters (UTF-16) a cell takes, as the Win32 edit box
  var LANGS = ["zh_hans", "zh_hant", "en"];

  function pathOf(lang) { return lang === "zh_hant" || lang === "en" ? "punctuation." + lang + ".keys" : "punctuation.keys"; }
  function langName(lang) {
    return t(lang === "en" ? "input.lang_en" : lang === "zh_hant" ? "input.lang_zh_hant" : "input.lang_zh_hans");
  }
  // The languages whose table is shown (Traditional's once its data is installed).
  function shownLangs() {
    var v = window.ZhiyiApp.view() || {};
    var hant = !!(v.input && v.input.hantReady);
    return LANGS.filter(function (l) { return l !== "zh_hant" || hant; });
  }
  // English's columns are just half and full width; its own hint says English punctuation (the
  // Chinese / English punctuation key) uses none of the tables.
  function colKey(column) {
    if (table && table.lang === "en") return column === "half" ? "punct.col_half_plain" : "punct.col_full_plain";
    return column === "half" ? "punct.col_half" : "punct.col_full";
  }
  function langHint(lang) {
    return lang === "en" ? t("punct.hint_en") : lang === "zh_hant" ? t("punct.hint_zh_hant") : "";
  }

  function cell(r, column) {
    var changed = r.changed && r.changed[column];
    var cls = "pt-cell pt-" + column + (changed ? " changed" : "");
    if (column === "key") {
      return '<td><button type="button" class="' + cls + '" data-pt-key="' + esc(r.key) + '" data-pt-col="key" aria-label="' +
        esc(t("punct.col_key") + " " + r.key) + '">' + esc(r.key) + "</button></td>";
    }
    if (column === "join") {
      var page = r.join === "page";
      var text = page ? t("punct.join_page_key") : r.join === "code" ? t("punct.join_code") : t("punct.join_commit");
      return '<td><button type="button" class="' + cls + (page ? " page-key" : "") + '" data-pt-key="' + esc(r.key) + '" data-pt-col="join"' +
        (page ? ' aria-disabled="true"' : "") + ">" + esc(text) + "</button></td>";
    }
    return '<td><button type="button" class="' + cls + '" data-pt-key="' + esc(r.key) + '" data-pt-col="' + column + '">' + esc(r[column]) + "</button></td>";
  }

  function tableHtml() {
    return '<table class="pt"><thead><tr><th>' + esc(t("punct.col_key")) + "</th><th>" + esc(t(colKey("half"))) + "</th><th>" +
      esc(t(colKey("full"))) + "</th><th>" + esc(t("punct.col_join")) + "</th></tr></thead><tbody>" +
      table.rows.map(function (r) {
        return '<tr data-pt-row="' + esc(r.key) + '">' + cell(r, "key") + cell(r, "half") + cell(r, "full") + cell(r, "join") + "</tr>";
      }).join("") + "</tbody></table>";
  }

  function cellAt(wrap, at) {
    return at ? wrap.querySelector('[data-pt-key="' + CSS.escape(at.key) + '"][data-pt-col="' + at.col + '"]') : null;
  }
  // One Tab stop in the table (the cell last in focus); the arrows move between the cells.
  function rove(wrap, cell) {
    wrap.querySelectorAll(".pt-cell").forEach(function (b) { b.tabIndex = b === cell ? 0 : -1; });
    if (cell) table.cursor = { key: cell.dataset.ptKey, col: cell.dataset.ptCol };
  }
  function showTable(panel, focus) {
    var wrap = panel.querySelector(".pt-wrap");
    var scroll = wrap.scrollTop;
    wrap.innerHTML = tableHtml();
    wrap.scrollTop = scroll;
    table.stale = false;
    var reset = panel.querySelector('[data-drawer="reset"]');
    if (reset) reset.disabled = table.keys.length === 0;
    var el = cellAt(wrap, focus);
    rove(wrap, el || cellAt(wrap, table.cursor) || wrap.querySelector(".pt-cell"));
    if (el) el.focus({ preventScroll: true });
  }
  var COLS = ["key", "half", "full", "join"];
  // Arrows, Home / End (Ctrl: the first / last row) between the cells; Delete puts a cell's
  // default back as a right click does.
  function tableKey(panel, e) {
    var b = e.target;
    if (!b || b.tagName !== "BUTTON" || !b.classList.contains("pt-cell")) return;
    var wrap = panel.querySelector(".pt-wrap");
    var rows = Array.prototype.slice.call(wrap.querySelectorAll("tbody tr"));
    var r = rows.indexOf(b.closest("tr")), c = COLS.indexOf(b.dataset.ptCol);
    if (e.key === "Delete" || e.key === "Backspace") {
      e.preventDefault();
      op("punct.reset", { key: b.dataset.ptKey, column: b.dataset.ptCol }, answer(panel, { key: b.dataset.ptKey, col: b.dataset.ptCol }));
      return;
    }
    if (e.key === "ArrowDown") r++;
    else if (e.key === "ArrowUp") r--;
    else if (e.key === "ArrowRight") c++;
    else if (e.key === "ArrowLeft") c--;
    else if (e.key === "Home") { c = 0; if (e.ctrlKey) r = 0; }
    else if (e.key === "End") { c = COLS.length - 1; if (e.ctrlKey) r = rows.length - 1; }
    else return;
    e.preventDefault();
    r = Math.max(0, Math.min(rows.length - 1, r));
    c = Math.max(0, Math.min(COLS.length - 1, c));
    var next = rows[r] && rows[r].querySelector('[data-pt-col="' + COLS[c] + '"]');
    if (!next) return;
    rove(wrap, next);
    next.focus();  // .pt-wrap's scroll-padding keeps it out from under the sticky head
  }

  // The table again, unless a cell is being typed in: that one is not thrown away, its own end
  // draws the table (table.stale).
  function redraw(panel, focus) {
    var a = document.activeElement;
    if (a && a.classList.contains("pt-input") && !a.dataset.sent && panel.contains(a)) table.stale = true;
    else showTable(panel, focus);
  }
  function answer(panel, focus) {
    return function (r) {
      table.keys = r.keys;
      table.rows = r.table.rows;
      table.count = r.table.count;
      redraw(panel, focus);
    };
  }

  // One change at a time, each on the copy the one before left (a click on the next cell ends an
  // edit whose answer has not come yet; the Win32 table ended it before the next one started).
  function op(type, args, onAnswer, onError) {
    var owner = table;  // the drawer's copy (another drawer or none later: the answer is dropped)
    var mine = function (f) { return function (x) { if (f && table === owner) f(x); }; };
    owner.pending = Promise.resolve(owner.pending).then(function () {
      if (table !== owner) return;
      if (!("keys" in args)) args.keys = owner.keys;  // the latest copy, unless the call names one
      args.lang = owner.lang;
      return B.call(type, args).then(mine(onAnswer), mine(onError));
    }).catch(function () {});
    return owner.pending;
  }

  function edit(panel, button) {
    var key = button.dataset.ptKey, col = button.dataset.ptCol;
    var input = document.createElement("input");
    input.type = "text";
    input.className = "pt-input";
    input.maxLength = MAX_CELL;
    input.value = button.textContent;
    input.setAttribute("aria-label", t(colKey(col)) + " " + key);
    button.replaceWith(input);
    input.focus();
    input.select();
    var done = false;
    function finish(save) {
      if (done) return;
      done = true;
      if (!save || input.value === button.textContent) {
        // Nothing to send: the cell back as it was (a whole new table would lose a click on the next cell).
        if (table.stale) { showTable(panel, { key: key, col: col }); return; }
        var focused = document.activeElement === input;
        input.replaceWith(button);
        if (focused) button.focus({ preventScroll: true });
        return;
      }
      input.dataset.sent = "1";  // its answer draws the table (Enter keeps the focus here)
      op("punct.edit", { key: key, column: col, text: input.value }, answer(panel, { key: key, col: col }), function (e) {
        // Not a value Settings takes: the cell stays as it was (the Win32 table beeped).
        U.toast((e && e.text) || t("web.invalid_value"), "error");
        redraw(panel, { key: key, col: col });
      });
    }
    input.addEventListener("keydown", function (e) {
      if (e.key === "Enter") { e.preventDefault(); e.stopPropagation(); finish(true); }
      else if (e.key === "Escape") { e.preventDefault(); e.stopPropagation(); finish(false); }
    });
    input.addEventListener("blur", function () { finish(true); });
  }

  // "Copy from…": a menu of the other languages; the chosen one's table (the settings', not saved
  // yet included) becomes the drawer's copy, kept only with OK.
  function copyMenu(panel) {
    var button = panel.querySelector('[data-drawer="copy"]');
    var items = shownLangs().filter(function (l) { return l !== table.lang; }).map(function (l) { return { v: l, text: langName(l) }; });
    U.showMenu(button, items, null, function (from) {
      op("punct.copy", { from: from }, function (r) {
        answer(panel)(r);
        U.toast(t("punct.copied").replace("{0}", langName(from)));
      }, function (e) { U.toast((e && e.text) || t("web.invalid_value"), "error"); });
    });
  }

  function openPunctuation(lang) {
    lang = LANGS.indexOf(lang) >= 0 ? lang : "zh_hans";
    B.call("punct.table", { lang: lang }).then(function (r) {
      table = { lang: lang, keys: r.keys, rows: r.table.rows, count: r.table.count };
      var hint = langHint(lang);
      return U.drawer({
        title: t("punct.card") + " · " + langName(lang),
        wide: true,
        body: '<div class="pt-wrap" data-pt-lang="' + esc(lang) + '"></div><p class="pt-hint">' + (hint ? esc(hint) + " " : "") +
          esc(t("punct.table_hint")) + " " + esc(t("punct.table_keys_hint")) + "</p>",
        buttons: [
          { id: "reset", text: t("punct.reset_all"), danger: true },
          { id: "copy", text: t("punct.copy_from") },
          { id: "ok", text: t("button.ok"), primary: true },
          { id: "cancel", text: t("button.cancel") },
        ],
        onOpen: function (panel) {
          panel.classList.add("pt-drawer");
          showTable(panel);
          var wrap = panel.querySelector(".pt-wrap");
          wrap.addEventListener("keydown", function (e) { tableKey(panel, e); });
          wrap.addEventListener("focusin", function (e) {
            if (e.target.classList && e.target.classList.contains("pt-cell")) rove(wrap, e.target);
          });
          wrap.addEventListener("click", function (e) {
            var b = e.target.closest("[data-pt-col]");
            if (!b || b.tagName !== "BUTTON") return;
            var key = b.dataset.ptKey, col = b.dataset.ptCol;
            if (col === "half" || col === "full") edit(panel, b);
            else if (col === "join" && b.getAttribute("aria-disabled") !== "true") {
              op("punct.toggleJoin", { key: key }, answer(panel, { key: key, col: col }));
            }
          });
          // Right click (or the menu key) puts a cell's default back; on the key, the whole row.
          wrap.addEventListener("contextmenu", function (e) {
            var b = e.target.closest("[data-pt-col]");
            if (!b || b.tagName !== "BUTTON") return;
            e.preventDefault();
            var key = b.dataset.ptKey, col = b.dataset.ptCol;
            op("punct.reset", { key: key, column: col }, answer(panel, { key: key, col: col }));
          });
        },
        onButton: function (id, panel) {
          if (id === "reset") {
            if (!table.keys.length) return false;
            return U.confirm(t("punct.reset_all"), t("punct.reset_all_confirm").replace("{count}", String(table.keys.length)), { danger: true })
              .then(function (yes) {
                if (!yes) return false;
                return op("punct.table", { keys: [] }, answer(panel)).then(function () { return false; });
              });
          }
          if (id === "copy") {
            copyMenu(panel);
            return false;
          }
          if (id === "ok") {
            // A cell being typed in is taken first (its blur sends it), as the Win32 table's OK.
            if (document.activeElement && document.activeElement.classList.contains("pt-input")) document.activeElement.blur();
            return Promise.resolve(table.pending).then(function () {
              window.ZhiyiApp.setValue(pathOf(table.lang), table.keys);
              return true;
            });
          }
          return true;
        },
      });
    }).catch(function (e) { U.toast((e && e.text) || t("web.invalid_value"), "error"); });
  }

  window.ZhiyiPunct = { open: openPunctuation, path: pathOf, forget: function () { table = null; } };
})();
