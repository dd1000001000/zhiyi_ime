// The scheme manager and the scheme import (INVENTORY §3.14), opened by the General page's
// "Import…" and "Manage…" (app.js data-act scheme-import / scheme-manage). The Win32 dialogs
// (editor_scheme_manager.cc, editor_schemes.cc) are an in-page sheet here (user 2026-12-09): the two
// tabs, the list (name, source, version, author, license, state), the details, Export… / Delete /
// Re-check / View keys or table / Open folder. Deleting the scheme in use falls back to Xiaohe or
// the components and saves that at once; an import is chosen in the method it came from (Apply saves it).
// The work is in C++ (web_api_lists.cc schemes.*); the General page hears of changes through
// config.changed. Not a page of its own: window.ZhiyiSchemes.manage(kind) / .import(path), path: the
// method's scheme setting the import came from (methods.<l>.<m>.shuangpin_scheme / .aux_code_scheme),
// where the new scheme is chosen. .import(path, sameId): a re-import from a scheme's own block
// (scheme_block.js): a pack with that id replaces it without asking; another id asks as usual.
(function () {
  "use strict";
  var U = window.ZhiyiUI;
  var B = window.ZhiyiBridge;
  var t = U.t, esc = U.esc;

  function failed(e) {
    if (!e || e.code === "busy") return;
    U.sheet(t("window.title"), e.text || t("web.invalid_value"), [{ id: "ok", text: t("button.ok"), primary: true }]);
  }
  function split(text) {
    // The sheet's title is one line: "imported\n• warning" puts the warnings under it.
    var at = text.indexOf("\n\n"), skip = 2;
    if (at < 0) { at = text.indexOf("\n"); skip = 1; }
    return at < 0 ? [text, ""] : [text.slice(0, at), text.slice(at + skip)];
  }

  // Import: the zip, the question when its id is taken, then what the check found.
  function importScheme(path, sameId) {
    var finish = function (r) {
      if (!r || r.cancelled) return;
      if (r.ask === "exists" && sameId && r.id === sameId) {
        return B.call("schemes.importResolve", { token: r.token, choice: "replace" }).then(finish, failed);
      }
      if (r.ask === "column") {
        // A table with several aux schemes (one a column): import which one.
        var buttons = (r.columns || []).map(function (name, i) { return { id: "c" + i, text: name, primary: i === 0 }; });
        buttons.push({ id: "cancel", text: t("button.cancel") });
        U.sheet(t("scheme.import"), r.text, buttons).then(function (choice) {
          if (!/^c\d+$/.test(choice)) return;
          B.call("schemes.importResolve", { token: r.token, choice: "column", column: Number(choice.slice(1)) }).then(finish, failed);
        });
        return;
      }
      if (r.ask === "exists") {
        U.sheet(t("scheme.import"), r.text, [
          { id: "replace", text: t("web.replace") },
          { id: "rename", text: t("web.keep_both"), primary: true },
          { id: "cancel", text: t("button.cancel") },
        ]).then(function (choice) {
          if (choice === "replace" || choice === "rename") B.call("schemes.importResolve", { token: r.token, choice: choice }).then(finish, failed);
        });
        return;
      }
      var s = split(r.text || "");
      U.sheet(s[0], s[1], [{ id: "ok", text: t("button.ok"), primary: true }]);
    };
    return B.call("schemes.import", path ? { path: path } : {}).then(finish, failed);
  }

  function manage(kind) {
    var rows = [], chosen = "", picker = null, panelEl = null, viewKey = "scheme.view_keys";
    kind = kind === "aux" ? "aux" : "shuangpin";

    function rowOf(ref) { return rows.find(function (r) { return r.ref === ref; }) || null; }
    // The details in the page's font; a key or code table (View keys) in a fixed-width one.
    function details(text, table) {
      var el = panelEl.querySelector("#sm-details");
      el.textContent = text;
      el.classList.toggle("mono", !!table);
    }
    function sync() {
      var r = rowOf(chosen);
      var on = { export: r && r.canExport, delete: r && r.canDelete, recheck: r && r.canRecheck, view: !!r, folder: r && r.hasFolder };
      panelEl.querySelectorAll("[data-sm]").forEach(function (b) { if (on[b.dataset.sm] !== undefined) b.disabled = !on[b.dataset.sm]; });
      panelEl.querySelector('[data-sm="view"]').textContent = t(viewKey);
      panelEl.querySelectorAll("[data-sm-tab]").forEach(function (b) { b.setAttribute("aria-pressed", String(b.dataset.smTab === kind)); });
    }
    function draw(keep) {
      if (keep !== undefined) chosen = keep;
      if (!rowOf(chosen)) chosen = rows.length ? rows[0].ref : "";
      var host = panelEl.querySelector("#sm-list");
      host.innerHTML = U.list({ id: "schemes", label: t("scheme.manager_title"),
        cols: [{ title: t("scheme.col_name"), width: "minmax(120px, 1.6fr)" }, { title: t("scheme.col_source"), width: "1fr" },
          { title: t("scheme.col_version"), width: "70px" }, { title: t("scheme.col_author"), width: "1fr" },
          { title: t("scheme.col_license"), width: "0.8fr" }, { title: t("scheme.col_state"), width: "1.2fr" }],
        rows: rows.map(function (r) {
          return { id: r.ref, cells: [esc(r.name) + (r.inUse ? ' <span class="tag sm-use">' + esc(t("skin.tag_in_use")) + "</span>" : ""), esc(r.source), esc(r.version),
            '<span class="sm-wrap" title="' + esc(r.author) + '">' + esc(r.author) + "</span>", '<span class="sm-wrap" title="' + esc(r.license) + '">' + esc(r.license) + "</span>",
            '<span class="sm-state ' + esc(r.stateKind) + '">' + esc(r.state) + "</span>"] };
        }) });
      picker = U.bindList(host.querySelector(".list"), {
        onSelect: function (ids) { if (ids[0]) { chosen = ids[0]; var r = rowOf(chosen); details(r ? r.details : ""); sync(); } },
      });
      if (chosen) picker.select([chosen]);
      var r = rowOf(chosen);
      details(r ? r.details : t("scheme.details_none"));
      sync();
    }
    function load(keep, then) {
      return B.call("schemes.list", { kind: kind }).then(function (a) {
        rows = a.rows || [];
        viewKey = a.viewKey || viewKey;
        draw(keep);
        if (then) details(then);
      }, failed);
    }
    function act(name) {
      var r = rowOf(chosen);
      if (!r) return;
      var args = { kind: kind, ref: r.ref };
      if (name === "view") B.call("schemes.view", args).then(function (a) { details(a.text, true); }, failed);
      else if (name === "folder") B.call("schemes.openFolder", args).then(function (a) { if (a && a.testMode) U.toast(t("web.test_mode_note")); }, failed);
      else if (name === "export") B.call("schemes.export", args).then(function (a) { if (a && !a.cancelled) details(a.text); }, failed);
      else if (name === "recheck") {
        details("…");
        B.call("schemes.recheck", args).then(function (a) { rows = a.rows || rows; draw(r.ref); details(a.text); }, function (e) { failed(e); load(r.ref); });
      } else if (name === "delete") {
        U.confirm(t("scheme.delete"), r.deleteText, { ok: t("scheme.delete"), danger: true }).then(function (yes) {
          if (!yes) return;
          B.call("schemes.delete", args).then(function (a) { rows = a.rows || rows; draw(); if (a.text) details(a.text); }, function (e) { failed(e); load(); });
        });
      }
    }
    function tab(name) {
      if (name === kind) return;
      kind = name;
      chosen = "";
      load();
    }

    var button = function (id, key, cls) {
      return '<button type="button" class="btn small' + (cls ? " " + cls : "") + '" data-sm="' + id + '">' + esc(t(key)) + "</button>";
    };
    return U.drawer({
      title: t("scheme.manager_title"), wide: true, center: true,
      body: '<div class="seg sm-tabs" role="group"><button type="button" data-sm-tab="shuangpin" aria-pressed="false">' + esc(t("scheme.tab_shuangpin")) +
          '</button><button type="button" data-sm-tab="aux" aria-pressed="false">' + esc(t("scheme.tab_aux")) + "</button></div>" +
        '<div id="sm-list" class="sm-list"></div>' +
        '<div class="sm-actions">' + button("export", "scheme.export") + button("delete", "scheme.delete", "danger") + button("recheck", "scheme.recheck") +
          button("view", "scheme.view_keys") + button("folder", "scheme.open_folder") + "</div>" +
        '<pre class="sm-details" id="sm-details" role="status" aria-live="polite"></pre>',
      buttons: [{ id: "close", text: t("scheme.close"), primary: true }],
      onOpen: function (panel) {
        panelEl = panel;
        panel.addEventListener("click", function (e) {
          var tb = e.target.closest("[data-sm-tab]");
          if (tb) { tab(tb.dataset.smTab); return; }
          var b = e.target.closest("[data-sm]");
          if (b && !b.disabled) act(b.dataset.sm);
        });
        load();
      },
    });
  }

  window.ZhiyiSchemes = { manage: manage, import: importScheme };
})();
