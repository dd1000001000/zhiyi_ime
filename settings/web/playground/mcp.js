// The Playground page's MCP card: an AI app sees and changes settings through zhiyi-mcp.exe. What is sent
// to the AI's provider, how to connect, one switch per method, and the changes AI made (read only; from
// zhiyi-server through settings/web_api_playground.cc). The card around it: pages/playground.js.
(function () {
  "use strict";
  var U = window.ZhiyiUI;
  var B = window.ZhiyiBridge;
  var t = U.t, esc = U.esc;
  var METHOD = "playground.mcp.methods.";
  var TABS = { methods: "playground.mcp.tab_methods", changes: "playground.mcp.tab_changes" };

  function clean(s) { return String(s || "").replace(/\s*[:：]\s*$/, ""); }

  // "2026-12-22 14:02:31" (local time) -> "today 14:02"
  function when(time) {
    var m = /^(\d{4})-(\d\d)-(\d\d) (\d\d:\d\d)/.exec(time || "");
    if (!m) return time || "";
    var day = new Date(+m[1], m[2] - 1, +m[3]);
    var today = new Date();
    var ago = Math.round((new Date(today.getFullYear(), today.getMonth(), today.getDate()) - day) / 86400000);
    if (ago === 0) return t("playground.mcp.today", m[4]);
    if (ago === 1) return t("playground.mcp.yesterday", m[4]);
    var form = { month: "short", day: "numeric" };
    if (day.getFullYear() !== today.getFullYear()) form.year = "numeric";
    return new Intl.DateTimeFormat(document.documentElement.lang, form).format(day) + " " + m[4];
  }

  function create(anchors) {
    var root = null;
    var info = null;     // view.playground.mcp
    var tab = "methods";
    var history = null;  // {changes, more, last_connection}; null: not read
    var unread = false;  // zhiyi-server did not answer
    var asked = 0;       // the last request; an older answer is dropped

    function methodRows(write) {
      return info.methods.filter(function (m) { return m.write === write; }).map(function (m) {
        return U.row({ title: esc(t(m.title)) + ' <code class="mcp-name">' + esc(m.name) + "</code>", desc: esc(t(m.title + "_desc")), ctl: U.sw(METHOD + m.name) });
      }).join("");
    }
    function html() {
      info = window.ZhiyiApp.view().playground.mcp;
      var server = U.block({ anchor: anchors.server, cls: "mcp-server" },
        '<div class="mcp-server-text"><div class="row-title">' + esc(t("playground.mcp.server")) + '</div><div class="row-desc">' + esc(t("playground.mcp.server_desc")) + "</div>" +
        '<code class="mcp-code">' + esc(info.program) + '</code><div class="row-desc" data-mcp="last" hidden></div></div>' +
        '<div class="mcp-copy">' + U.btn(t("playground.mcp.copy_command"), "mcp-copy-command") + U.btn(t("playground.mcp.copy_json"), "mcp-copy-json") + "</div>");
      var tabs = '<div class="seg exp-tabs no-anim" role="tablist"><span class="seg-thumb" aria-hidden="true"></span>' + Object.keys(TABS).map(function (id) {
        return '<button type="button" role="tab" id="mcp-tab-' + id + '" data-mcp-tab="' + id + '" aria-controls="mcp-panel-' + id + '">' + esc(t(TABS[id])) + "</button>";
      }).join("") + "</div>";
      var methods = '<div class="mcp-group" data-mcp="group" data-anchor="' + anchors.methods + '"><h3 class="exp-sub">' + esc(t("playground.mcp.read")) + "</h3>" + methodRows(false) +
        '<h3 class="exp-sub">' + esc(t("playground.mcp.write")) + "</h3>" + methodRows(true) +
        '<div class="card-foot mcp-foot">' + esc(t("playground.mcp.reconnect")) + "</div></div>";
      var changes = U.block({ anchor: anchors.changes });
      var panel = { methods: methods, changes: changes };
      return '<div class="exp-note">' + esc(t("playground.mcp.sent")) + "</div>" + server + tabs + Object.keys(TABS).map(function (id) {
        return '<div role="tabpanel" id="mcp-panel-' + id + '" aria-labelledby="mcp-tab-' + id + '">' + panel[id] + "</div>";
      }).join("");
    }

    function showTab(id) {
      tab = id;
      root.querySelectorAll("[data-mcp-tab]").forEach(function (b) {
        var on = b.dataset.mcpTab === id;
        b.setAttribute("aria-selected", String(on));
        b.tabIndex = on ? 0 : -1;
      });
      Object.keys(TABS).forEach(function (x) { root.querySelector("#mcp-panel-" + x).hidden = x !== id; });
      U.placeThumbs(false);
    }

    // ---- the changes AI made
    function pageName(id) {
      var p = U.PAGES.find(function (x) { return x.id === id; });
      return p ? t(p.key) : id;
    }
    function changeRow(c) {
      return U.row({
        cls: "mcp-change",
        title: c.items.map(function (i) {
          return esc(t("playground.mcp.change", pageName(i.page), clean(i.title), i.old_text, i.new_text));
        }).join("<br>"),
        desc: esc((c.client ? c.client + " · " : "") + when(c.time)),
      });
    }
    function paintChanges() {
      var out = "";
      if (unread) out = '<div class="exp-empty">' + esc(t("playground.mcp.changes_unavailable")) + "</div>";
      else if (history && !history.changes.length) out = '<div class="exp-empty">' + esc(t("playground.mcp.no_changes")) + "</div>";
      else if (history) {
        var button = history.more > 0 ? U.btn(t("playground.mcp.more", Math.min(history.more, info.step)), "mcp-more")
          : history.changes.length > info.shown ? U.btn(t("playground.mcp.less"), "mcp-less") : "";
        out = history.changes.map(changeRow).join("") + (button ? '<div class="card-foot mcp-foot">' + button + "</div>" : "");
      }
      root.querySelector('[data-anchor="' + anchors.changes + '"]').innerHTML = out;
    }
    function paintLast() {
      var last = history && history.last_connection;
      var el = root.querySelector("[data-mcp=last]");
      el.hidden = !last;
      if (last) {
        el.textContent = last.client ? t("playground.mcp.last_connection", last.client, when(last.time))
          : t("playground.mcp.last_connection_unnamed", when(last.time));
      }
    }
    function ask(skip, limit, done, failed) {
      var mine = ++asked;
      B.call("playground.history", { skip: skip, limit: limit }).then(
        function (r) { if (root && mine === asked) done(r); },
        function () { if (root && mine === asked) failed(); });
    }
    function unavailable() { history = null; unread = true; paintLast(); paintChanges(); }
    // The newest changes. With nothing new the list stays as it is, also when more of it is shown.
    function load() {
      ask(0, info.shown, function (r) {
        var same = !!history && r.more + r.changes.length === history.more + history.changes.length &&
          JSON.stringify(r.changes[0]) === JSON.stringify(history.changes[0]);
        if (same) history.last_connection = r.last_connection;
        else history = r;
        unread = false;
        paintLast();
        if (!same) paintChanges();
      }, unavailable);
    }
    function focusFoot() {
      var b = root.querySelector(".mcp-foot button");
      if (b) b.focus();
    }
    function more() {
      ask(history.changes.length, info.step, function (r) {
        history = { changes: history.changes.concat(r.changes), more: r.more, last_connection: r.last_connection };
        paintChanges();
        focusFoot();
      }, unavailable);
    }
    function less() {
      history.more += history.changes.length - info.shown;
      history.changes = history.changes.slice(0, info.shown);
      paintChanges();
      focusFoot();
    }

    // ---- events
    function copy(what) {
      B.call("playground.copy", { what: what }).then(function () { U.toast(t("playground.mcp.copied")); },
        function (e) { U.toast((e && e.text) || t("playground.mcp.copy_failed"), "error"); });
    }
    function onClick(e) {
      var tb = e.target.closest("[data-mcp-tab]");
      if (tb) { showTab(tb.dataset.mcpTab); return; }
      var a = e.target.closest("[data-act]");
      switch (a && a.dataset.act) {
        case "mcp-copy-command": copy("command"); return;
        case "mcp-copy-json": copy("json"); return;
        case "mcp-more": more(); return;
        case "mcp-less": less(); return;
      }
    }
    // Left / right move between the two tabs, as on the Learning page.
    function onKey(e) {
      if (!e.target.closest("[data-mcp-tab]") || (e.key !== "ArrowLeft" && e.key !== "ArrowRight")) return;
      showTab(tab === "methods" ? "changes" : "methods");
      root.querySelector('[data-mcp-tab="' + tab + '"]').focus();
      e.preventDefault();
    }
    function onActive(d) { if (d && d.active) load(); }

    function mount(el) {
      root = el;
      history = null;
      unread = false;
      showTab(tab);
      el.addEventListener("click", onClick);
      el.addEventListener("keydown", onKey);
      B.on("config.changed", load);  // also sent after an AI app changed something
      B.on("app.active", onActive);
      load();
    }
    function unmount() {
      root.removeEventListener("click", onClick);
      root.removeEventListener("keydown", onKey);
      B.off("config.changed", load);
      B.off("app.active", onActive);
      root = null;
    }
    function update(view) {
      if (root) root.querySelector("[data-mcp=group]").classList.toggle("is-off", !view.values["playground.mcp.enable"]);
    }
    // Shows the tab of a search place; false: not a place of this card.
    function reveal(anchor) {
      if (anchor === anchors.methods || anchor === anchors.changes) showTab(anchor === anchors.changes ? "changes" : "methods");
      return anchor === anchors.server || anchor === anchors.methods || anchor === anchors.changes;
    }

    return {
      id: "mcp", icon: '<path d="M11 3.5l1.7 4.8 4.8 1.7-4.8 1.7L11 16.5l-1.7-4.8L4.5 10l4.8-1.7z"/><path d="M18 14.5l.8 2.2 2.2.8-2.2.8-.8 2.2-.8-2.2-2.2-.8 2.2-.8z"/>',
      title: "playground.mcp.title", desc: "playground.mcp.desc", path: "playground.mcp.enable", anchor: anchors.card,
      html: html, mount: mount, unmount: unmount, update: update, reveal: reveal,
    };
  }

  window.ZhiyiMcp = { create: create, when: when };
})();
