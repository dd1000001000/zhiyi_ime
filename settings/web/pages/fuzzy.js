// The Fuzzy page (INVENTORY §3.3): every control of the Win32 page (editor_fuzzy_panel.cc), same
// config keys, checked again in C++ (config.set engine.fuzzy_pinyin / engine.fuzzy_groups /
// engine.fuzzy_presets, basic_view_model.cc). How a page module is written: the top of ui.js; its
// search entries: search.js.
(function () {
  "use strict";
  var U = window.ZhiyiUI;
  var t = U.t, esc = U.esc, row = U.row;

  // The ten pairs: bit = FuzzyGroup's bit (config.h); in two columns as the Win32 page.
  var INITIALS = [[0, "z = zh"], [1, "c = ch"], [2, "s = sh"], [3, "n = l"], [7, "l = r"], [8, "f = h"]];
  var FINALS = [[4, "an = ang"], [5, "en = eng"], [6, "in = ing"], [9, "wang = huang"]];

  function boxes(pairs) {
    return '<div class="fz-grid">' + pairs.map(function (p) {
      return '<button type="button" class="fz-box" role="checkbox" aria-checked="false" data-fz-bit="' + p[0] + '">' +
        '<span class="fz-check" aria-hidden="true">' + U.svg('<path d="M3 8.5 6.5 12 13 4.5"/>', "0 0 16 16") + "</span>" +
        '<span class="fz-text">' + esc(p[1]) + "</span></button>";
    }).join("") + "</div>";
  }
  function button(act, key, extra) {
    return '<button type="button" class="btn small" data-fz="' + act + '"' + (extra || "") + ">" + esc(t(key)) + "</button>";
  }

  // The list's choice: -1 not known yet, 0 Custom, 1.. a region of view.fuzzyRegions, or a string:
  // the name of a saved preset (engine.fuzzy_presets). Kept while another page is shown, so Custom
  // keeps its checks (customMask) until the mask changes from outside.
  var choice = -1, customMask = 0;

  function render(p) {
    var on = ' data-on="engine.fuzzy_groups"';
    return U.pageHead(p) + '<section class="section">' +
      U.card(row({ anchor: "fuzzy-enable", title: esc(t("fuzzy.enable")), desc: esc(t("fuzzy.hint")), ctl: U.sw("engine.fuzzy_pinyin") })) +
      U.card(
        row({ anchor: "fuzzy-region", attrs: on, title: esc(t("fuzzy.region")),
          ctl: '<button type="button" class="select" id="fz-region" data-kind="select" aria-haspopup="listbox" aria-expanded="false"><span class="val"></span>' +
            U.svg('<path d="M3 4.5 6 7.5 9 4.5"/>', "0 0 12 12") + "</button>" +
            button("delete", "fuzzy.delete_preset", ' id="fz-delete" hidden') + button("save", "fuzzy.save_preset", ' id="fz-save"') }) +
        row({ cls: "fz-save-row", attrs: on + ' id="fz-save-row" hidden', title: esc(t("fuzzy.preset_name")),
          desc: '<span id="fz-note"></span>',
          ctl: '<input type="text" class="text-input" id="fz-name" maxlength="20" spellcheck="false" autocomplete="off" aria-label="' +
            esc(t("fuzzy.preset_name")) + '">' + button("save-ok", "button.ok", ' id="fz-save-ok"') + button("save-cancel", "button.cancel") }) +
        row({ anchor: "fuzzy-initials", cls: "fz-row", attrs: on, title: esc(t("fuzzy.initials")), ctl: boxes(INITIALS) }) +
        row({ anchor: "fuzzy-finals", cls: "fz-row", attrs: on, title: esc(t("fuzzy.finals")), ctl: boxes(FINALS) })) +
      "</section>";
  }

  function state(view) {
    var values = view.values || {};
    return { mask: values["engine.fuzzy_groups"] || 0, saved: values["engine.fuzzy_presets"] || [],
      regions: view.fuzzyRegions || [] };
  }
  function savedPreset(saved, name) {
    return saved.find(function (p) { return p.name === name; });
  }
  // The mask a choice stands for; undefined for a choice that is gone.
  function maskOf(s, c) {
    if (typeof c === "string") { var p = savedPreset(s.saved, c); return p && p.groups; }
    if (c === 0) return customMask;
    return s.regions[c] && s.regions[c].mask;
  }
  // On entry or an external change: a region, else a saved preset, with this mask; else Custom.
  function choiceFor(s) {
    if (!s.mask) return 0;
    var i = s.regions.findIndex(function (r, j) { return j > 0 && r.mask === s.mask; });
    if (i > 0) return i;
    var p = s.saved.find(function (x) { return x.groups === s.mask; });
    return p ? p.name : 0;
  }

  function update(view) {
    var s = state(view);
    var off = view.enabled && view.enabled["engine.fuzzy_groups"] === false;
    if (choice === -1 || maskOf(s, choice) !== s.mask) {
      customMask = s.mask;
      choice = choiceFor(s);
    }
    var list = document.getElementById("fz-region");
    list.disabled = off || !s.regions.length;
    var region = s.regions[choice];
    list.querySelector(".val").textContent = typeof choice === "string" ? choice : t(region ? region.label : "fuzzy.region_custom");
    var del = document.getElementById("fz-delete");
    del.hidden = typeof choice !== "string";
    del.disabled = off;
    document.getElementById("fz-save").disabled = off;
    if (off) document.getElementById("fz-save-row").hidden = true;
    else noteName(s);
    document.querySelectorAll("#page [data-fz-bit]").forEach(function (b) {
      b.setAttribute("aria-checked", String(!!(s.mask & (1 << Number(b.dataset.fzBit)))));
      if (off) b.setAttribute("aria-disabled", "true"); else b.removeAttribute("aria-disabled");
      b.tabIndex = off ? -1 : 0;
    });
  }

  // The save row's note and OK button: an empty preset (no pair checked) is not saved; an existing
  // name is replaced; a new one needs room.
  function noteName(s) {
    var input = document.getElementById("fz-name");
    var name = input.value.trim();
    var max = window.ZhiyiApp.view().fuzzyPresetMax || 20;
    var empty = !s.mask;
    var exists = !!savedPreset(s.saved, name);
    var full = !exists && s.saved.length >= max;
    document.getElementById("fz-note").textContent = empty ? t("fuzzy.preset_empty") :
      exists ? t("fuzzy.preset_replace") : full ? t("fuzzy.preset_full", max) : "";
    document.getElementById("fz-save-ok").disabled = !name || empty || full;
  }
  function showSave(open) {
    var saveRow = document.getElementById("fz-save-row");
    var input = document.getElementById("fz-name");
    saveRow.hidden = !open;
    if (!open) { document.getElementById("fz-save").focus(); return; }
    input.value = typeof choice === "string" ? choice : "";
    noteName(state(window.ZhiyiApp.view()));
    input.focus();
    input.select();
  }
  function savePreset() {
    var s = state(window.ZhiyiApp.view());
    var name = document.getElementById("fz-name").value.trim();
    if (!name || !s.mask || document.getElementById("fz-save-ok").disabled) return;
    var list = s.saved.map(function (p) { return { name: p.name, groups: p.name === name ? s.mask : p.groups }; });
    if (!savedPreset(s.saved, name)) list.push({ name: name, groups: s.mask });
    choice = name;
    showSave(false);
    window.ZhiyiApp.setValue("engine.fuzzy_presets", list);
  }
  function deletePreset() {
    var s = state(window.ZhiyiApp.view());
    var name = choice;
    choice = 0;  // the checks stay, as Custom
    customMask = s.mask;
    window.ZhiyiApp.setValue("engine.fuzzy_presets", s.saved.filter(function (p) { return p.name !== name; }));
  }

  var root = null;
  function onClick(e) {
    var list = e.target.closest("#fz-region");
    if (list && !list.disabled) {
      if (U.menuOpenFor(list)) { U.closeMenu(true); return; }
      var s = state(window.ZhiyiApp.view());
      var items = s.regions.map(function (r, i) { return { v: i, text: t(r.label) }; });
      if (s.saved.length) items.push({ sep: true });
      s.saved.forEach(function (p) { items.push({ v: p.name, text: p.name }); });
      U.showMenu(list, items, choice, function (v) {
        choice = v;
        window.ZhiyiApp.setValue("engine.fuzzy_groups", maskOf(s, v));
      });
      return;
    }
    var act = e.target.closest("[data-fz]");
    if (act && !act.disabled) {
      if (act.dataset.fz === "save") showSave(true);
      else if (act.dataset.fz === "save-cancel") showSave(false);
      else if (act.dataset.fz === "save-ok") savePreset();
      else if (act.dataset.fz === "delete") deletePreset();
      return;
    }
    var b = e.target.closest("[data-fz-bit]");
    if (!b || b.getAttribute("aria-disabled") === "true") return;
    choice = 0;
    var mask = state(window.ZhiyiApp.view()).mask;
    customMask = mask ^ (1 << Number(b.dataset.fzBit));
    window.ZhiyiApp.setValue("engine.fuzzy_groups", customMask);
  }
  function onInput(e) {
    if (e.target.id === "fz-name") noteName(state(window.ZhiyiApp.view()));
  }
  // Enter saves, Escape closes the name row (not the window).
  function onKey(e) {
    if (e.target.id !== "fz-name" || (e.key !== "Enter" && e.key !== "Escape")) return;
    if (e.key === "Enter") savePreset(); else showSave(false);
    e.preventDefault();
    e.stopPropagation();
  }
  function mount(el) {
    root = el;
    el.addEventListener("click", onClick);
    el.addEventListener("input", onInput);
    el.addEventListener("keydown", onKey);
  }
  function unmount() {
    if (root) {
      root.removeEventListener("click", onClick);
      root.removeEventListener("input", onInput);
      root.removeEventListener("keydown", onKey);
    }
    root = null;
  }

  // Settings search (search.js): one entry per row, `id` = the row's anchor (U.row({anchor})).
  var search = [
    { id: "fuzzy-enable", title: "fuzzy.enable", desc: "fuzzy.hint", path: "engine.fuzzy_pinyin", keywords: "模糊 前后鼻音 平翘舌 fuzzy" },
    { id: "fuzzy-region", title: "fuzzy.region", path: "engine.fuzzy_groups", keywords: "川渝 两湖 江浙沪 闽台 广东 地区 口音 保存 方案 region preset save" },
    { id: "fuzzy-initials", title: "fuzzy.initials", path: "engine.fuzzy_groups", keywords: "z=zh c=ch s=sh n=l l=r f=h 平舌 翘舌" },
    { id: "fuzzy-finals", title: "fuzzy.finals", path: "engine.fuzzy_groups", keywords: "an=ang en=eng in=ing wang=huang 前鼻音 后鼻音" },
  ];

  window.ZhiyiPages.register({ id: "fuzzy", render: render, update: update, mount: mount, unmount: unmount, search: search });
})();
