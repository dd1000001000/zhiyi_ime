// The settings panels of the Languages & input page (pages/input.js; issue #62, settings/DESIGN.zh-CN.md
// §3.4): one panel per method (its own settings, methods.<lang>.<method>.*, input_view_model.h) and one
// per language. The rows are the shared blocks (fuzzy_box.js, sp_keyboard.js, scheme_block.js) and
// plain U rows on the method's paths, so app.js syncs them as any row. A chosen shuangpin or aux-code
// scheme shows its own block (DESIGN §3.8): the keyboard, what the scheme carries, its manage buttons.
//
//   ZhiyiInputPanels.kind(lang, method) -> "pinyin" | "shuangpin" | "zhuyin" | "jyutping" | "table" | "words" |
//       "letters" | "lang"
//   ZhiyiInputPanels.html(lang, method, names) -> the panel's rows (method null: the language's panel);
//       names {lang, method}: the shown names
//   ZhiyiInputPanels.update(view, lang, method)  after each view: the fuzzy box, the keyboard, the
//       aux-code status line of the panel shown
//   ZhiyiInputPanels.fuzzy(lang, method) -> the panel's fuzzy box (its events go there) or null
//   ZhiyiInputPanels.options(path, view) -> the items of a method's list (scheme, lead key, which
//       character), or null for a path not of a method
//   ZhiyiInputPanels.reset()  on mount / unmount: the keyboards ask for their keys again
//   ZhiyiInputPanels.onClick(e) -> true when it was the panel's own (a jyutping lazy pair, a data link)
//
// Traditional's zhuyin and jyutping (ZHUYIN_JYUTPING_DESIGN §7, §11) have a panel each: zhuyin's layout
// list with the layout's keyboard (sp_keyboard.js, keys from input.zhuyinKeys), its typing and
// choosing options, its fixed select keys and Shift+letter; jyutping's options and the seven lazy pairs.
// Both end with the line naming their data (links: about.openLink). Pinyin methods (and jyutping)
// have "Shift+letter" (PR #88: start English / type the capital letter) and "Tab key" (issue #96:
// move through the candidates / fix the highlighted one).
//
// A shape-code table (Wubi 86 or an imported "table:<id>", #76) is the "table" kind: its panel is
// input_tables.js's.
(function () {
  "use strict";
  var U = window.ZhiyiUI;
  var B = window.ZhiyiBridge;
  var T = window.ZhiyiInputTables;
  var t = U.t, esc = U.esc, label = U.label, row = U.row;

  var FUZZY_ANCHORS = { enable: "fuzzy-enable", region: "fuzzy-region", initials: "fuzzy-initials", finals: "fuzzy-finals" };
  // input_view_model.cc's choices, in the order the list shows them.
  var ZHUYIN_LAYOUTS = {
    dachen: "zhuyin.layout_dachen", eten: "zhuyin.layout_eten", eten26: "zhuyin.layout_eten26",
    hsu: "zhuyin.layout_hsu", ibm: "zhuyin.layout_ibm", pinyin: "zhuyin.layout_pinyin",
  };
  // [id, name, example]
  var LAZY_PAIRS = [
    ["n_l", "jyutping.pair_n_l", "jyutping.pair_n_l_hint"], ["ng_zero", "jyutping.pair_ng_zero", "jyutping.pair_ng_zero_hint"],
    ["gw_g", "jyutping.pair_gw_g", "jyutping.pair_gw_g_hint"], ["kw_k", "jyutping.pair_kw_k", "jyutping.pair_kw_k_hint"],
    ["ng_n", "jyutping.pair_ng_n", "jyutping.pair_ng_n_hint"], ["k_t", "jyutping.pair_k_t", "jyutping.pair_k_t_hint"],
    ["ng_m", "jyutping.pair_ng_m", "jyutping.pair_ng_m_hint"],
  ];
  // The data sources' names as the panels show them (about.openLink ids).
  var DATA_NAMES = { libchewing_data: "libchewing-data", rime_cantonese: "rime-cantonese", wordshk: "words" + ".hk" };
  var SHIFT_LETTER = [["english", "input.shift_letter_english"], ["capital", "input.shift_letter_capital"]];
  var TAB_KEY = [["cycle", "input.tab_key_cycle"], ["lock", "input.tab_key_lock"]];

  function kind(lang, method) {
    if (!method) return "lang";
    if (lang === "en") return method === "words" ? "words" : "letters";
    if (T.isTable(method)) return "table";
    return method === "full" ? "pinyin" : method;
  }
  function prefixOf(lang, method) { return "methods." + lang + "." + method; }

  // Made once per method: a fuzzy box keeps its list choice, a keyboard its drawn keys.
  var boxes = {}, keyboards = {}, schemeBlocks = {};
  function boxFor(prefix) {
    if (!boxes[prefix]) boxes[prefix] = window.ZhiyiFuzzy.create(prefix, FUZZY_ANCHORS);
    return boxes[prefix];
  }
  function keyboardFor(path, ask, titleKey) {
    if (!keyboards[path]) keyboards[path] = window.ZhiyiSpKeyboard.create(path, ask, titleKey);
    return keyboards[path];
  }
  function zhuyinKeyboard(p) {
    return keyboardFor(p + ".layout", function (layout) { return B.call("input.zhuyinKeys", { layout: layout }); }, "zhuyin.layout");
  }
  // A read-only preview needs only the compiled layout, not the Traditional dictionaries.
  function previewZhuyin(box, layout) {
    var keyboard = zhuyinKeyboard("hant-preview");
    keyboard.reset();
    box.innerHTML = '<div class="in-lang-sum">' + esc(layoutName(layout)) + '</div>' + keyboard.html();
    keyboard.update({ values: { "hant-preview.layout": layout } }, true);
  }
  function schemeBlockFor(kindName, path) {
    if (!schemeBlocks[path]) schemeBlocks[path] = window.ZhiyiSchemeBlock.create(kindName, path);
    return schemeBlocks[path];
  }

  function group(key) { return '<div class="in-group">' + esc(t(key)) + "</div>"; }
  // path: the method's scheme setting; an import from here chooses the new scheme there. The manager
  // ("All schemes…") is at the bottom of the scheme's own block (DESIGN §3.8: no "Manage…" here).
  function schemeButtons(kindName, path) {
    return U.btn(t("scheme.import"), "scheme-import", ' data-scheme="' + kindName + '" data-path="' + esc(path) + '"');
  }

  // Full pinyin and shuangpin (Simplified, and Traditional once it is there).
  function pinyinHtml(lang, method, names) {
    var p = prefixOf(lang, method);
    var h = "";
    if (method === "shuangpin") {
      h += group("input.group_shuangpin") +
        row({ anchor: "shuangpin-scheme", title: esc(label("general.shuangpin_scheme")), ctl: U.sel(p + ".shuangpin_scheme", "wide") + schemeButtons("shuangpin", p + ".shuangpin_scheme") }) +
        keyboardFor(p + ".shuangpin_scheme").html() + schemeBlockFor("shuangpin", p + ".shuangpin_scheme").foot();
    } else {
      h += '<div class="in-group">' + esc(names.method) + "</div>" +
        row({ title: esc(t("input.jianpin")), desc: esc(t("input.jianpin_note", names.method)) });
    }
    h += group("input.group_fuzzy") + boxFor(p).html();
    var on = function (field) { return ' data-on="' + p + "." + field + '"'; };
    var aux = schemeBlockFor("aux", p + ".aux_code_scheme");
    h += group("input.group_aux") +
      row({ anchor: "aux-code", title: esc(t("advanced.aux_code")), desc: esc(t("advanced.aux_code_hint")), descCls: "in-long", ctl: U.sw(p + ".aux_code") }) +
      row({ anchor: "aux-scheme", cls: "child", attrs: on("aux_code_scheme"), title: esc(t("advanced.aux_code_scheme")),
        desc: '<span data-in-aux-status="' + p + '"></span>', descCls: "status-line", ctl: U.sel(p + ".aux_code_scheme", "wide") + schemeButtons("aux", p + ".aux_code_scheme") }) +
      aux.head() +
      row({ anchor: "aux-key", cls: "child", attrs: on("aux_code_key"), title: esc(label("advanced.aux_code_key")), ctl: U.sel(p + ".aux_code_key", "wide") }) +
      row({ anchor: "aux-match", cls: "child", attrs: on("aux_code_match"), title: esc(label("advanced.aux_code_match")),
        desc: '<span data-scheme-suggest="' + esc(p) + '"></span>', descCls: "status-line", ctl: U.sel(p + ".aux_code_match", "wide") }) +
      row({ anchor: "aux-show", cls: "child", attrs: on("aux_code_show"), title: esc(label("advanced.aux_code_show")), ctl: U.sw(p + ".aux_code_show") }) +
      // Issue #93: shuangpin's direct aux codes (one letter after the code; two, then the gather key).
      (method === "shuangpin" ?
        row({ anchor: "aux-direct", cls: "child", attrs: on("aux_direct"), title: esc(label("input.aux_direct")),
          desc: esc(t("input.aux_direct_hint")), descCls: "in-long", ctl: U.sw(p + ".aux_direct") }) +
        // Issue #116: before the usual first candidate instead of after it.
        row({ anchor: "aux-direct-first", cls: "child", attrs: on("aux_direct_first"), title: esc(label("input.aux_direct_first")),
          desc: esc(t("input.aux_direct_first_hint")), descCls: "in-long", ctl: U.sw(p + ".aux_direct_first") }) +
        // Issue #96: the letter may also follow a syllable inside the sentence. The switch above includes it: then this
        // row is hidden (update), and a search for it goes to that switch (app.js goTo).
        row({ anchor: "aux-direct-sentence", cls: "child", attrs: on("aux_direct_sentence") + ' data-instead="aux-direct-first"', title: esc(label("input.aux_direct_sentence")),
          desc: esc(t("input.aux_direct_sentence_hint")), descCls: "in-long", ctl: U.sw(p + ".aux_direct_sentence") }) +
        row({ anchor: "aux-gather", cls: "child", attrs: on("aux_gather_key"), title: esc(label("input.aux_gather_key")),
          desc: esc(t("input.aux_gather_key_hint")), ctl: U.sel(p + ".aux_gather_key", "wide") }) : "") +
      row({ anchor: "aux-user", cls: "child", attrs: on("aux_code_scheme"), title: esc(label("advanced.aux_code_user")),
        desc: '<span data-scheme-userfile="' + esc(p) + '"></span><span data-scheme-usershared="' + esc(p) + '">' +
          esc(t("input.aux_user_hint")) + ' <span data-in-aux-user></span></span>' +
          '<span class="in-aux-format">' + esc(t("advanced.aux_code_user_format")) + ' <button type="button" class="link" data-act="in-aux-doc">' +
          esc(t("advanced.aux_code_user_doc")) + "</button></span>", descCls: "status-line",
        ctl: U.btn(t("advanced.aux_code_user_open"), "in-aux-folder") }) +
      aux.foot();
    h += group("zhuyin.group_choose") +
      row({ anchor: "tab-key", title: esc(t("input.tab_key")), desc: esc(t("input.tab_key_hint")), ctl: U.seg(p + ".tab_key", TAB_KEY) });
    h += group("input.group_mixed") +
      row({ anchor: "shift-letter", title: esc(t("input.shift_letter")), desc: esc(t("input.shift_letter_hint")), ctl: U.seg(p + ".shift_letter", SHIFT_LETTER) }) +
      row({ anchor: "english-candidates", title: esc(t("input.english_candidates")), desc: esc(t("input.english_candidates_hint")), ctl: U.sw(p + ".mixed_in_chinese") }) +
      row({ anchor: "english-mixed", title: esc(t("general.english_mixed")), desc: esc(t("general.english_mixed_hint")), ctl: U.sw(p + ".mixed_in_sentence") }) +
      row({ anchor: "mixed-space", title: esc(t("input.mixed_space")), desc: esc(t("input.mixed_space_hint")), ctl: U.sw(p + ".mixed_space") });
    return h;
  }

  // A data source's line at the bottom of a panel: the text with {0}, {1}… as links (about.openLink ids).
  function dataNote(text, links, anchor) {
    var parts = text.split(/\{(\d)\}/);
    return '<div class="in-note"' + (anchor ? ' data-anchor="' + anchor + '"' : "") + ">" + parts.map(function (part, i) {
      if (i % 2 === 0) return esc(part);
      var link = links[+part];
      return '<button type="button" class="link" data-in-link="' + esc(link) + '">' + esc(DATA_NAMES[link]) + "</button>";
    }).join("") + "</div>";
  }

  // Traditional's zhuyin (注音, ZHUYIN_JYUTPING_DESIGN §7).
  function zhuyinHtml(lang, method) {
    var p = prefixOf(lang, method);
    return group("zhuyin.group_keyboard") +
      row({ anchor: "zy-layout", title: esc(t("zhuyin.layout")), desc: '<span data-zy-note="' + esc(p) + '"></span>', descCls: "status-line", ctl: U.sel(p + ".layout", "wide") }) +
      zhuyinKeyboard(p).html() +
      group("zhuyin.group_typing") +
      row({ anchor: "zy-mode", title: esc(t("zhuyin.mode")), desc: esc(t("zhuyin.mode_hint")), descCls: "in-long",
        ctl: U.seg(p + ".mode", [["sentence", "zhuyin.mode_sentence"], ["char", "zhuyin.mode_char"]]) }) +
      row({ anchor: "zy-tone", title: esc(t("zhuyin.tone")), desc: esc(t("zhuyin.tone_hint")),
        ctl: U.seg(p + ".tone", [["optional", "zhuyin.tone_optional"], ["required", "zhuyin.tone_required"]]) }) +
      row({ anchor: "zy-initials", attrs: ' data-on="' + esc(p) + '.initials_only"', title: esc(t("zhuyin.initials_only")), desc: esc(t("zhuyin.initials_only_hint")), ctl: U.sw(p + ".initials_only") }) +
      group("zhuyin.group_choose") +
      row({ anchor: "zy-select-from", title: esc(t("zhuyin.select_from")), desc: esc(t("zhuyin.select_from_hint")),
        ctl: U.seg(p + ".select_from", [["before", "zhuyin.select_before"], ["after", "zhuyin.select_after"]]) }) +
      row({ anchor: "zy-space", title: esc(t("zhuyin.space")), desc: esc(t("zhuyin.space_hint")),
        ctl: U.seg(p + ".space", [["select", "zhuyin.space_select"], ["commit", "zhuyin.space_commit"]]) }) +
      row({ anchor: "zy-esc", title: esc(t("zhuyin.esc")), desc: esc(t("zhuyin.esc_hint")),
        ctl: U.seg(p + ".esc", [["clear", "zhuyin.esc_clear"], ["close", "zhuyin.esc_close"]]) }) +
      row({ anchor: "zy-tab-break", title: esc(t("zhuyin.tab_break")), desc: esc(t("zhuyin.tab_break_hint")), ctl: U.sw(p + ".tab_break") }) +
      row({ anchor: "zy-select-keys", title: esc(t("zhuyin.select_keys")), desc: esc(t("zhuyin.select_keys_hint")) }) +
      row({ title: esc(t("input.shift_letter")), desc: esc(t("zhuyin.shift_letter_fixed")) }) +
      '<div class="in-note">' + esc(t("zhuyin.display_note")) + "</div>" +
      group("input.group_data") + dataNote(t("zhuyin.data_line"), ["libchewing_data"]);
  }

  // Traditional's jyutping (粵拼, ZHUYIN_JYUTPING_DESIGN §11): the seven lazy pairs are check boxes
  // (the fuzzy box's look) that set the list methods.zh_hant.jyutping.lazy_pairs.
  function jyutpingHtml(lang, method) {
    var p = prefixOf(lang, method);
    var pairs = '<div class="fz-grid">' + LAZY_PAIRS.map(function (pair) {
      return '<button type="button" class="fz-box" role="checkbox" aria-checked="false" data-jp-of="' + esc(p) + '" data-jp-pair="' + pair[0] +
        '" title="' + esc(t(pair[2])) + '"><span class="fz-check" aria-hidden="true">' +
        U.svg('<path d="M3 8.5 6.5 12 13 4.5"/>', "0 0 16 16") + '</span><span class="fz-text">' + esc(t(pair[1])) + "</span></button>";
    }).join("") + "</div>";
    return group("jyutping.group_typing") +
      row({ anchor: "jp-initials", title: esc(t("jyutping.initials_only")), desc: esc(t("jyutping.initials_only_hint")), ctl: U.sw(p + ".initials_only") }) +
      row({ title: esc(t("input.shift_letter")), desc: esc(t("input.shift_letter_hint")), ctl: U.seg(p + ".shift_letter", SHIFT_LETTER) }) +
      row({ anchor: "jp-tab-key", title: esc(t("input.tab_key")), desc: esc(t("input.tab_key_hint")), ctl: U.seg(p + ".tab_key", TAB_KEY) }) +
      group("jyutping.group_lazy") +
      row({ anchor: "jp-lazy", title: esc(t("jyutping.lazy")), desc: esc(t("jyutping.lazy_hint")), ctl: U.sw(p + ".lazy") }) +
      row({ anchor: "jp-pairs", cls: "fz-row", attrs: ' data-on="' + esc(p) + '.lazy_pairs"', title: esc(t("jyutping.pairs")), ctl: pairs }) +
      group("jyutping.group_chars") +
      row({ anchor: "jp-colloquial", title: esc(t("jyutping.colloquial_first")), desc: esc(t("jyutping.colloquial_first_hint")), ctl: U.sw(p + ".colloquial_first") }) +
      group("input.group_data") +
      dataNote(t("jyutping.data_line"), ["rime_cantonese", "wordshk"], "jp-data");
  }

  function wordsHtml() {
    var p = prefixOf("en", "words");
    return row({ anchor: "english-correction", title: esc(t("general.english_correction")), desc: esc(t("general.english_correction_hint")), ctl: U.sw(p + ".correction") }) +
      row({ anchor: "auto-space", title: esc(t("general.auto_space")), desc: esc(t("input.auto_space_hint")), ctl: U.sw(p + ".auto_space") });
  }

  // A language's own settings (#62): its own punctuation table ("Edit…" opens the drawer on it);
  // Traditional's forms and its two punctuation presets: one click applies one to " ' [ ] { }
  // (punctuation.zh_hant.preset; neither is lit once the table types something else there).
  function langHtml(lang) {
    var edit = U.btn(t("punct.edit"), "in-punct", ' data-lang="' + esc(lang) + '"');
    var paths = ' data-paths="' + esc(window.ZhiyiPunct.path(lang)) + '"';
    if (lang === "en") {
      return row({ anchor: "punctuation-en", attrs: paths, title: esc(t("input.punct")), desc: esc(t("input.punct_en_hint")), ctl: edit });
    }
    var h = "";
    if (lang === "zh_hant") {
      h += row({ anchor: "hant-variant", title: esc(t("input.variant")), desc: esc(t("input.variant_hint")),
        ctl: U.seg("languages.zh_hant.variant", [["generic", "input.variant_generic"], ["tw", "input.variant_tw"], ["hk", "input.variant_hk"]]) });
      h += row({ anchor: "punctuation-preset", title: esc(t("input.hant_punct_preset")), desc: esc(t("input.hant_punct_preset_hint")),
        ctl: U.seg("punctuation.zh_hant.preset", [["corner", "input.hant_punct_corner_marks"], ["curly", "input.hant_punct_curly_marks"]]) });
    }
    h += row({ anchor: "punctuation", attrs: paths, title: esc(t("input.punct")),
      desc: esc(t(lang === "zh_hant" ? "input.punct_zh_hant_hint" : "input.punct_zh_hans_hint")), ctl: edit });
    return h;
  }

  function html(lang, method, names) {
    switch (kind(lang, method)) {
    case "pinyin":
    case "shuangpin": return pinyinHtml(lang, method, names);
    case "zhuyin": return zhuyinHtml(lang, method);
    case "jyutping": return jyutpingHtml(lang, method);
    case "table": return T.html(lang, method, names);
    case "words": return wordsHtml();
    case "letters": return row({ title: esc(t("input.letters_none")), desc: esc(t("general.english_input_hint")) });
    default: return langHtml(lang);
    }
  }

  // The zhuyin layout's line under its list: how its keys work.
  function zhuyinNote(layout) {
    if (layout === "pinyin") return t("zhuyin.kbd_note_pinyin");
    return t(layout === "hsu" || layout === "eten26" ? "zhuyin.kbd_note_26" : "zhuyin.kbd_note");
  }

  function update(view, lang, method) {
    var k = kind(lang, method);
    var p = prefixOf(lang, method);
    if (k === "zhuyin") {
      zhuyinKeyboard(p).update(view, true);
      var note = document.querySelector('[data-zy-note="' + CSS.escape(p) + '"]');
      if (note) note.textContent = zhuyinNote(view.values[p + ".layout"]);
      return;
    }
    if (k === "jyutping") {
      var on = view.values[p + ".lazy_pairs"] || [];
      var off = view.enabled && view.enabled[p + ".lazy_pairs"] === false;
      document.querySelectorAll('[data-jp-of="' + CSS.escape(p) + '"]').forEach(function (el) {
        el.setAttribute("aria-checked", String(on.indexOf(el.getAttribute("data-jp-pair")) >= 0));
        el.setAttribute("aria-disabled", String(off));
      });
      return;
    }
    if (k === "table") T.update(view, lang, method);
    if (k !== "pinyin" && k !== "shuangpin") return;
    boxFor(p).update(view);
    if (k === "shuangpin") {
      keyboardFor(p + ".shuangpin_scheme").update(view, true);
      schemeBlockFor("shuangpin", p + ".shuangpin_scheme").update(view, true);
      document.querySelector('[data-on="' + CSS.escape(p) + '.aux_direct_sentence"]').hidden = !!view.values[p + ".aux_direct_first"];
    }
    schemeBlockFor("aux", p + ".aux_code_scheme").update(view, !!view.values[p + ".aux_code"]);
    var status = document.querySelector('[data-in-aux-status="' + CSS.escape(p) + '"]');
    var scheme = view.values[p + ".aux_code_scheme"];
    var line = view.auxStatusBy && view.auxStatusBy[scheme];
    if (status) status.textContent = line ? U.msg(line) : "";
  }

  function fuzzy(lang, method) {
    var k = kind(lang, method);
    return k === "pinyin" || k === "shuangpin" ? boxFor(prefixOf(lang, method)) : null;
  }

  // A scheme list's item (as the General page shows them).
  function schemeText(item, kindName) {
    if (item.key) return t(item.key);
    if (item.missing) {
      // What the IME uses meanwhile: Xiaohe for shuangpin, no aux codes.
      return t("scheme.missing_row", item.name || item.v, t(kindName === "shuangpin" ? "general.shuangpin_xiaohe" : "scheme.no_aux"));
    }
    return t("scheme.imported_row", item.name || item.v);
  }

  function options(path, view) {
    if (path.indexOf("methods.") !== 0) return null;
    var table = T.options(path);
    if (table) return table;
    var list = (view.options && view.options[path]) || [];
    if (/\.shuangpin_scheme$/.test(path)) return list.map(function (o) { return { v: o.v, text: schemeText(o, "shuangpin") }; });
    if (/\.aux_code_scheme$/.test(path)) return list.map(function (o) { return { v: o.v, text: schemeText(o, "aux") }; });
    if (/\.aux_(code|gather)_key$/.test(path)) {
      return list.map(function (o) { return { v: o.v, text: label(o.key) + (o.typed ? t("advanced.aux_code_key_layout", o.typed) : "") }; });
    }
    if (/^methods\.zh_hant\.zhuyin\.layout$/.test(path)) {
      return Object.keys(ZHUYIN_LAYOUTS).map(function (id) { return { v: id, text: t(ZHUYIN_LAYOUTS[id]) }; });
    }
    if (/\.aux_code_match$/.test(path)) {
      return [{ v: "last", text: label("advanced.aux_code_match_last") }, { v: "any", text: label("advanced.aux_code_match_any") }];
    }
    return [];
  }

  function onClick(e) {
    var el = e.target.closest("[data-jp-pair]");
    if (el) {
      var path = el.getAttribute("data-jp-of") + ".lazy_pairs";
      var v = window.ZhiyiApp.view();
      if (v.enabled && v.enabled[path] === false) return true;
      var id = el.getAttribute("data-jp-pair");
      var on = (v.values[path] || []).filter(function (x) { return x !== id; });
      if (on.length === (v.values[path] || []).length) on.push(id);
      window.ZhiyiApp.setValue(path, on);
      return true;
    }
    if ((el = e.target.closest("[data-in-link]"))) {
      B.call("about.openLink", { link: el.getAttribute("data-in-link") }).catch(function (err) {
        U.toast((err && err.text) || t("about.open_failed"), "error");
      });
      return true;
    }
    return false;
  }

  function reset() {
    Object.keys(keyboards).forEach(function (k) { keyboards[k].reset(); });
    Object.keys(schemeBlocks).forEach(function (k) { schemeBlocks[k].reset(); });
  }

  // A zhuyin layout's name ("dachen" -> 大千).
  function layoutName(id) { return t(ZHUYIN_LAYOUTS[id] || ZHUYIN_LAYOUTS.dachen); }

  window.ZhiyiInputPanels = { kind: kind, layoutName: layoutName, previewZhuyin: previewZhuyin, html: html, update: update, fuzzy: fuzzy, options: options, schemeText: schemeText, reset: reset,
    onClick: onClick };
})();
