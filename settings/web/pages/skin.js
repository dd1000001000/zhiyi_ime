// The Skin page (INVENTORY §3.2): the skin list with a preview of each, Use / Import / Rename /
// Delete / Refresh / Open folder as on the Win32 page (editor_skin_panel.cc), and the candidate box
// card (font size, layout, the typed pinyin in the box (#61), Down opens more candidates (#69,
// grayed in the vertical layout: lists::enabled), candidates per page).
// Over the list, the switch "follow Windows' light / dark mode" (user 2026-12-11): while it is on,
// Use becomes "light mode" / "dark mode", which choose the skin of each mode, and the rows are
// tagged with the mode they are the look of. The list's actions and the switch are immediate (the
// server applies a skin at once); the card is saved with Apply. Rules and texts:
// settings/lists_view_model.h, web_api_lists.cc. How a page module is written: the top of ui.js;
// its search entries: search.js.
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
    return [];
  }

  function render(p) {
    // The section's title and hint over the list (no row repeating the title).
    // The switch is the page's own control (not a config row: it is applied at once, as Use).
    var list = U.card(
      row({ anchor: "skin-follow", title: esc(t("skin.follow")), desc: esc(t("skin.follow_hint")),
        ctl: '<button class="switch" type="button" role="switch" data-skin="follow" aria-checked="false"></button>' }) +
      U.block({ anchor: "skin-list", id: "skin-list", cls: "skin-list" }) +
      '<div class="skin-status" id="skin-status" role="status" aria-live="polite"></div>' +
      '<div class="toolbar">' + button("use", "skin.use") + button("light", "skin.use_light") + button("dark", "skin.use_dark") +
        button("import", "skin.import") +
        button("rename", "skin.rename") + button("delete", "skin.delete", "danger") + '<span class="toolbar-gap"></span>' +
        button("refresh", "skin.refresh") + button("folder", "skin.open_folder") + "</div>"
    );
    var box = U.card(
      row({ anchor: "font-size", title: esc(label("general.font_size")),
        ctl: U.seg("style.font_point", [["xsmall", "general.xsmall"], ["small", "general.small"], ["medium", "general.medium"], ["large", "general.large"],
          ["xlarge", "general.xlarge"], ["xxlarge", "general.xxlarge"]]) }) +
      row({ anchor: "layout", title: esc(label("general.layout")), desc: esc(t("general.layout_hint")),
        ctl: U.seg("style.layout", [["vertical", "general.vertical"], ["horizontal", "general.horizontal"]]) }) +
      row({ anchor: "pinyin-in-box", title: esc(t("skin.pinyin_in_box")), desc: esc(t("skin.pinyin_in_box_hint")),
        ctl: U.sw("style.pinyin_in_candidates") }) +
      row({ anchor: "expand-on-down", title: esc(t("skin.expand_on_down")), desc: esc(t("skin.expand_on_down_hint")),
        ctl: U.sw("style.expand_on_down") }) +
      row({ anchor: "page-size", title: esc(label("general.page_size")), ctl: U.sel("engine.page_size") }) +
      '<div class="card-foot">' + esc(t("skin.box_hint")) + "</div>"
    );
    return U.pageHead(p) + U.section(t("skin.card"), list, t("skin.card_hint")) + U.section(t("skin.card_box"), box);
  }

  var root = null, rows = [], follow = false, chosen = "", note = "", picker = null, lastLook = null;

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
      var used = rows.find(function (r) { return r.inUse || r.forLight; });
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
      onActivate: function (id) { chosen = id; if (!follow) useChosen(); },
    });
    if (chosen) picker.select([chosen]);
    status();
  }

  function status() {
    if (!root) return;
    var r = rowOf(chosen);
    var line = root.querySelector("#skin-status");
    if (line) line.textContent = note || (r ? r.status : t("skin.status_pick"));
    var sw = root.querySelector('[data-skin="follow"]');
    if (sw) sw.setAttribute("aria-checked", follow ? "true" : "false");
    // Switch off: Use; on: one button for each mode.
    var can = { use: !!(r && r.canUse && !r.inUse), light: !!(r && r.canLight && !r.forLight),
      dark: !!(r && r.canDark && !r.forDark), rename: !!(r && r.canRename), delete: !!(r && r.canDelete) };
    var shownFor = { use: !follow, light: follow, dark: follow };
    root.querySelectorAll("[data-skin]").forEach(function (b) {
      var act = b.dataset.skin;
      if (shownFor[act] !== undefined) b.hidden = !shownFor[act];
      if (can[act] !== undefined) b.disabled = !can[act];
    });
  }

  function load() {
    return B.call("skin.list").then(shown, failed);
  }
  function shown(r) { if (r && r.rows) { rows = r.rows; follow = !!r.follow; draw(); } }

  function useChosen() {
    var r = rowOf(chosen);
    if (!r || !r.canUse) return;
    B.call("skin.use", { id: r.id }).then(function (a) { note = ""; shown(a); }, failed);
  }
  function useFor(mode) {
    var r = rowOf(chosen);
    if (!r || !(mode === "dark" ? r.canDark : r.canLight)) return;
    B.call("skin.useFor", { id: r.id, mode: mode }).then(function (a) { note = ""; shown(a); }, failed);
  }
  function setFollow(on) {
    B.call("skin.follow", { on: on }).then(function (a) { note = ""; shown(a); }, failed);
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
    else if (act === "follow") setFollow(!follow);
    else if (act === "light" || act === "dark") useFor(act);
    else if (act === "import") importFlow();
    else if (act === "rename") renameFlow();
    else if (act === "delete") deleteFlow();
    else if (act === "refresh") { note = ""; load(); }
    else if (act === "folder") B.call("skin.openFolder").then(function (a) { if (a && a.testMode) U.toast(t("web.test_mode_note")); }, failed);
  }

  // A skin's swatches follow the layout (its vertical colours may differ from the horizontal ones).
  function update(view) {
    var look = JSON.stringify([view.values["style.layout"]]);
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
    { id: "skin-follow", title: "skin.follow", desc: "skin.follow_hint", options: ["skin.use_light", "skin.use_dark"], keywords: "浅色 深色 暗色 跟随系统 深色模式 浅色模式 夜间 候选框颜色 dark light mode night" },
    { id: "skin-list", title: "skin.card", desc: "skin.card_hint", options: ["skin.builtin_light", "skin.builtin_dark", "skin.use", "skin.import", "skin.rename", "skin.delete", "skin.refresh", "skin.open_folder"], keywords: "皮肤 外观 主题 配色 候选框颜色 skin theme color" },
    { id: "font-size", title: "general.font_size", path: "style.font_point", options: ["general.xsmall", "general.small", "general.medium", "general.large", "general.xlarge", "general.xxlarge"], keywords: "字号 字体大小 文字大小 font size" },
    { id: "layout", title: "general.layout", desc: "general.layout_hint", path: "style.layout", options: ["general.vertical", "general.horizontal"], keywords: "竖排 横排 排列 方向 layout vertical horizontal" },
    { id: "pinyin-in-box", title: "skin.pinyin_in_box", desc: "skin.pinyin_in_box_hint", path: "style.pinyin_in_candidates", keywords: "拼音 输入码 编码 候选框 显示拼音 上方 预编辑 pinyin preedit composition input code" },
    { id: "expand-on-down", title: "skin.expand_on_down", desc: "skin.expand_on_down_hint", path: "style.expand_on_down", keywords: "展开 更多候选 下箭头 方向键 候选面板 多行 翻页 微信 expand more candidates down arrow panel grid" },
    { id: "page-size", title: "general.page_size", path: "engine.page_size", keywords: "候选个数 每页 数量 candidates per page" },
  ];

  window.ZhiyiPages.register({ id: "skin", render: render, options: options, update: update, mount: mount, unmount: unmount, search: search });
})();
