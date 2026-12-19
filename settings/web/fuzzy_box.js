// The fuzzy-pinyin box: the switch, the region / saved-preset list and the ten pairs, moved out of
// pages/fuzzy.js (issue #62 P8) so a page can show it for any pinyin setting. Every path is
// `prefix + ".fuzzy_pinyin"` / `prefix + ".fuzzy_groups"`; the saved presets stay one global list
// (engine.fuzzy_presets). Checked again in C++ (config.set, basic_view_model.cc).
//
//   var box = ZhiyiFuzzy.create(prefix, anchors)  prefix: "engine"; anchors: the rows' search ids
//                                                  {enable, region, initials, finals}
//   box.html() -> the two cards       box.update(view)   after each view
//   box.onClick(e) / onInput(e) / onKey(e)            the page's listeners pass their events on
//
// The box's elements are found by data-fz-of="<prefix>" plus data-fz-el (a part), data-fz (an
// action button) or data-fz-bit (a pair), so two boxes can sit on one page.
(function () {
  "use strict";
  var U = window.ZhiyiUI;
  var t = U.t, esc = U.esc, row = U.row;

  var PRESETS = "engine.fuzzy_presets";
  // The ten pairs: bit = FuzzyGroup's bit (config.h); in two columns as the Win32 page.
  var INITIALS = [[0, "z = zh"], [1, "c = ch"], [2, "s = sh"], [3, "n = l"], [7, "l = r"], [8, "f = h"]];
  var FINALS = [[4, "an = ang"], [5, "en = eng"], [6, "in = ing"], [9, "wang = huang"]];

  function create(prefix, anchors) {
    var groupsPath = prefix + ".fuzzy_groups";
    var of = ' data-fz-of="' + esc(prefix) + '"';
    var scope = '[data-fz-of="' + CSS.escape(prefix) + '"]';
    function part(name) { return document.querySelector(scope + '[data-fz-el="' + name + '"]'); }

    function boxes(pairs) {
      return '<div class="fz-grid">' + pairs.map(function (p) {
        return '<button type="button" class="fz-box" role="checkbox" aria-checked="false"' + of + ' data-fz-bit="' + p[0] + '">' +
          '<span class="fz-check" aria-hidden="true">' + U.svg('<path d="M3 8.5 6.5 12 13 4.5"/>', "0 0 16 16") + "</span>" +
          '<span class="fz-text">' + esc(p[1]) + "</span></button>";
      }).join("") + "</div>";
    }
    function button(act, key, extra) {
      return '<button type="button" class="btn small"' + of + ' data-fz="' + act + '"' + (extra || "") + ">" + esc(t(key)) + "</button>";
    }

    // The list's choice: -1 not known yet, 0 Custom, 1.. a region of view.fuzzyRegions, or a string:
    // the name of a saved preset (engine.fuzzy_presets). Kept while another page is shown, so Custom
    // keeps its checks (customMask) until the mask changes from outside.
    var choice = -1, customMask = 0;

    function html() {
      var on = ' data-on="' + esc(groupsPath) + '"';
      return U.card(row({ anchor: anchors.enable, title: esc(t("fuzzy.enable")), desc: esc(t("fuzzy.hint")), ctl: U.sw(prefix + ".fuzzy_pinyin") })) +
        U.card(
          row({ anchor: anchors.region, attrs: on + ' data-paths="' + PRESETS + '"', title: esc(t("fuzzy.region")),
            ctl: '<button type="button" class="select"' + of + ' data-fz-el="region" data-kind="select" aria-haspopup="listbox" aria-expanded="false"><span class="val"></span>' +
              U.svg('<path d="M3 4.5 6 7.5 9 4.5"/>', "0 0 12 12") + "</button>" +
              button("delete", "fuzzy.delete_preset", ' data-fz-el="delete" hidden') + button("save", "fuzzy.save_preset", ' data-fz-el="save"') }) +
          row({ cls: "fz-save-row", attrs: on + of + ' data-fz-el="save-row" hidden', title: esc(t("fuzzy.preset_name")),
            desc: "<span" + of + ' data-fz-el="note"></span>',
            ctl: '<input type="text" class="text-input fz-name"' + of + ' data-fz-el="name" maxlength="20" spellcheck="false" autocomplete="off" aria-label="' +
              esc(t("fuzzy.preset_name")) + '">' + button("save-ok", "button.ok", ' data-fz-el="save-ok"') + button("save-cancel", "button.cancel") }) +
          row({ anchor: anchors.initials, cls: "fz-row", attrs: on, title: esc(t("fuzzy.initials")), ctl: boxes(INITIALS) }) +
          row({ anchor: anchors.finals, cls: "fz-row", attrs: on, title: esc(t("fuzzy.finals")), ctl: boxes(FINALS) }));
    }

    function state(view) {
      var values = view.values || {};
      return { mask: values[groupsPath] || 0, saved: values[PRESETS] || [], regions: view.fuzzyRegions || [] };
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
      var list = part("region");
      if (!list) return;
      var s = state(view);
      var off = view.enabled && view.enabled[groupsPath] === false;
      if (choice === -1 || maskOf(s, choice) !== s.mask) {
        customMask = s.mask;
        choice = choiceFor(s);
      }
      list.disabled = off || !s.regions.length;
      var region = s.regions[choice];
      list.querySelector(".val").textContent = typeof choice === "string" ? choice : t(region ? region.label : "fuzzy.region_custom");
      var del = part("delete");
      del.hidden = typeof choice !== "string";
      del.disabled = off;
      part("save").disabled = off;
      if (off) part("save-row").hidden = true;
      else noteName(s);
      document.querySelectorAll(scope + "[data-fz-bit]").forEach(function (b) {
        b.setAttribute("aria-checked", String(!!(s.mask & (1 << Number(b.dataset.fzBit)))));
        if (off) b.setAttribute("aria-disabled", "true"); else b.removeAttribute("aria-disabled");
        b.tabIndex = off ? -1 : 0;
      });
    }

    // The save row's note and OK button: an empty preset (no pair checked) is not saved; an existing
    // name is replaced; a new one needs room.
    function noteName(s) {
      var name = part("name").value.trim();
      var max = window.ZhiyiApp.view().fuzzyPresetMax || 20;
      var empty = !s.mask;
      var exists = !!savedPreset(s.saved, name);
      var full = !exists && s.saved.length >= max;
      part("note").textContent = empty ? t("fuzzy.preset_empty") :
        exists ? t("fuzzy.preset_replace") : full ? t("fuzzy.preset_full", max) : "";
      part("save-ok").disabled = !name || empty || full;
    }
    function showSave(open) {
      var input = part("name");
      part("save-row").hidden = !open;
      if (!open) { part("save").focus(); return; }
      input.value = typeof choice === "string" ? choice : "";
      noteName(state(window.ZhiyiApp.view()));
      input.focus();
      input.select();
    }
    function savePreset() {
      var s = state(window.ZhiyiApp.view());
      var name = part("name").value.trim();
      if (!name || !s.mask || part("save-ok").disabled) return;
      var list = s.saved.map(function (p) { return { name: p.name, groups: p.name === name ? s.mask : p.groups }; });
      if (!savedPreset(s.saved, name)) list.push({ name: name, groups: s.mask });
      choice = name;
      showSave(false);
      window.ZhiyiApp.setValue(PRESETS, list);
    }
    function deletePreset() {
      var s = state(window.ZhiyiApp.view());
      var name = choice;
      choice = 0;  // the checks stay, as Custom
      customMask = s.mask;
      window.ZhiyiApp.setValue(PRESETS, s.saved.filter(function (p) { return p.name !== name; }));
    }

    function onClick(e) {
      var el = e.target.closest(scope);
      if (!el) return;
      if (el.dataset.fzEl === "region") {
        if (el.disabled) return;
        if (U.menuOpenFor(el)) { U.closeMenu(true); return; }
        var s = state(window.ZhiyiApp.view());
        var items = s.regions.map(function (r, i) { return { v: i, text: t(r.label) }; });
        if (s.saved.length) items.push({ sep: true });
        s.saved.forEach(function (p) { items.push({ v: p.name, text: p.name }); });
        U.showMenu(el, items, choice, function (v) {
          choice = v;
          window.ZhiyiApp.setValue(groupsPath, maskOf(s, v));
        });
        return;
      }
      if (el.dataset.fz) {
        if (el.disabled) return;
        if (el.dataset.fz === "save") showSave(true);
        else if (el.dataset.fz === "save-cancel") showSave(false);
        else if (el.dataset.fz === "save-ok") savePreset();
        else if (el.dataset.fz === "delete") deletePreset();
        return;
      }
      if (el.dataset.fzBit === undefined || el.getAttribute("aria-disabled") === "true") return;
      choice = 0;
      var mask = state(window.ZhiyiApp.view()).mask;
      customMask = mask ^ (1 << Number(el.dataset.fzBit));
      window.ZhiyiApp.setValue(groupsPath, customMask);
    }
    function isName(e) { return e.target.dataset && e.target.dataset.fzEl === "name" && e.target.dataset.fzOf === prefix; }
    function onInput(e) {
      if (isName(e)) noteName(state(window.ZhiyiApp.view()));
    }
    // Enter saves, Escape closes the name row (not the window).
    function onKey(e) {
      if (!isName(e) || (e.key !== "Enter" && e.key !== "Escape")) return;
      if (e.key === "Enter") savePreset(); else showSave(false);
      e.preventDefault();
      e.stopPropagation();
    }

    return { html: html, update: update, onClick: onClick, onInput: onInput, onKey: onKey };
  }

  window.ZhiyiFuzzy = { create: create };
})();
