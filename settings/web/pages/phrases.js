// The Phrases page (INVENTORY §3.7): the switches of the Win32 page (editor_phrase_panel.cc), saved
// with Apply, and the phrase list, whose changes are written to phrases\phrases.ini at once as
// before: Add / Edit in a drawer (the old dialog), Remove, Import (Sogou or Rime), Export, Clear.
// The checks are in C++ (lists_view_model.h phrase_problem); the drawer only mirrors them to keep
// Save off. How a page module is written: the top of ui.js; its search entries: search.js.
(function () {
  "use strict";
  var U = window.ZhiyiUI;
  var B = window.ZhiyiBridge;
  var t = U.t, esc = U.esc, label = U.label, row = U.row;

  function failed(e) {
    if (!e || e.code === "busy") return;
    U.sheet(t("window.title"), e.text || t("web.invalid_value"), [{ id: "ok", text: t("button.ok"), primary: true }]);
  }
  function info(text) { U.sheet(text, "", [{ id: "ok", text: t("button.ok"), primary: true }]); }
  function split(text) {
    var at = text.indexOf("\n\n");
    return at < 0 ? [text, ""] : [text.slice(0, at), text.slice(at + 2)];
  }
  function button(act, key, cls) {
    return '<button type="button" class="btn small' + (cls ? " " + cls : "") + '" data-ph="' + act + '">' + esc(t(key)) + "</button>";
  }

  function render(p) {
    var switches = U.card(
      row({ anchor: "phrases-enable", title: esc(t("phrases.enable")), ctl: U.sw("phrases.enable") }) +
      row({ anchor: "phrases-builtin", cls: "child", attrs: ' data-on="phrases.builtin_date"', title: esc(t("phrases.builtin_date")), ctl: U.sw("phrases.builtin_date") }) +
      row({ cls: "child", attrs: ' data-on="phrases.builtin_time"', title: esc(t("phrases.builtin_time")), ctl: U.sw("phrases.builtin_time") }) +
      row({ cls: "child", attrs: ' data-on="phrases.builtin_week"', title: esc(t("phrases.builtin_week")), ctl: U.sw("phrases.builtin_week") })
    );
    var list = U.card(
      U.block({ anchor: "phrases-list", id: "ph-list", cls: "ph-list" }, '<div class="list-empty">' + esc(t("phrases.loading")) + "</div>") +
      '<div class="card-foot ph-more" id="ph-more" hidden></div>' +
      '<div class="toolbar">' + button("add", "phrases.add") + button("edit", "phrases.edit") + button("remove", "phrases.remove", "danger") +
        '<span class="toolbar-gap"></span>' + button("import", "phrases.import") + button("export", "phrases.export") + button("clear", "phrases.clear", "danger") + "</div>"
    );
    // The switches first (no section title: the page's name says it), then the list.
    return U.pageHead(p) + U.section("", switches) + U.section(t("phrases.list_label"), list);
  }

  var root = null, data = null, chosen = -1, picker = null;

  function rowAt(i) { return data && data.rows ? data.rows.find(function (r) { return r.i === i; }) : null; }
  function expectOf(r) { return { code: r.code, position: r.position, text: r.text }; }

  function draw() {
    var host = root && root.querySelector("#ph-list");
    if (!host || !data) return;
    if (!rowAt(chosen)) chosen = data.rows.length ? data.rows[0].i : -1;
    host.innerHTML = U.list({
      id: "phrases", label: t("phrases.list_label"), empty: t("phrases.empty"),
      cols: [{ title: t("phrases.col_code"), width: "minmax(80px, 0.8fr)" }, { title: t("phrases.col_position"), width: "80px" },
        { title: t("phrases.text_label"), width: "3fr" }],
      rows: data.rows.map(function (r) {
        return { id: String(r.i), cells: ['<span class="ph-code">' + esc(r.code) + "</span>", esc(r.positionText), esc(r.first)] };
      }),
    });
    picker = U.bindList(host.querySelector(".list"), {
      onSelect: function (ids) { if (ids[0] !== undefined) { chosen = +ids[0]; buttons(); } },
      onActivate: function (id) { chosen = +id; edit(rowAt(chosen)); },
    });
    if (chosen >= 0) picker.select([String(chosen)]);
    var more = root.querySelector("#ph-more");
    more.hidden = !data.more;
    more.textContent = data.moreText || "";
    buttons();
  }
  function buttons() {
    if (!root) return;
    var has = !!rowAt(chosen), any = !!(data && data.total > 0);
    var on = { edit: has, remove: has, export: any, clear: any, add: !(data && data.full) };
    root.querySelectorAll("[data-ph]").forEach(function (b) { if (on[b.dataset.ph] !== undefined) b.disabled = !on[b.dataset.ph]; });
  }
  function shown(r) {
    if (!r) return;
    if (r.list) { data = r.list; draw(); }
    if (r.changed && r.text) U.toast(r.text, "error");
  }
  function load() { return B.call("phrases.list").then(shown, failed); }

  // What "Insert date" offers: a text key and the variables it inserts (docs/custom-phrases.md).
  function dates() {
    var english = document.documentElement.lang.indexOf("en") === 0;
    return [
      { key: "phrases.date_full", v: english ? "$year-$month_mm-$day_dd" : "$year年$month月$day日" },
      { key: "phrases.date_month_day", v: english ? "$month_mm-$day_dd" : "$month月$day日" },
      { key: "phrases.date_digits", v: "$year$month_mm$day_dd" },
      { key: "phrases.date_week", v: "$week" },
      { key: "phrases.date_weekday", v: "星期$weekday_cn" },
      { key: "phrases.date_time", v: "$fullhour:$minute" },
    ];
  }
  // Puts the variables at the caret, after the "#" (and its day offset, "#[+1]") a phrase with
  // variables starts with. insertText keeps Ctrl+Z.
  function insertDate(box, variables) {
    var start = /^(#(\[[+-]\d+\])?)?/.exec(box.value)[0].length;
    var from = Math.max(start, box.selectionStart), to = Math.max(start, box.selectionEnd);
    box.focus();
    if (!start) {
      box.setSelectionRange(0, 0);
      document.execCommand("insertText", false, "#");
      from++;
      to++;
    }
    box.setSelectionRange(from, to);
    document.execCommand("insertText", false, variables);
  }
  function dateMenu(button, box) {
    if (U.menuOpenFor(button)) { U.closeMenu(true); return; }
    var items = dates();
    B.call("phrases.expand", { texts: items.map(function (d) { return "#" + d.v; }) }).then(function (r) {
      if (!document.contains(button)) return;  // the drawer was closed meanwhile
      U.showMenu(button, items.map(function (d, i) { return { v: d.v, text: t(d.key), sub: r.texts[i] }; }), null,
        function (v) { insertDate(box, v); });
    }, failed);
  }
  // The line under the box: what a phrase with variables would type now, a moment after the last key.
  function bindPreview(box, line) {
    var timer = 0, asked = 0;
    function show(text) { line.textContent = text ? t("phrases.now", text) : ""; }
    function ask() {
      var mine = asked;
      B.call("phrases.expand", { texts: [box.value] }).then(function (r) { if (mine === asked) show(r.texts[0]); }, function () {});
    }
    function changed() {
      asked++;  // an answer still on its way is late
      clearTimeout(timer);
      if (box.value[0] === "#") timer = setTimeout(ask, 200); else show("");
    }
    box.addEventListener("input", changed);
    changed();
  }

  // The add / edit drawer: code (letters, lower-cased, "/" at the end for the gather key), position 1..9, the text (many lines).
  function edit(r) {
    var editing = !!r;
    var position = r ? r.position : 1;
    U.drawer({
      title: t(editing ? "phrases.dialog_edit" : "phrases.dialog_add"),
      body: '<label class="field"><span class="field-label">' + esc(t("phrases.code_label")) +
          '</span><input type="text" class="text-input ph-code-input" id="ph-code" maxlength="32" spellcheck="false" autocomplete="off"></label>' +
        '<div class="field"><span class="field-label" id="ph-pos-label">' + esc(label("phrases.position_label")) + '</span><button type="button" class="select ph-pos" id="ph-pos"' +
          ' data-kind="select" aria-haspopup="listbox" aria-expanded="false" aria-labelledby="ph-pos-label ph-pos-val"><span class="val" id="ph-pos-val">' + position + "</span>" +
          U.svg('<path d="M3 4.5 6 7.5 9 4.5"/>', "0 0 12 12") + "</button></div>" +
        '<div class="field"><div class="ph-text-head"><label class="field-label" for="ph-text">' + esc(t("phrases.text_label")) + "</label>" +
          '<button type="button" class="select" id="ph-date" data-kind="select" aria-haspopup="listbox" aria-expanded="false"><span class="val">' + esc(t("phrases.insert_date")) + "</span>" +
          U.svg('<path d="M3 4.5 6 7.5 9 4.5"/>', "0 0 12 12") + "</button></div>" +
          '<textarea class="text-input ph-text" id="ph-text" rows="8" spellcheck="false"></textarea><div class="ph-now" id="ph-now" role="status"></div></div>' +
        '<div class="field-error" id="ph-error" role="alert"></div>',
      buttons: [{ id: "ok", text: t(editing ? "phrases.save" : "phrases.add"), primary: true }, { id: "cancel", text: t("phrases.cancel") }],
      onOpen: function (panel) {
        var code = panel.querySelector("#ph-code"), text = panel.querySelector("#ph-text"), ok = panel.querySelector('[data-drawer="ok"]');
        code.value = r ? r.code : "";
        text.value = r ? r.text : "";
        // The Win32 dialog's rule, to keep Save off; C++ checks again (phrases.save).
        var check = function () {
          var c = code.value.toLowerCase();
          ok.disabled = !(/^[a-z]+\/?$/.test(c) && c.length <= 32 && (!/^[uv]/.test(c) || (r && c === r.code)) && text.value.replace(/[\n\r ]+$/, "") !== "");
        };
        code.addEventListener("input", function () {
          var at = code.selectionStart;
          code.value = code.value.toLowerCase();
          code.setSelectionRange(at, at);
          check();
        });
        // Enter in the code box is the drawer's button, as in the skin and word list drawers.
        code.addEventListener("keydown", function (e) {
          if (e.key === "Enter" && !e.isComposing) { e.preventDefault(); if (!ok.disabled) ok.click(); }
        });
        text.addEventListener("input", check);
        check();
        bindPreview(text, panel.querySelector("#ph-now"));
        var date = panel.querySelector("#ph-date");
        date.addEventListener("click", function () { dateMenu(date, text); });
        // Position 1..9 in the same list button as the pages' (app.js opens it on ↓ too).
        var pos = panel.querySelector("#ph-pos");
        var items = [];
        for (var i = 1; i <= 9; i++) items.push({ v: i, text: String(i) });
        pos.addEventListener("click", function () {
          if (U.menuOpenFor(pos)) { U.closeMenu(true); return; }
          U.showMenu(pos, items, position, function (v) { position = v; pos.querySelector(".val").textContent = String(v); });
        });
      },
      onButton: function (id, panel) {
        if (id !== "ok") return true;
        var phrase = { code: panel.querySelector("#ph-code").value, position: position, text: panel.querySelector("#ph-text").value };
        var args = { index: editing ? r.i : -1, phrase: phrase };
        if (editing) args.expect = expectOf(r);
        return B.call("phrases.save", args).then(function (a) {
          shown(a);
          if (a && a.changed) return true;
          if (!editing && data) chosen = data.total - 1;
          draw();
          return true;
        }, function (e) {
          panel.querySelector("#ph-error").textContent = (e && e.text) || "";
          return false;
        });
      },
    });
  }

  function remove() {
    var r = rowAt(chosen);
    if (!r) return;
    var s = split(r.removeText || "");
    U.confirm(s[0], s[1], { ok: t("phrases.remove"), danger: true }).then(function (yes) {
      if (yes) B.call("phrases.remove", { index: r.i, expect: expectOf(r) }).then(shown, failed);
    });
  }
  function clearAll() {
    if (!data || !data.total) return;
    U.confirm(t("phrases.clear"), data.clearText || "", { ok: t("phrases.clear"), danger: true }).then(function (yes) {
      if (yes) B.call("phrases.clear").then(shown, failed);
    });
  }

  function onClick(e) {
    var b = e.target.closest("[data-ph]");
    if (!b || b.disabled) return;
    var act = b.dataset.ph;
    if (act === "add") edit(null);
    else if (act === "edit") edit(rowAt(chosen));
    else if (act === "remove") remove();
    else if (act === "clear") clearAll();
    else if (act === "import") B.call("phrases.import").then(function (r) { if (r && !r.cancelled) { shown(r); info(r.text); } }, failed);
    else if (act === "export") B.call("phrases.export").then(function (r) { if (r && !r.cancelled) info(r.text); }, failed);
  }
  function mount(el) {
    root = el;
    el.addEventListener("click", onClick);
    load();
  }
  function unmount() {
    if (root) root.removeEventListener("click", onClick);
    root = null;
    picker = null;
  }

  // Settings search (search.js): one entry per row, `id` = the row's anchor (U.row({anchor})).
  var search = [
    { id: "phrases-enable", title: "phrases.enable", path: "phrases.enable", keywords: "快捷短语 自定义短语 phrase quick phrases custom phrases" },
    { id: "phrases-builtin", title: "phrases.builtin_date", path: "phrases.builtin_date", options: ["phrases.builtin_time", "phrases.builtin_week"], keywords: "rq sj xq 日期 时间 星期 date time week" },
    { id: "phrases-list", title: "phrases.list_label", options: ["phrases.add", "phrases.import", "phrases.export", "phrases.clear", "phrases.edit"], keywords: "短语 列表 快捷短语 phrases.ini 搜狗 sogou quick phrases" },
  ];

  window.ZhiyiPages.register({ id: "phrases", render: render, mount: mount, unmount: unmount, search: search });
})();
