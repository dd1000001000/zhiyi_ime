// The Word lists page (INVENTORY §3.6): the imported word lists and My words, as the Win32 page
// (editor_word_list_panel.cc, editor_my_words.cc). Everything here is immediate: zhiyi-server keeps
// the lists (WordListControlClient, asked on a worker thread by web_api_lists.cc). The old dialogs
// are drawers: Add words (a box with the server's preview) and the My words table (search, pages,
// reading, remove); My words' Import / Export (a text file, issue #61). How a page module is
// written: the top of ui.js; its search entries: search.js.
(function () {
  "use strict";
  var U = window.ZhiyiUI;
  var B = window.ZhiyiBridge;
  var t = U.t, esc = U.esc, row = U.row;

  function failed(e) {
    if (!e || e.code === "busy") return;
    U.sheet(t("window.title"), e.text || t("web.invalid_value"), [{ id: "ok", text: t("button.ok"), primary: true }]);
  }
  function info(text) { U.sheet(text, "", [{ id: "ok", text: t("button.ok"), primary: true }]); }
  function split(text) {
    var at = text.indexOf("\n\n");
    return at < 0 ? [text, ""] : [text.slice(0, at), text.slice(at + 2)];
  }
  // words.* texts use {name} fields.
  function named(text, fields) {
    return text.replace(/\{([a-z]+)\}/g, function (m, k) { return fields[k] !== undefined ? String(fields[k]) : m; });
  }
  function button(act, key, cls, extra) {
    return '<button type="button" class="btn small' + (cls ? " " + cls : "") + '" data-wl="' + act + '"' + (extra || "") + ">" + esc(t(key)) + "</button>";
  }
  function toggle(act, on, id, labelText) {
    return '<button type="button" class="switch" role="switch" data-wl="' + act + '"' + (id ? ' data-id="' + esc(id) + '"' : "") +
      ' aria-checked="' + (on ? "true" : "false") + '" aria-label="' + esc(labelText) + '"></button>';
  }

  // My words first (no section title: the page's name says it), then the imported lists with their
  // Import button under them. A row with buttons puts them under its text in a narrow window.
  function render(p) {
    return U.pageHead(p) +
      U.section("", U.card(row({ anchor: "my-words", cls: "stack", title: esc(t("wordlists.mine")), desc: '<span id="wl-mine-detail">' + esc(t("wordlists.hint_add")) + "</span>",
        ctl: button("add", "wordlists.add_words") + button("import-mine", "words.import", "", ' title="' + esc(t("words.import_tip")) + '"') +
          '<span class="wl-mine-ctl" id="wl-mine-ctl" hidden>' + button("edit-mine", "wordlists.edit") +
          button("export-mine", "words.export", "", ' title="' + esc(t("words.export_tip")) + '"') +
          button("remove-mine", "wordlists.remove", "danger") + toggle("enable-mine", false, "", t("wordlists.mine")) + "</span>" }))) +
      U.section(t("wordlists.card_imported"), U.card(
        U.block({ anchor: "wordlists-list", id: "wl-rows", cls: "wl-rows" }, '<div class="list-empty">' + esc(t("wordlists.loading")) + "</div>") +
        U.block({ anchor: "import-wordlist", cls: "toolbar" }, button("import", "wordlists.import"))), t("wordlists.hint"));
  }

  var root = null, state = null;

  function draw() {
    var host = root && root.querySelector("#wl-rows");
    if (!host || !state) return;
    var mine = state.mine || {};
    root.querySelector("#wl-mine-detail").innerHTML = U.nobreak(esc(mine.present ? (mine.detail || "") : t("wordlists.hint_add")));
    root.querySelector("#wl-mine-ctl").hidden = !mine.present;
    var mineSwitch = root.querySelector('[data-wl="enable-mine"]');
    mineSwitch.setAttribute("aria-checked", String(!!mine.enabled));
    busy(mineSwitch, false);  // not drawn again with the rows: the answer ends its wait here
    var html = "";
    (state.lists || []).forEach(function (l) {
      html += row({ cls: "wl-row stack", title: esc(l.name) + ' <span class="tag">' + esc(l.format) + "</span>", desc: U.nobreak(esc(l.detail)),
        ctl: (l.guessed > 0 ? button("view", "wordlists.view", "", ' data-id="' + esc(l.id) + '"') : "") +
          button("remove", "wordlists.remove", "danger", ' data-id="' + esc(l.id) + '"') + toggle("enable", l.enabled, l.id, l.name) });
    });
    if (!html) html = '<div class="list-empty">' + esc(t("wordlists.empty")) + "</div>";
    host.innerHTML = html;
  }
  function shown(r) { if (r && (r.lists || r.mine)) { state = r; draw(); } }
  function load() {
    return B.call("words.list").then(shown, function (e) {
      var host = root && root.querySelector("#wl-rows");
      if (host) host.innerHTML = '<div class="list-empty error">' + esc((e && e.text) || t("wordlists.error_load")) + "</div>";
    });
  }
  function listOf(id) { return (state && state.lists || []).find(function (l) { return l.id === id; }); }
  function busy(b, on) { if (b) { b.disabled = on; b.setAttribute("aria-busy", String(on)); } }

  function importFlow(b) {
    busy(b, true);
    B.call("words.import").then(function (r) {
      busy(b, false);
      if (!r || r.cancelled) return;
      var s = split(r.text || "");
      U.confirm(s[0], s[1], { ok: t("wordlists.import").replace(/[.…]+$/, "") }).then(function (yes) {
        if (!yes) return;
        busy(b, true);
        B.call("words.importConfirm", { token: r.token }).then(function (a) { busy(b, false); shown(a); }, function (e) { busy(b, false); failed(e); });
      });
    }, function (e) { busy(b, false); failed(e); });
  }

  // ---- My words to a file and back (issue #61): Export writes every word in the Add words box's
  // format; Import reads such a file (or any list typed the same way) into My words.
  function exportMine(b) {
    busy(b, true);
    B.call("my.export").then(function (r) {
      busy(b, false);
      if (!r || r.cancelled) return;
      var s = split(r.text || "");
      U.sheet(s[0], s[1], [{ id: "ok", text: t("button.ok"), primary: true }]);
    }, function (e) { busy(b, false); failed(e); });
  }
  function importMine(b) {
    busy(b, true);
    B.call("my.import").then(function (r) {
      busy(b, false);
      if (!r || r.cancelled) return;
      var s = split(r.text || "");
      U.confirm(s[0], s[1], { ok: t("words.import_do") }).then(function (yes) {
        if (!yes) return;
        busy(b, true);
        B.call("my.importConfirm", { token: r.token }).then(function (a) {
          busy(b, false);
          if (a && (a.lists || a.mine)) shown(a); else load();
          if (a && a.text) info(a.text);
        }, function (e) { busy(b, false); failed(e); load(); });
      });
    }, function (e) { busy(b, false); failed(e); });
  }

  // ---- Add words: the box, then the server's reading of each line (nothing kept until Add).
  function addWords() {
    var timer = 0, seq = 0, current = false;
    U.drawer({
      title: t("words.dialog_add"), wide: true,
      body: '<div class="field-hint">' + esc(named(t("words.add_hint"), { max: 100 })) + "</div>" +
        '<textarea class="text-input wl-box" id="wl-box" rows="8" spellcheck="false"></textarea>' +
        '<div class="field-label wl-preview-label">' + esc(t("words.preview_label")) + "</div>" +
        '<div class="wl-summary" id="wl-summary" role="status">' + esc(t("words.preview_empty")) + "</div>" +
        '<div class="wl-preview" id="wl-preview"></div>',
      buttons: [{ id: "ok", text: t("words.add"), primary: true }, { id: "cancel", text: t("words.cancel") }],
      onOpen: function (panel) {
        var box = panel.querySelector("#wl-box"), ok = panel.querySelector('[data-drawer="ok"]');
        ok.disabled = true;
        var preview = function () {
          clearTimeout(timer);
          var mine = ++seq;
          B.call("my.preview", { text: box.value }).then(function (r) {
            if (mine !== seq) return;
            current = true;
            panel.querySelector("#wl-summary").textContent = r.summary || "";
            panel.querySelector("#wl-preview").innerHTML = (r.rows || []).map(function (l) {
              return '<div class="wl-line ' + esc(l.kind) + '"><span class="wl-n">' + l.line + '.</span><span class="wl-word">' + esc(l.text) +
                '</span><span class="wl-reading">' + esc(l.reading) + '</span><span class="wl-status">' + esc(l.status) + "</span></div>";
            }).join("");
            ok.disabled = !(r.added > 0);
          }, failed);
        };
        box.addEventListener("input", function () {
          current = false;
          ok.disabled = true;
          clearTimeout(timer);
          timer = setTimeout(preview, 400);
        });
        panel._preview = preview;
        panel._current = function () { return current; };
      },
      onButton: function (id, panel) {
        clearTimeout(timer);
        if (id !== "ok") return true;
        return B.call("my.add", { text: panel.querySelector("#wl-box").value }).then(function (a) {
          shown(a);
          if (a && a.note) info(a.note);
          return true;
        }, function (e) {
          failed(e);
          panel._preview();
          return false;
        });
      },
    });
  }

  // ---- My words: the table (100 a page), its search, a reading, removing.
  function editMine() {
    var query = "", offset = 0, page = null, timer = 0, picker = null, panelEl = null;
    function selectedWords() {
      if (!page || !picker) return [];
      return picker.selected().map(function (id) { return page.rows[+id]; }).filter(Boolean);
    }
    function sync() {
      var sel = selectedWords();
      var one = sel.length === 1 && sel[0].chinese;
      var reading = panelEl.querySelector("#mw-reading");
      reading.disabled = !one;
      reading.value = one ? sel[0].word.syllables : "";
      panelEl.querySelector('[data-mw="reading"]').disabled = !one;
      panelEl.querySelector('[data-mw="remove"]').disabled = !sel.length;
      panelEl.querySelector('[data-mw="prev"]').disabled = !page || offset === 0;
      panelEl.querySelector('[data-mw="next"]').disabled = !page || !page.more;
    }
    function fetch() {
      return B.call("my.query", { query: query, offset: offset }).then(function (r) {
        page = r;
        offset = r.offset;
        var host = panelEl.querySelector("#mw-list");
        host.innerHTML = U.list({ id: "mywords", multi: true, label: t("wordlists.mine"), empty: r.page,
          cols: [{ title: t("words.col_word"), width: "minmax(120px, 1fr)" }, { title: U.label("words.reading"), width: "2fr" }],
          rows: r.rows.map(function (w) { return { id: String(w.i), cells: [esc(w.text), '<span class="mw-reading">' + esc(w.reading) + "</span>"] }; }) });
        picker = U.bindList(host.querySelector(".list"), { onSelect: sync });
        panelEl.querySelector("#mw-page").textContent = r.page;
        sync();
      }, failed);
    }
    U.drawer({
      title: t("words.dialog_edit"), wide: true,
      body: '<input type="search" class="text-input mw-search" id="mw-search" spellcheck="false" placeholder="' + esc(U.label("words.search")) + '" aria-label="' + esc(U.label("words.search")) + '">' +
        '<div id="mw-list" class="mw-list"></div>' +
        '<div class="mw-pager"><span id="mw-page" class="mw-page"></span><button type="button" class="btn small" data-mw="prev">' + esc(t("words.previous")) +
        '</button><button type="button" class="btn small" data-mw="next">' + esc(t("words.next")) + "</button></div>" +
        '<div class="mw-edit"><label class="field mw-field"><span class="field-label">' + esc(U.label("words.reading")) + '</span><input type="text" class="text-input" id="mw-reading" spellcheck="false" autocomplete="off"></label>' +
        '<button type="button" class="btn small" data-mw="reading">' + esc(t("words.set_reading")) + '</button><button type="button" class="btn small danger" data-mw="remove">' +
        esc(t("words.remove_selected")) + "</button></div>",
      buttons: [{ id: "close", text: t("scheme.close"), primary: true }],
      onOpen: function (panel) {
        panelEl = panel;
        panel.querySelector("#mw-search").addEventListener("input", function (e) {
          clearTimeout(timer);
          timer = setTimeout(function () { query = e.target.value; offset = 0; fetch(); }, 300);
        });
        panel.addEventListener("click", function (e) {
          var b = e.target.closest("[data-mw]");
          if (!b || b.disabled) return;
          var act = b.dataset.mw;
          if (act === "prev") { offset = Math.max(0, offset - 100); fetch(); }
          else if (act === "next") { offset += 100; fetch(); }
          else if (act === "reading") {
            var w = selectedWords()[0];
            var pinyin = panel.querySelector("#mw-reading").value.trim();
            if (!w || !pinyin || pinyin === w.word.syllables) return;
            B.call("my.setReading", { word: w.word, pinyin: pinyin }).then(function (a) { shown(a); fetch(); }, failed);
          } else if (act === "remove") {
            var words = selectedWords();
            if (!words.length) return;
            var s = split(named(t("words.remove_confirm"), { count: words.length }));
            U.confirm(s[0], s[1], { ok: t("wordlists.remove"), danger: true }).then(function (yes) {
              if (yes) B.call("my.remove", { words: words.map(function (w) { return w.word; }) }).then(function (a) { shown(a); fetch(); }, failed);
            });
          }
        });
        panel.querySelector("#mw-reading").addEventListener("keydown", function (e) {
          if (e.key === "Enter") { e.preventDefault(); panel.querySelector('[data-mw="reading"]').click(); }
        });
        fetch();
      },
      onButton: function () { clearTimeout(timer); return true; },
    }).then(function () { load(); });
  }

  function onClick(e) {
    var b = e.target.closest("[data-wl]");
    if (!b || b.disabled) return;
    var act = b.dataset.wl, id = b.dataset.id;
    if (act === "import") importFlow(b);
    else if (act === "add") addWords();
    else if (act === "edit-mine") editMine();
    else if (act === "export-mine") exportMine(b);
    else if (act === "import-mine") importMine(b);
    else if (act === "enable" || act === "enable-mine") {
      var on = b.getAttribute("aria-checked") !== "true";
      b.setAttribute("aria-checked", String(on));  // at once; the answer is the truth
      busy(b, true);
      B.call(act === "enable" ? "words.setEnabled" : "my.setEnabled", act === "enable" ? { id: id, enabled: on } : { enabled: on })
        .then(function (a) { shown(a); }, function (e) { failed(e); load(); });
    } else if (act === "remove" || act === "remove-mine") {
      var text = act === "remove" ? (listOf(id) || {}).removeText : state.mine.removeText;
      var s = split(text || "");
      U.confirm(s[0], s[1], { ok: t("wordlists.remove"), danger: true }).then(function (yes) {
        if (!yes) return;
        B.call(act === "remove" ? "words.remove" : "my.removeAll", act === "remove" ? { id: id } : {}).then(shown, function (e) { failed(e); load(); });
      });
    } else if (act === "view") {
      var l = listOf(id);
      if (!l) return;
      B.call("words.guessed", { id: id, name: l.name, guessed: l.guessed }).then(function (r) {
        // A short title; the host's sentence ("these words of ... were worked out") and the list below it.
        U.sheet(t("wordlists.guessed_title"), r.text || "", [{ id: "ok", text: t("button.ok"), primary: true }]);
      }, failed);
    }
  }
  function mount(el) {
    root = el;
    el.addEventListener("click", onClick);
    if (state) draw();
    load();
  }
  function unmount() {
    if (root) root.removeEventListener("click", onClick);
    root = null;
  }

  // Settings search (search.js): one entry per row, `id` = the row's anchor (U.row({anchor})).
  var search = [
    { id: "my-words", title: "wordlists.mine", options: ["wordlists.add_words", "wordlists.edit", "words.export", "words.import"], keywords: "我的词表 自造词 添加词语 用户词库 个人词库 导出 导入 备份 my words user dictionary personal export import backup" },
    { id: "import-wordlist", title: "wordlists.import", desc: "wordlists.hint", options: ["wordlists.format_scel", "wordlists.format_rime", "wordlists.format_pinyin_text", "wordlists.format_english_text"], keywords: "导入词库 细胞词库 scel rime dict.yaml import dictionary" },
    { id: "wordlists-list", title: "wordlists.card_imported", options: ["wordlists.view", "wordlists.remove"], keywords: "词表 词库 列表 启用 word lists" },
  ];

  window.ZhiyiPages.register({ id: "wordlists", render: render, mount: mount, unmount: unmount, search: search });
})();
