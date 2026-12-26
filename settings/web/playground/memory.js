// 记忆, a sub-page of 高级模型 (playground/advanced.js): what 自动记忆 may do, the user's notes and the changes
// 自动记忆 made. The notes come from zhiyi-server through settings/web_api_memory.cc; every change of them acts at once.
(function () {
  "use strict";
  var U = window.ZhiyiUI;
  var B = window.ZhiyiBridge;
  var t = U.t, esc = U.esc;
  var SHOWN = 5;    // changes, before "show more"
  var ROWS = 100;   // notes drawn at a time: there can be thousands, and the changes stand below them

  function tm(name) { return t.apply(null, ["playground.uni.memory_" + name].concat([].slice.call(arguments, 1))); }
  function two(n) { return (n < 10 ? "0" : "") + n; }
  // Unix seconds -> as in the list of AI changes.
  function when(seconds) {
    var d = new Date(seconds * 1000);
    return window.ZhiyiMcp.when(d.getFullYear() + "-" + two(d.getMonth() + 1) + "-" + two(d.getDate()) + " " + two(d.getHours()) + ":" + two(d.getMinutes()));
  }

  function create(anchors, functionRow, ownRow) {
    var root = null;
    var data = null;     // {notes, changes, limits, broken}; null: not read
    var problem = "";    // why it could not be read
    var find = "";       // the search box
    var all = false;     // all changes are shown
    var rows = ROWS;     // of the other notes
    var asked = 0;       // the last request; an older answer is dropped

    function html() {
      return U.card(functionRow("playground.uni.memory.model_access", anchors.auto, t("playground.uni.memory_auto"), t("playground.uni.memory_auto_desc"), "",
        U.seg("playground.uni.memory.model_access", [["read", "playground.uni.memory_can_read"], ["add", "playground.uni.memory_can_add"], ["edit", "playground.uni.memory_can_edit"]])) + ownRow("remember")) +
        U.block({ anchor: anchors.list, cls: "uni-memory-tools" },
          '<input type="search" class="text-input" data-memory="find" spellcheck="false" autocomplete="off" placeholder="' + esc(tm("search")) + '" aria-label="' + esc(tm("search")) + '">' +
          '<button type="button" class="btn small btn-primary" data-act="memory-add" disabled>' + esc(tm("add")) + "</button>") +
        '<div data-memory="lists"></div>';
    }

    function globals() { return data.notes.filter(function (n) { return n.global; }).length; }
    function noteRow(n) {
      var full = !n.global && globals() >= data.limits.global;
      var id = ' data-id="' + n.id + '"';
      return U.row({
        title: esc(n.text), desc: esc((n.auto ? tm("by_auto") + " · " : "") + when(n.changed)),
        ctl: U.btn(tm(n.global ? "unset_global" : "set_global"), "memory-global", id + (full ? ' disabled title="' + esc(tm("global_full", data.limits.global)) + '"' : "")) +
          U.btn(t("phrases.edit"), "memory-edit", id) + U.btn(t("phrases.remove"), "memory-delete", id),
      });
    }
    function changeRow(c) {
      var text = c.kind === "add" ? tm("added", c["new"]) : c.kind === "delete" ? tm("deleted", c.old) : tm("changed", c.old, c["new"]);
      return U.row({ title: esc(text), desc: esc(when(c.time)) });
    }
    function empty(text) { return '<div class="exp-empty">' + esc(text) + "</div>"; }
    function listsHtml() {
      if (!data) return problem ? U.card(empty(problem)) : "";
      var words = find.trim().toLowerCase();
      var match = function (n) { return n.text.toLowerCase().indexOf(words) >= 0; };
      var pinned = data.notes.filter(function (n) { return n.global && match(n); }).map(noteRow);
      var others = data.notes.filter(function (n) { return !n.global && match(n); });
      var hidden = others.length - rows;
      var out = data.broken ? '<div class="exp-note warn-text">' + esc(tm("broken", data.broken)) + "</div>" : "";
      if (pinned.length) out += U.section(tm("global") + " " + globals() + " / " + data.limits.global, U.card(pinned.join("")), tm("global_hint"));
      if (others.length) {
        out += U.section(tm("others"), U.card(others.slice(0, rows).map(noteRow).join("") +
          (hidden > 0 ? '<div class="card-foot">' + U.btn(t("playground.mcp.more", hidden), "memory-rows") + "</div>" : "")));
      }
      if (!pinned.length && !others.length) out += U.card(empty(tm(words ? "no_match" : "empty")));
      var changes = data.changes, more = changes.length - SHOWN;
      if (changes.length) {
        out += U.section(tm("changes"), U.card(changes.slice(0, all ? changes.length : SHOWN).map(changeRow).join("") +
          (more > 0 ? '<div class="card-foot">' + U.btn(all ? t("playground.mcp.less") : t("playground.mcp.more", more), "memory-more") + "</div>" : "")));
      }
      if (data.notes.length || changes.length) out += '<div class="uni-memory-clear">' + U.btn(tm("clear"), "memory-clear") + "</div>";
      return out;
    }
    function paint() {
      root.querySelector('[data-memory="lists"]').innerHTML = listsHtml();
      var add = root.querySelector('[data-act="memory-add"]');
      var full = !!data && data.notes.length >= data.limits.notes;
      add.disabled = !data || full;
      add.title = full ? tm("full", data.limits.notes) : "";
    }

    function show(list) {
      data = list;
      problem = "";
      paint();
    }
    // Asks and draws the new list. Fails with {code, text} when it was refused.
    function call(type, args) {
      var mine = ++asked;
      return B.call(type, args || {}).then(function (list) { if (mine === asked) show(list); });
    }
    function load() {
      return call("memory.list").catch(function (e) {
        data = null;
        problem = (e && e.text) || t("error.server_unavailable");
        paint();
      });
    }
    function refused(e) {
      U.toast((e && e.text) || t("web.invalid_value"), "error");
      load();  // another window or 自动记忆 may have changed it
    }

    function edit(note) {
      var chars = data.limits.chars;
      U.drawer({
        title: tm(note ? "edit" : "add"),
        body: '<textarea class="text-input uni-memory-text" id="memory-text" rows="5" maxlength="' + chars + '" aria-labelledby="drawer-title"></textarea><div class="field-error" id="memory-error" role="alert"></div>',
        buttons: [{ id: "ok", text: t("phrases.save"), primary: true }, { id: "cancel", text: t("button.cancel") }],
        onOpen: function (panel) {
          var text = panel.querySelector("#memory-text"), ok = panel.querySelector('[data-drawer="ok"]');
          var check = function () { ok.disabled = !text.value.trim(); };
          text.value = note ? note.text : "";
          text.addEventListener("input", check);
          check();
        },
        onButton: function (id, panel) {
          if (id !== "ok") return true;
          var text = panel.querySelector("#memory-text").value;
          return call(note ? "memory.edit" : "memory.add", note ? { id: note.id, old: note.text, text: text } : { text: text, global: false }).then(
            function () { return true; },
            function (e) {
              panel.querySelector("#memory-error").textContent = (e && e.text) || t("web.invalid_value");
              if (e && e.code === "changed") load();
              return false;
            });
        },
      });
    }

    function onClick(e) {
      var b = e.target.closest("[data-act]");
      if (!b || b.disabled) return;
      var note = data && data.notes.find(function (n) { return String(n.id) === b.dataset.id; });
      switch (b.dataset.act) {
        case "memory-add": edit(null); return;
        case "memory-edit": edit(note); return;
        case "memory-global": call("memory.setGlobal", { id: note.id, old: note.text, global: !note.global }).catch(refused); return;
        case "memory-delete": call("memory.delete", { id: note.id, old: note.text }).catch(refused); return;
        case "memory-rows": rows += ROWS; paint(); return;
        case "memory-more": all = !all; paint(); return;
        case "memory-clear":
          U.confirm(t("window.title"), tm("clear_confirm"), { ok: t("phrases.remove"), danger: true }).then(function (yes) {
            if (yes) call("memory.clear").catch(refused);
          });
          return;
      }
    }
    function onInput(e) {
      if (e.target.dataset.memory !== "find") return;
      find = e.target.value;
      rows = ROWS;
      paint();
    }
    // Each time the sub-page is entered; the page may have been drawn anew since.
    function opened() {
      var el = document.querySelector('[data-exp-page="memory"]');
      if (el !== root) {
        root = el;
        find = "";
        all = false;
        rows = ROWS;
        root.addEventListener("click", onClick);
        root.addEventListener("input", onInput);
      }
      load();
    }

    return {
      id: "memory", title: "playground.uni.memory", back: "playground.uni.mixed_back", anchor: anchors.auto, html: html, opened: opened,
      reveal: function (anchor) { return anchor === anchors.auto || anchor === anchors.list; },
    };
  }

  window.ZhiyiMemory = { create: create };
})();
