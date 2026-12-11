// The Skin page (INVENTORY §3.2): the skin list with a preview of each, Use / Import / Rename /
// Delete / Refresh / Open folder as on the Win32 page (editor_skin_panel.cc), and the candidate box
// card (font size, layout, the typed pinyin in the box (#61), candidates per page) plus the box's light / dark / follow-Windows look
// (user 2026-12-09) and, while it follows Windows, a skin for each mode (style.skin_light / skin_dark). The list's actions are immediate (the server applies a skin at once); the card
// is saved with Apply. Rules and texts: settings/lists_view_model.h, web_api_lists.cc. How a page
// module is written: the top of ui.js; its search entries: search.js.
(function () {
  "use strict";
  var U = window.ZhiyiUI;
  var B = window.ZhiyiBridge;
  var t = U.t, esc = U.esc, label = U.label, row = U.row;

  function failed(e) {
    if (!e || e.code === "busy") return;
    U.sheet(t("window.title"), e.text || t("web.invalid_value"), [{ id: "ok", text: t("button.ok"), primary: true }]);
  }
  function button(act, key, cls) {
    return '<button type="button" class="btn small' + (cls ? " " + cls : "") + '" data-skin="' + act + '">' + esc(t(key)) + "</button>";
  }

  function options(path, view) {
    if (path === "engine.page_size") {
      return ((view.options && view.options[path]) || []).map(function (n) { return { v: n, text: String(n) }; });
    }
    // The built-in look of the mode and the skins, as {v, text} (web_api_lists.cc).
    if (path === "style.skin_light" || path === "style.skin_dark") return (view.options && view.options[path]) || [];
    return [];
  }

  function render(p) {
    // The section's title and hint over the list (no row repeating the title).
    var list = U.card(
      U.block({ anchor: "skin-list", id: "skin-list", cls: "skin-list" }) +
      '<div class="skin-status" id="skin-status" role="status" aria-live="polite"></div>' +
      '<div class="toolbar">' + button("use", "skin.use") + button("import", "skin.import") +
        button("rename", "skin.rename") + button("delete", "skin.delete", "danger") + '<span class="toolbar-gap"></span>' +
        button("refresh", "skin.refresh") + button("folder", "skin.open_folder") + "</div>"
    );
    var box = U.card(
      row({ anchor: "box-theme", title: esc(t("skin.box_theme")), desc: esc(t("skin.box_theme_hint")),
        ctl: U.seg("style.theme", [["system", "general.follow_system"], ["light", "general.light"], ["dark", "general.dark"]]) }) +
      row({ anchor: "box-skin-light", title: esc(t("skin.box_skin_light")), desc: esc(t("skin.box_skin_mode_hint")),
        ctl: U.sel("style.skin_light") }) +
      row({ anchor: "box-skin-dark", title: esc(t("skin.box_skin_dark")), ctl: U.sel("style.skin_dark") }) +
      row({ anchor: "font-size", title: esc(label("general.font_size")),
        ctl: U.seg("style.font_point", [["small", "general.small"], ["medium", "general.medium"], ["large", "general.large"]]) }) +
      row({ anchor: "layout", title: esc(label("general.layout")), desc: esc(t("general.layout_hint")),
        ctl: U.seg("style.layout", [["vertical", "general.vertical"], ["horizontal", "general.horizontal"]]) }) +
      row({ anchor: "pinyin-in-box", title: esc(t("skin.pinyin_in_box")), desc: esc(t("skin.pinyin_in_box_hint")),
        ctl: U.sw("style.pinyin_in_candidates") }) +
      row({ anchor: "page-size", title: esc(label("general.page_size")), ctl: U.sel("engine.page_size") }) +
      '<div class="card-foot">' + esc(t("skin.box_hint")) + "</div>"
    );
    return U.pageHead(p) + U.section(t("skin.card"), list, t("skin.hint")) + U.section(t("skin.card_box"), box);
  }

  var root = null, rows = [], chosen = "", note = "", picker = null, lastLook = null;

  function rowOf(id) { return rows.find(function (r) { return r.id === id; }) || null; }

  function preview(r) {
    // A small candidate box in the skin's colours (set through the CSSOM below: the CSP has no
    // style attributes).
    return '<span class="skin-swatch" data-swatch="' + esc(r.id) + '"><span class="sw-hl">1 ' + esc(t("skin.preview_first")) +
      '</span><span class="sw-text">2 ' + esc(t("skin.preview_second")) + "</span></span>";
  }
  function cell(r) {
    var tags = (r.tags || []).map(function (g) { return '<span class="tag skin-tag ' + esc(g.kind) + '">' + esc(g.text) + "</span>"; }).join("");
    return preview(r) + '<span class="skin-text"><span class="skin-line"><span class="skin-name">' + esc(r.name) + "</span>" + tags + "</span>" +
      '<span class="skin-detail' + (r.error ? " error" : "") + '">' + esc(r.detail || "") + "</span></span>";
  }

  function draw() {
    var host = root && root.querySelector("#skin-list");
    if (!host) return;
    if (!rowOf(chosen)) {
      var used = rows.find(function (r) { return r.inUse; });
      chosen = used ? used.id : (rows[0] ? rows[0].id : "");
    }
    host.innerHTML = U.list({ id: "skins", cols: [{ width: "1fr" }], label: t("skin.list_label"),
      rows: rows.map(function (r) { return { id: r.id, cells: [cell(r)], cls: "skin-row" }; }) });
    rows.forEach(function (r) {
      var sw = host.querySelector('[data-swatch="' + CSS.escape(r.id) + '"]');
      if (!sw || !r.look) return;
      sw.style.setProperty("--sw-bg", r.look.background);
      sw.style.setProperty("--sw-border", r.look.border);
      sw.style.setProperty("--sw-text", r.look.text);
      sw.style.setProperty("--sw-hl-bg", r.look.highlightBackground);
      sw.style.setProperty("--sw-hl-text", r.look.highlightText);
    });
    picker = U.bindList(host.querySelector(".list"), {
      onSelect: function (ids) { if (ids[0]) { chosen = ids[0]; note = ""; status(); } },
      onActivate: function (id) { chosen = id; useChosen(); },
    });
    if (chosen) picker.select([chosen]);
    status();
  }

  function status() {
    if (!root) return;
    var r = rowOf(chosen);
    var line = root.querySelector("#skin-status");
    if (line) line.textContent = note || (r ? r.status : t("skin.status_pick"));
    var can = { use: !!(r && r.canUse && !r.inUse), rename: !!(r && r.canRename), delete: !!(r && r.canDelete) };
    root.querySelectorAll("[data-skin]").forEach(function (b) {
      if (can[b.dataset.skin] !== undefined) b.disabled = !can[b.dataset.skin];
    });
  }

  function load() {
    return B.call("skin.list").then(function (r) { rows = r.rows || []; draw(); }, failed);
  }
  function shown(r) { if (r && r.rows) { rows = r.rows; draw(); } }

  function useChosen() {
    var r = rowOf(chosen);
    if (!r || !r.canUse) return;
    B.call("skin.use", { id: r.id }).then(function (a) { note = ""; shown(a); }, failed);
  }

  function importFlow() {
    var finish = function (r) {
      if (!r || r.cancelled) return;
      if (r.ask === "exists") {
        U.sheet(t("skin.import"), r.text, [
          { id: "replace", text: t("web.replace") },
          { id: "rename", text: t("web.keep_both"), primary: true },
          { id: "cancel", text: t("button.cancel") },
        ]).then(function (choice) {
          if (choice === "replace" || choice === "rename") B.call("skin.importResolve", { token: r.token, choice: choice }).then(finish, failed);
        });
        return;
      }
      chosen = r.id || chosen;
      note = r.note || "";
      shown(r);
    };
    B.call("skin.import").then(finish, failed);
  }

  function renameFlow() {
    var r = rowOf(chosen);
    if (!r || !r.canRename) return;
    U.drawer({
      title: t("skin.rename_title"), center: true,
      body: '<label class="field"><span class="field-label">' + esc(t("skin.rename_prompt")) + '</span><input type="text" class="text-input" id="skin-new-name" maxlength="40" spellcheck="false"></label>' +
        '<div class="field-error" id="skin-rename-error" role="alert"></div>',
      buttons: [{ id: "ok", text: t("button.ok"), primary: true }, { id: "cancel", text: t("button.cancel") }],
      onOpen: function (panel) {
        var input = panel.querySelector("#skin-new-name");
        input.value = r.renameStart || r.name;
        input.select();
        input.addEventListener("keydown", function (e) {
          if (e.key === "Enter") { e.preventDefault(); panel.querySelector('[data-drawer="ok"]').click(); }
        });
      },
      onButton: function (id, panel) {
        if (id !== "ok") return true;
        var name = panel.querySelector("#skin-new-name").value;
        if (name === (r.renameStart || r.name)) return true;
        return B.call("skin.rename", { id: r.id, name: name }).then(function (a) { note = ""; shown(a); return true; }, function (e) {
          panel.querySelector("#skin-rename-error").textContent = (e && e.text) || "";
          return false;
        });
      },
    });
  }

  function deleteFlow() {
    var r = rowOf(chosen);
    if (!r || !r.canDelete) return;
    var text = r.deleteText || "";
    var at = text.indexOf("\n\n");
    U.confirm(at < 0 ? text : text.slice(0, at), at < 0 ? "" : text.slice(at + 2), { ok: t("skin.delete"), danger: true }).then(function (yes) {
      if (!yes) return;
      B.call("skin.delete", { id: r.id }).then(function (a) { note = ""; shown(a); }, function (e) { failed(e); load(); });
    });
  }

  function onClick(e) {
    var b = e.target.closest("[data-skin]");
    if (!b || b.disabled) return;
    var act = b.dataset.skin;
    if (act === "use") useChosen();
    else if (act === "import") importFlow();
    else if (act === "rename") renameFlow();
    else if (act === "delete") deleteFlow();
    else if (act === "refresh") { note = ""; load(); }
    else if (act === "folder") B.call("skin.openFolder").then(function (a) { if (a && a.testMode) U.toast(t("web.test_mode_note")); }, failed);
  }

  // The tags "in use" / "follows Windows" follow the box look chosen on this page; a skin's swatches
  // follow the layout (its vertical colours may differ from the horizontal ones).
  function update(view) {
    var look = JSON.stringify([view.values["style.theme"], view.enabled["style.theme"], view.values["style.layout"],
      view.values["style.skin_light"], view.values["style.skin_dark"]]);  // the list's tags show the skin of each mode
    // After this turn: a click shows its value at once and sends config.set only after this call,
    // so an immediate skin.list would reach the host first and list the old look (app.js setValue).
    if (root && lastLook !== null && look !== lastLook) setTimeout(function () { if (root) load(); }, 0);
    lastLook = look;
  }
  function mount(el) {
    root = el;
    lastLook = null;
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
    { id: "skin-list", title: "skin.card", desc: "skin.hint", options: ["skin.builtin_light", "skin.builtin_dark", "skin.use", "skin.import", "skin.rename", "skin.delete", "skin.refresh", "skin.open_folder"], keywords: "皮肤 外观 主题 配色 候选框颜色 skin theme color" },
    { id: "box-theme", title: "skin.box_theme", desc: "skin.box_theme_hint", path: "style.theme", options: ["general.follow_system", "general.light", "general.dark"], keywords: "浅色 深色 暗色 跟随系统 候选框 dark light" },
    { id: "box-skin-light", title: "skin.box_skin_light", desc: "skin.box_skin_mode_hint", path: "style.skin_light", keywords: "浅色模式 皮肤 跟随系统 light mode skin" },
    { id: "box-skin-dark", title: "skin.box_skin_dark", desc: "skin.box_skin_mode_hint", path: "style.skin_dark", keywords: "深色模式 暗色 皮肤 跟随系统 dark mode skin" },
    { id: "font-size", title: "general.font_size", path: "style.font_point", options: ["general.small", "general.medium", "general.large"], keywords: "字号 字体大小 文字大小 font size" },
    { id: "layout", title: "general.layout", desc: "general.layout_hint", path: "style.layout", options: ["general.vertical", "general.horizontal"], keywords: "竖排 横排 排列 方向 layout vertical horizontal" },
    { id: "pinyin-in-box", title: "skin.pinyin_in_box", desc: "skin.pinyin_in_box_hint", path: "style.pinyin_in_candidates", keywords: "拼音 输入码 编码 候选框 显示拼音 上方 预编辑 pinyin preedit composition input code" },
    { id: "page-size", title: "general.page_size", path: "engine.page_size", keywords: "候选个数 每页 数量 candidates per page" },
  ];

  window.ZhiyiPages.register({ id: "skin", render: render, options: options, update: update, mount: mount, unmount: unmount, search: search });
})();
