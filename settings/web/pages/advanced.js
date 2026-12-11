// The Advanced page (INVENTORY §3.10): U and V modes, the aux-code options and the custom
// punctuation of the Win32 page (editor_advanced_panel.cc, editor_punctuation.cc), same config
// keys. The punctuation table is a drawer over the page (the old modal window): it edits a copy
// in C++ (punct.*, punctuation_table.cc) and OK puts it into the settings (config.set
// punctuation.keys), saved with Apply. How a page module is written: the top of ui.js.
(function () {
  "use strict";
  var U = window.ZhiyiUI;
  var B = window.ZhiyiBridge;
  var t = U.t, esc = U.esc, label = U.label, row = U.row;

  function render(p) {
    var modes = U.card(
      row({ anchor: "u-mode", title: esc(label("advanced.u_mode")), desc: esc(t("advanced.u_mode_hint")), ctl: U.sw("advanced.u_mode") }) +
      row({ anchor: "v-mode", title: esc(label("advanced.v_mode")), desc: esc(t("advanced.v_mode_hint")), ctl: U.sw("advanced.v_mode") }));
    var aux = U.card(
      '<div class="callout"><div class="callout-text">' + esc(t("advanced.aux_code_moved")) +
        ' <button type="button" class="link" data-nav="general">' + esc(t("nav.general")) + "</button>" +
        '<div class="adv-aux-hint">' + esc(t("advanced.aux_code_hint")) + "</div></div></div>" +
      row({ anchor: "aux-key", title: esc(label("advanced.aux_code_key")), ctl: U.sel("advanced.aux_code_key", "wide") }) +
      row({ anchor: "aux-match", title: esc(label("advanced.aux_code_match")), ctl: U.sel("advanced.aux_code_match", "wide") }) +
      row({ anchor: "aux-show", attrs: ' data-on="advanced.aux_code_show"', title: esc(label("advanced.aux_code_show")), ctl: U.sw("advanced.aux_code_show") }) +
      row({ anchor: "aux-user", title: esc(label("advanced.aux_code_user")), desc: '<span id="aux-user-status"></span>', descCls: "status-line",
        ctl: U.btn(t("advanced.aux_code_user_open"), "aux-open-folder") }));
    // The section names it; the row says what is changed, the button opens the table. Then the
    // paired symbols (issue #63).
    var punct = U.card(
      row({ anchor: "punctuation", title: '<span class="adv-punct-state" id="punct-state"></span>', desc: esc(t("punct.hint")),
        ctl: U.btn(t("punct.edit"), "punct-open") }) +
      row({ anchor: "auto-pair", title: esc(label("punct.auto_pair")), desc: esc(t("punct.auto_pair_hint")), ctl: U.sw("punctuation.auto_pair") }));
    return U.pageHead(p) +
      U.section(t("advanced.card"), modes) +
      U.section(t("advanced.aux_code_card"), aux) +
      U.section(t("punct.card"), punct);
  }

  function options(path, view) {
    if (path === "advanced.aux_code_key") {
      return ((view.options && view.options[path]) || []).map(function (o) {
        return { v: o.v, text: label(o.key) + (o.typed ? t("advanced.aux_code_key_layout", o.typed) : "") };
      });
    }
    if (path === "advanced.aux_code_match") {
      return [{ v: "last", text: label("advanced.aux_code_match_last") }, { v: "any", text: label("advanced.aux_code_match_any") }];
    }
    return [];
  }

  function update(view) {
    var el = document.getElementById("punct-state");
    if (!el) return;
    var keys = (view.values && view.values["punctuation.keys"]) || [];
    el.textContent = keys.length ? t("punct.changed").replace("{count}", String(keys.length)) : label("punct.all_default");
    el.classList.toggle("changed", keys.length > 0);
  }

  // The user's aux-code tables, read again on each visit (the user may have just added a file).
  function auxUser() {
    B.call("advanced.auxUser").then(function (r) {
      var el = document.getElementById("aux-user-status");
      if (el) el.textContent = t("advanced.aux_code_user_status", r.chars || 0, r.skipped || 0);
    }).catch(function () {});
  }

  // ---------------------------------------------------------------- the punctuation drawer
  var table = null;  // {keys, rows, count, editing}
  var MAX_CELL = 40;  // characters (UTF-16) a cell takes, as the Win32 edit box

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
    return '<table class="pt"><thead><tr><th>' + esc(t("punct.col_key")) + "</th><th>" + esc(t("punct.col_half")) + "</th><th>" +
      esc(t("punct.col_full")) + "</th><th>" + esc(t("punct.col_join")) + "</th></tr></thead><tbody>" +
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
    input.setAttribute("aria-label", t(col === "half" ? "punct.col_half" : "punct.col_full") + " " + key);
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

  function openPunctuation() {
    B.call("punct.table").then(function (r) {
      table = { keys: r.keys, rows: r.table.rows, count: r.table.count };
      return U.drawer({
        title: t("punct.card"),
        wide: true,
        body: '<div class="pt-wrap"></div><p class="pt-hint">' + esc(t("punct.table_hint")) + " " + esc(t("punct.table_keys_hint")) + "</p>",
        buttons: [
          { id: "reset", text: t("punct.reset_all"), danger: true },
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
          if (id === "ok") {
            // A cell being typed in is taken first (its blur sends it), as the Win32 table's OK.
            if (document.activeElement && document.activeElement.classList.contains("pt-input")) document.activeElement.blur();
            return Promise.resolve(table.pending).then(function () {
              window.ZhiyiApp.setValue("punctuation.keys", table.keys);
              return true;
            });
          }
          return true;
        },
      });
    }).catch(function (e) { U.toast((e && e.text) || t("web.invalid_value"), "error"); });
  }

  // ---------------------------------------------------------------- mount
  var root = null;
  function onClick(e) {
    var a = e.target.closest("[data-act]");
    if (!a) return;
    if (a.dataset.act === "punct-open") openPunctuation();
    else if (a.dataset.act === "aux-open-folder") {
      B.call("advanced.openAuxFolder").then(auxUser, function (err) { U.toast((err && err.text) || t("web.open_failed"), "error"); });
    }
  }
  function mount(el) { root = el; el.addEventListener("click", onClick); auxUser(); }
  function unmount() { if (root) root.removeEventListener("click", onClick); root = null; table = null; }

  // Settings search (search.js): one entry per row, `id` = the row's anchor (U.row({anchor})).
  var search = [
    { id: "u-mode", title: "advanced.u_mode", desc: "advanced.u_mode_hint", path: "advanced.u_mode", keywords: "U模式 笔画 拆字 生僻字 不认识的字 stroke" },
    { id: "v-mode", title: "advanced.v_mode", desc: "advanced.v_mode_hint", path: "advanced.v_mode", keywords: "V模式 数字 日期 计算器 大写金额 calculator" },
    { id: "aux-key", title: "advanced.aux_code_key", path: "advanced.aux_code_key", options: ["advanced.aux_code_key_backtick", "advanced.aux_code_key_slash"], keywords: "辅助码 引导键 反引号 斜杠 aux key auxiliary code" },
    { id: "aux-match", title: "advanced.aux_code_match", path: "advanced.aux_code_match", options: ["advanced.aux_code_match_last", "advanced.aux_code_match_any"], keywords: "辅助码 aux match auxiliary code" },
    { id: "aux-show", title: "advanced.aux_code_show", path: "advanced.aux_code_show", keywords: "辅助码 显示编码 aux show auxiliary code" },
    { id: "aux-user", title: "advanced.aux_code_user", options: ["advanced.aux_code_user_open"], keywords: "辅助码 我的码表 码表 aux_user.tsv auxiliary code" },
    { id: "punctuation", title: "punct.card", desc: "punct.hint", path: "punctuation.keys", options: ["punct.edit", "punct.reset_all"], keywords: "标点 符号 全角 半角 自定义标点 punctuation" },
    { id: "auto-pair", title: "punct.auto_pair", desc: "punct.auto_pair_hint", path: "punctuation.auto_pair", keywords: "成对 括号 引号 书名号 自动补全 配对 光标 pair bracket quote" },
  ];

  window.ZhiyiPages.register({ id: "advanced", render: render, options: options, update: update, mount: mount, unmount: unmount, search: search });
})();
