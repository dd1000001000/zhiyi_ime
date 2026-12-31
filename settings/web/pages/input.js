// The Languages & input page (issue #62 P9; dev/design/issue62/settings/DESIGN.zh-CN.md v3 and its
// mockup.html): the switch card, the language list with each language's methods (tick = in the switch
// key's cycle, ● = the method in use, drag ⋮⋮ or Alt+↑/↓ to reorder). A row's name or its › arrow
// opens that language's or method's own sub-page (header ‹ + breadcrumb, the panel of input_panels.js);
// ‹, Esc or Alt+← go back to the list where it was scrolled to (owner 2026-12-18). Every rule is in C++
// (settings/input_view_model.h): a tick, a ● or a new order is one config.set of a list or of the
// method in use; the page draws the answer. zhiyi-server's switch keys reach an open window as
// config.changed + input.now (settings/web_api.h input_state_changed): they move the ● in the list and
// never leave an open sub-page.
// Traditional has a package row until its data is installed (view.input.hantReady). Of its built-in methods
// (pinyin, shuangpin, 注音, 粵拼, 五笔 86（繁體）and the built-in tables) those whose files are not
// installed have no row (view.input.hantMissing; impl_shape.md §2.8). A shape-code table (#76) is a
// method row like any other (its panel and the import drawer: input_tables.js); the "Import a table…"
// link under each Chinese language's methods shows when view.input.tableImport is on
// (input_view_model.h kTableImportShown, on since Traditional is, IMPL P20 / impl_shape S11).
// How a page module is written: the top of ui.js; its search entries: search.js.
(function () {
  "use strict";
  var U = window.ZhiyiUI;
  var B = window.ZhiyiBridge;
  var P = window.ZhiyiInputPanels;
  var T = window.ZhiyiInputTables;
  var t = U.t, esc = U.esc, row = U.row;

  function app() { return window.ZhiyiApp; }
  function view() { return app().view(); }
  function values(v) { return (v && v.values) || {}; }

  // ---------------------------------------------------------------- names and lists
  function langName(lang) {
    return t(lang === "en" ? "input.lang_en" : lang === "zh_hant" ? "input.lang_zh_hant" : "input.lang_zh_hans");
  }
  function badge(lang) {
    return t(lang === "en" ? "input.badge_en" : lang === "zh_hant" ? "input.badge_zh_hant" : "input.badge_zh_hans");
  }
  function methodName(lang, m) {
    if (m === "full") return t(lang === "zh_hans" ? "input.m_full" : "input.m_pinyin");
    if (m === "shuangpin") return t("input.m_shuangpin");
    if (m === "wubi") return t(lang === "zh_hant" ? "input.m_wubi_hant" : "input.m_wubi");
    if (m === "zhuyin") return t("input.m_zhuyin");
    if (m === "jyutping") return t("input.m_jyutping");
    if (T.builtinName(m)) return T.builtinName(m);
    if (T.isImported(m)) return values(view())["methods." + lang + "." + m + ".name"] || m.slice("table:".length);
    return t(m === "words" ? "input.m_words" : "input.m_letters");
  }
  function pairName(lang, m) { return m ? t("input.name_pair", langName(lang), methodName(lang, m)) : langName(lang); }

  function langOrder(v) { return values(v)["languages.order"] || ["zh_hans", "en"]; }
  function cycle(v) { return values(v)["languages.cycle"] || ["zh_hans"]; }
  function allMethods(v, lang) { return values(v)["languages." + lang + ".order"] || []; }
  // The method rows shown: not Traditional's built-in methods whose files are not installed.
  function methodOrder(v, lang) {
    var missing = (lang === "zh_hant" && v && v.input && v.input.hantMissing) || [];
    return allMethods(v, lang).filter(function (m) { return missing.indexOf(m) < 0; });
  }
  function ticked(v, lang) { return values(v)["languages." + lang + ".methods"] || []; }
  // The ticked methods that have a row (the last of them cannot be unticked: one not installed types nothing).
  function shownTicked(v, lang) {
    var shown = methodOrder(v, lang);
    return ticked(v, lang).filter(function (m) { return shown.indexOf(m) >= 0; });
  }
  // Where a language keeps its method in use, and that method.
  function currentPath(lang) {
    return lang === "en" ? "english.word_mode" : lang === "zh_hant" ? "languages.zh_hant.input_style" : "engine.input_style";
  }
  function current(v, lang) {
    var value = values(v)[currentPath(lang)];
    return lang === "en" ? (value ? "words" : "letters") : value;
  }
  function now(v) { return (v && v.input && v.input.now) || { language: "zh_hans", method: "full" }; }
  // With per-app memory the settings page knows the default, not which app the user will type in.
  function perApp(v) { return values(v)["languages.memory_scope"] === "app"; }
  function memoryHint(v) {
    if (!perApp(v)) return t("input.memory_global_hint");
    var n = now(v);
    return t("input.memory_app_hint", n.mixed ? t("playground.uni.mixed") : langName(n.language));
  }
  function mixedInUse(v) { return !perApp(v) && now(v).mixed; }
  // 混输 has its own switch. While it is in use none of the ordinary languages is current.
  function inUse(v, lang) { return !perApp(v) && lang === now(v).language && !now(v).mixed; }
  function inCycle(v, lang) { return cycle(v).indexOf(lang) >= 0; }

  // ---------------------------------------------------------------- state
  var sel = null;      // the sub-page open: {lang, method} (method null: the language's own); null: the list
  var listTop = 0;     // where the list was scrolled to when a sub-page opened
  var lastNow = "";    // the "now" last announced
  var drawn = {};      // the HTML each part was last drawn with (it is redrawn only when that changes)
  var auxUserText = "";
  var root = null;
  var sorter = null;

  function validSel(v) {
    if (!sel || langOrder(v).indexOf(sel.lang) < 0) return false;
    return !sel.method || methodOrder(v, sel.lang).indexOf(sel.method) >= 0;
  }
  // The switch keys changed the language or method in use: the list's ● moves (drawn from the values);
  // a screen reader hears it. An open sub-page stays open.
  function follow(v) {
    var n = now(v);
    var key = nowKey();
    if (key === lastNow) return;
    lastNow = key;
    if (perApp(v)) return;
    announce(t("input.now_is", n.mixed ? t("playground.uni.mixed") : pairName(n.language, n.method)));
  }

  function announce(text) {
    var live = document.getElementById("in-live");
    if (!live) return;
    live.textContent = "";
    setTimeout(function () { live.textContent = text; }, 30);
  }

  // ---------------------------------------------------------------- the switch card
  function keyText(v, path) { return window.ZhiyiKeyBoxes.choiceText(values(v)[path]); }
  function chips(v, order) {
    var list = order.filter(function (lang) { return inCycle(v, lang); });
    var chip = function (used, name, text) {
      return '<span class="in-chip' + (used ? " now" : "") + '" title="' + esc(name) + '">' + esc(text) + "</span>";
    };
    list = list.map(function (lang) { return chip(inUse(v, lang), langName(lang), badge(lang)); });
    var html = list.join('<span class="in-arrow" aria-hidden="true">→</span>');
    if (list.length > 1) html += '<span class="in-arrow" aria-hidden="true">→ …</span>';
    return '<span class="in-chips" id="in-chips">' + html + "</span>";
  }
  function switchHtml(v) {
    var n = now(v);
    var hint = function (text) { return '<span class="in-hint">' + esc(text) + "</span>"; };
    return row({ anchor: "switch-lang", title: esc(t("input.switch_lang")),
      desc: cycle(v).length > 1 ? esc(t("input.switch_lang_hint")) : hint(t("input.only_one_lang")),
      ctl: '<span class="in-kbox">' + esc(keyText(v, "shortcuts.ascii_toggle")) + "</span>" + chips(v, langOrder(v)) }) +
      row({ anchor: "switch-method", title: esc(t("input.switch_method")),
        desc: perApp(v) || ticked(v, n.language).length > 1 ? esc(t("input.switch_method_hint")) : hint(t("input.only_one_method", langName(n.language))),
        ctl: '<span class="in-kbox">' + esc(keyText(v, "shortcuts.english_style")) + "</span>" +
          '<button type="button" class="link" data-in-go="keys">' + esc(t("input.go_keys")) + "</button>" }) +
      (values(v)["playground.uni.mixed"] ? mixedRow(v) : "");
  }
  function mixedRow(v) {
    var issue = v.input.mixedKeyIssue || (!v.input.mixedOn ? "input.mixed_unavailable" : "");
    return row({ cls: "in-mixed", title: esc(t("playground.uni.mixed_key")) + (mixedInUse(v) ? tag(t("input.now_using"), true) : ""),
      desc: esc(t(issue || "playground.uni.mixed_key_hint")), descCls: issue ? "warn-text" : "",
      ctl: '<span class="in-kbox">' + esc(keyText(v, "shortcuts.mixed")) + "</span>" +
        '<button type="button" class="link" data-in-go="mixed">' + esc(t("input.go_keys")) + "</button>" });
  }

  // ---------------------------------------------------------------- the list
  var CHECK = U.svg('<path d="M3 8.5 6.5 12 13 4.5"/>', "0 0 16 16");
  function grip(key, name) {
    return '<button type="button" class="in-grip" data-grip="' + esc(key) + '" data-in-key="grip|' + esc(key) + '" aria-label="' +
      esc(t("input.grip_label", name)) + '" title="' + esc(t("input.grip_label", name)) + '"><span aria-hidden="true">⋮⋮</span></button>';
  }
  function checkbox(key, on, name, lastText) {
    return '<button type="button" class="in-cb" role="checkbox" aria-checked="' + on + '" data-in-tick="' + esc(key) + '" data-in-key="tick|' + esc(key) +
      '" aria-label="' + esc(name) + '"' + (lastText ? ' aria-disabled="true" title="' + esc(lastText) + '"' : "") + ">" + CHECK + "</button>";
  }
  // The name and the › at the row's end both open the row's sub-page.
  function pick(lang, m, name) {
    var key = lang + "|" + (m || "");
    return '<button type="button" class="in-pick" data-in-pick="' + esc(key) + '" data-in-key="pick|' + esc(key) +
      '" title="' + esc(t("input.open_settings", name)) + '">' + esc(name) + "</button>";
  }
  function arrow(lang, m, name) {
    var key = lang + "|" + (m || "");
    return '<button type="button" class="in-open" data-in-pick="' + esc(key) + '" data-in-key="open|' + esc(key) +
      '" aria-label="' + esc(t("input.open_settings", name)) + '" title="' + esc(t("input.open_settings", name)) + '"><span aria-hidden="true">›</span></button>';
  }
  function tag(text, isNow) { return '<span class="in-tag' + (isNow ? " now" : "") + '">' + esc(text) + "</span>"; }

  function sideText(v, lang, m) {
    if (m === "full") return t("input.side_full");
    if (m === "wubi" || T.builtinName(m)) return t("tables.side_builtin");
    if (T.isImported(m)) return t("tables.side_imported");
    if (m === "words") return t("input.side_words");
    if (m === "letters") return t("input.side_letters");
    if (m === "zhuyin") return P.layoutName(values(v)["methods." + lang + ".zhuyin.layout"]);
    if (m === "jyutping") return t("input.side_jyutping");
    var path = "methods." + lang + "." + m + ".shuangpin_scheme";
    var items = (v.options && v.options[path]) || [];
    var item = items.find(function (o) { return o.v === values(v)[path]; });
    return item ? P.schemeText(item, "shuangpin") : "";
  }
  function methodRow(v, lang, m) {
    var on = ticked(v, lang).indexOf(m) >= 0;
    var cur = current(v, lang) === m;
    var last = on && shownTicked(v, lang).length === 1;
    var key = lang + "|" + m;
    var dotText = perApp(v) ? t(cur ? "input.memory_default" : "input.memory_make_default") : t(cur ? "input.is_now" : "input.make_now");
    return '<div class="in-mrow' + (on ? "" : " off") + '" data-drow>' +
      grip("M|" + key, methodName(lang, m)) +
      checkbox(key, on, methodName(lang, m), last ? t("input.last_method") : "") +
      '<button type="button" class="in-dot' + (cur ? " cur" : "") + '" data-in-now="' + esc(key) + '" data-in-key="now|' + esc(key) +
        '" aria-pressed="' + cur + '" aria-label="' + esc(methodName(lang, m) + " " + dotText) + '" title="' + esc(dotText) + '"></button>' +
      '<span class="in-mname">' + pick(lang, m, methodName(lang, m)) +
        (cur && perApp(v) ? tag(t("input.memory_default")) :
         cur && inUse(v, lang) && inCycle(v, lang) ? tag(t("input.now_using"), true) : "") + "</span>" +
      '<span class="in-mside">' + esc(sideText(v, lang, m)) + "</span>" + arrow(lang, m, methodName(lang, m)) + "</div>";
  }
  function langSummary(v, lang) {
    if (lang === "en") return t("input.sum_en");
    if (lang === "zh_hans") return t("input.sum_zh_hans");
    var forms = { generic: "input.variant_generic", tw: "input.variant_tw", hk: "input.variant_hk" }[values(v)["languages.zh_hant.variant"]] || "input.variant_generic";
    var punct = { corner: "input.hant_punct_corner", curly: "input.hant_punct_curly" }[values(v)["punctuation.zh_hant.preset"]] || "input.hant_punct_custom";
    return t("input.sum_zh_hant", t(forms), t(punct));
  }
  function langRow(v, lang) {
    var on = inCycle(v, lang);
    var last = on && cycle(v).length === 1;
    var methods = methodOrder(v, lang);
    var pack = v.input && v.input.hantPack;
    var version = lang === "zh_hant" && pack && pack.state === "ready" ?
      tag(t("input.hant_installed", pack.version)) +
      U.btn(t("input.hant_uninstall"), "in-hant-uninstall", installing || pack.busy ? " disabled" : "") : "";
    return '<div class="in-lang' + (on ? " on" : "") + '" data-drow data-lang="' + esc(lang) + '"' +
      (lang === "zh_hant" ? ' data-anchor="hant-pack"' : "") + '>' +
      '<div class="in-lang-head">' + grip("L|" + lang, langName(lang)) +
        checkbox(lang, on, langName(lang), last ? t("input.last_lang") : "") +
        '<div class="in-lang-text"><div class="in-lang-name"><span class="in-badge">' + esc(badge(lang)) + "</span>" +
          pick(lang, null, langName(lang)) + version + (on ? "" : tag(t("input.not_in_cycle"))) + "</div>" +
          '<div class="in-lang-sum">' + esc(langSummary(v, lang)) + "</div></div>" + arrow(lang, null, langName(lang)) + "</div>" +
      '<div class="in-lang-body"><div class="in-mlist">' + methods.map(function (m) { return methodRow(v, lang, m); }).join("") + "</div>" +
        (shownTicked(v, lang).length === 1 ? '<div class="in-mfoot"><span class="in-hint">' + esc(t("input.method_only_one")) + "</span></div>" : "") +
        importLink(v, lang) + "</div></div>";
  }
  // "Import a table…" under a Chinese language's methods (hidden until view.input.tableImport).
  function importShown(v) { return !!(v && v.input && v.input.tableImport); }
  function importLink(v, lang) {
    if (!importShown(v) || lang === "en") return "";
    return '<div class="in-mfoot in-import"' + (lang === "zh_hans" ? ' data-anchor="table-import"' : "") + '><button type="button" class="link" data-in-import="' + esc(lang) + '" data-in-key="import|' + esc(lang) + '">' +
      esc(t("tables.import_link")) + '</button><span class="in-grow">' + esc(t("tables.import_link_hint", langName(lang))) + "</span></div>";
  }
  var installing = "", downloadRow = null;
  function previewZhuyin(button) {
    U.showMenu(button, P.options("methods.zh_hant.zhuyin.layout", view()), null, function (layout) {
      var box = document.getElementById("in-hant-preview");
      if (box) P.previewZhuyin(box, layout);
    });
  }
  function megabytes(bytes) { return Math.ceil(bytes / 1000000); }
  function packSize(pack) { return t("input.hant_size", megabytes(pack.downloadBytes), megabytes(pack.spaceBytes)); }
  function packRow(v) {
    var pack = v.input && v.input.hantPack;
    if (!pack || v.input.hantReady) return "";
    var busy = !!(installing || pack.busy);
    var name = pack.state === "damaged" || pack.state === "incompatible" ? "input.hant_repair" : "input.hant_download";
    var status = { damaged: "input.hant_damaged", incompatible: "input.hant_incompatible",
      missing: "input.hant_missing" }[pack.state] || "input.hant_unavailable";
    var html = '<div class="in-lang in-hant-pack" data-anchor="hant-pack" aria-busy="' + busy + '">' +
      '<div class="in-lang-name"><span class="in-badge">' + esc(badge("zh_hant")) + '</span>' +
      esc(langName("zh_hant")) + tag(t(status)) + '</div>' +
      '<div class="in-lang-sum">' + esc(t("input.hant_contents")) + ' ' +
        '<button type="button" class="link" aria-haspopup="listbox" data-act="in-hant-preview">' +
        esc(t("input.hant_preview")) + '</button></div><div id="in-hant-preview"></div>';
    if (pack.wanted) html += '<div class="in-hint">' + esc(pack.fallback ?
      t("input.hant_fallback", langName(pack.fallback)) : t("input.hant_saved")) + '</div>';
    if (downloadRow) {
      html += '<div id="in-hant-progress"></div>';
    } else if (busy) {
      var source = installing === "file" ? pack.file : installing === "online" ? packSize(pack) : "";
      html += '<div role="status">' + esc(t("input.hant_busy")) + ' ' + esc(source) + '</div>';
    } else if (pack.canInstall) {
      html += '<div class="in-lang-sum">' + esc(packSize(pack)) + ' ' + esc(t("input.hant_shared")) + '</div>' +
        '<div class="in-hant-actions">' + U.btn(t(name), "in-hant-online") + U.btn(t("input.hant_offline"), "in-hant-file") +
        '<button type="button" class="link" data-act="in-hant-url">' + esc(t("input.hant_zip_link")) + '</button></div>';
    } else html += '<div class="in-lang-sum">' + esc(t("input.hant_reinstall")) + '</div>';
    return html + '</div>';
  }
  function listHtml(v) {
    return langOrder(v).map(function (lang) { return langRow(v, lang); }).join("") + packRow(v);
  }
  // The settings the list sets (the self-test's "every setting has a control").
  function listPaths(v) {
    var out = ["languages.order", "languages.cycle", "engine.input_style", "english.word_mode"];
    langOrder(v).forEach(function (lang) { out.push("languages." + lang + ".order", "languages." + lang + ".methods"); });
    if (langOrder(v).indexOf("zh_hant") >= 0) out.push("languages.zh_hant.input_style");
    return out.join(" ");
  }

  // ---------------------------------------------------------------- the sub-page
  // ‹ and the breadcrumb: Languages & input › <language> [› <method>] (the language opens its own page).
  function crumbsHtml() {
    var sep = '<span class="in-crumb-sep" aria-hidden="true">›</span>';
    var html = '<button type="button" class="link in-crumb" data-in-back data-in-key="crumb|list">' + esc(t("nav.input")) + "</button>" + sep;
    if (!sel.method) return html + '<span class="in-crumb" aria-current="page">' + esc(langName(sel.lang)) + "</span>";
    return html + '<button type="button" class="link in-crumb" data-in-pick="' + esc(sel.lang + "|") + '" data-in-key="crumb|lang">' + esc(langName(sel.lang)) + "</button>" +
      sep + '<span class="in-crumb" aria-current="page">' + esc(methodName(sel.lang, sel.method)) + "</span>";
  }
  function panelTitle(v) {
    var isNow = inUse(v, sel.lang) && inCycle(v, sel.lang) && (!sel.method || current(v, sel.lang) === sel.method);
    var title = sel.method ? t("input.panel_title", langName(sel.lang), methodName(sel.lang, sel.method)) : t("input.panel_lang_title", langName(sel.lang));
    return esc(title) + (isNow ? tag(t("input.now_using"), true) : "");
  }
  // What "copy settings from" offers: the pinyin methods for a pinyin method, the tables for a table
  // (input_view_model.h copy_from), of the shown languages, not itself.
  function family(k) { return k === "pinyin" || k === "shuangpin" ? "pinyin" : k; }
  function copySources(v) {
    var out = [];
    var want = family(P.kind(sel.lang, sel.method));
    if (want !== "pinyin" && want !== "table") return out;
    langOrder(v).forEach(function (lang) {
      if (lang === "en") return;
      methodOrder(v, lang).forEach(function (m) {
        if (family(P.kind(lang, m)) === want && !(lang === sel.lang && m === sel.method)) out.push({ lang: lang, method: m });
      });
    });
    return out;
  }
  function panelHtml(v) {
    var k = P.kind(sel.lang, sel.method);
    var body = P.html(sel.lang, sel.method, { lang: langName(sel.lang), method: sel.method ? methodName(sel.lang, sel.method) : "" });
    if (k === "lang" || k === "letters") return body;
    var canCopy = copySources(v).length > 0;
    return body + '<div class="in-pfoot">' +
      (canCopy ? '<button type="button" class="btn small" data-act="in-copy" data-kind="select" aria-haspopup="listbox" aria-expanded="false">' + esc(t("input.copy_from")) + "</button>" : "") +
      U.btn(t("input.reset"), "in-reset") + "</div>";
  }

  // ---------------------------------------------------------------- drawing
  // Puts `html` into the part `id` when it changed; the focus stays on the same control.
  function put(id, html) {
    var el = document.getElementById(id);
    if (!el || drawn[id] === html) return false;
    var active = document.activeElement;
    var key = active && el.contains(active) ? active.getAttribute("data-in-key") : null;
    el.innerHTML = html;
    drawn[id] = html;
    if (key) {
      var again = el.querySelector('[data-in-key="' + CSS.escape(key) + '"]');
      if (again) again.focus({ preventScroll: true });
    }
    return true;
  }
  function fillAuxUser() {
    document.querySelectorAll("#page [data-in-aux-user]").forEach(function (el) { el.textContent = auxUserText; });
  }
  // What the sub-page's rows depend on: the item open and whether "copy from" has a source. The rows
  // themselves follow the values through app.js sync (and the blocks' update), so the panel is drawn
  // again only when this changes: an open list or a name being typed in it stays.
  function panelKey(v) { return sel ? sel.lang + "/" + (sel.method || "") + "/" + copySources(v).length + "/" + (sel.method ? methodName(sel.lang, sel.method) : "") : ""; }
  // Draws what changed; true when the panel's controls are new (app.js must sync them).
  function draw(v) {
    put("in-switch", switchHtml(v));
    put("in-memory-hint", esc(memoryHint(v)));
    put("in-langs-note", esc(t(perApp(v) ? "input.memory_langs_note" : "input.langs_note")));
    var list = document.getElementById("in-langs");
    if (list) list.setAttribute("data-paths", listPaths(v));
    put("in-langs", listHtml(v));
    // Keep the progress and its Cancel binding if the page is redrawn or reopened.
    var target = document.getElementById("in-hant-progress");
    if (target && downloadRow && downloadRow.parentNode !== target) target.appendChild(downloadRow);
    var listEl = document.getElementById("in-list"), subEl = document.getElementById("in-sub");
    if (listEl) listEl.hidden = !!sel;
    if (subEl) subEl.hidden = !sel;
    if (sel) {
      put("in-crumbs", crumbsHtml());
      put("in-panel-title", panelTitle(v));
    }
    if (drawn.panelKey === panelKey(v)) return false;
    drawn.panelKey = panelKey(v);
    drawn["in-panel-card"] = null;
    put("in-panel-card", sel ? panelHtml(v) : "");  // the list alone: no panel rows left in the page
    if (sel) fillAuxUser();
    return !!sel;
  }

  function render(p) {
    var v = view();
    drawn = {};
    sel = null;  // a page opens on its list
    lastNow = nowKey();
    var html = '<div id="in-list">' + U.pageHead(p) +
      U.section(t("input.card_switch"), U.card('<div id="in-switch"></div>' +
        row({ anchor: "language-memory", title: esc(t("input.memory_scope")),
          desc: '<span id="in-memory-hint">' + esc(memoryHint(v)) + '</span> ' +
            '<button type="button" class="link" data-act="in-clear-languages">' + esc(t("input.memory_clear")) + '</button>',
          ctl: U.seg("languages.memory_scope", [["global", "input.memory_global"], ["app", "input.memory_app"]]) }))) +
      U.section(t("input.card_langs"), U.card('<div class="in-langs" id="in-langs" data-anchor="languages"></div>' +
        '<div class="in-note" id="in-langs-note">' + esc(t(perApp(v) ? "input.memory_langs_note" : "input.langs_note")) + "</div>")) + "</div>" +
      '<div id="in-sub" hidden><div class="in-subhead">' +
        '<button type="button" class="in-back" data-in-back data-in-key="back" aria-label="' + esc(t("input.back")) + '" title="' + esc(t("input.back")) + '">' +
          '<span aria-hidden="true">‹</span></button><nav class="in-crumbs" id="in-crumbs" aria-label="' + esc(t("input.crumbs")) + '"></nav></div>' +
        '<section class="section in-panel" id="in-panel"><h1 class="in-panel-title" id="in-panel-title"></h1>' +
        '<div class="card" id="in-panel-card"></div></section></div>' +
      '<div class="in-sr" id="in-live" aria-live="polite"></div>';
    // The list is filled at once (app.js syncs the controls after render).
    var holder = document.createElement("div");
    holder.innerHTML = html;
    var fill = function (id, inner) { var el = holder.querySelector("#" + id); el.innerHTML = inner; drawn[id] = inner; };
    fill("in-switch", switchHtml(v));
    holder.querySelector("#in-langs").setAttribute("data-paths", listPaths(v));
    fill("in-langs", listHtml(v));
    drawn.panelKey = "";
    return holder.innerHTML;
  }

  function update(v) {
    follow(v);
    if (sel && !validSel(v)) sel = null;  // its row is gone (a table deleted, Traditional's files removed)
    var fresh = draw(v);
    if (!sel) return;
    // A table's sub-page just drawn: its source line and words (asked again for each new one).
    if (fresh && P.kind(sel.lang, sel.method) === "table") T.load(sel.lang, sel.method);
    P.update(v, sel.lang, sel.method);
    if (fresh) app().sync();  // the new panel's rows (this update runs again and draws nothing)
  }

  function content() { return document.getElementById("content"); }
  // Opens a language's (method null) or a method's sub-page (a name or › clicked, a search result, the
  // self-test); `focus`: the keyboard lands on ‹.
  function show(lang, method, focus) {
    if (!sel && content()) listTop = content().scrollTop;
    sel = { lang: lang, method: method || null };
    if (!validSel(view())) { sel = null; return; }
    app().sync();
    if (content()) content().scrollTop = 0;
    if (focus) { var b = document.querySelector("#in-sub [data-in-back].in-back"); if (b) b.focus({ preventScroll: true }); }
  }
  // Back to the list, scrolled where it was, the focus on the row's ›.
  function back(focus) {
    if (!sel) return false;
    var key = sel.lang + "|" + (sel.method || "");
    sel = null;
    app().sync();
    if (content()) content().scrollTop = listTop;
    if (focus) { var b = document.querySelector('#in-langs [data-in-key="open|' + CSS.escape(key) + '"]'); if (b) b.focus({ preventScroll: true }); }
    return true;
  }

  // ---------------------------------------------------------------- changes
  function setTick(key) {
    var v = view();
    var a = key.split("|"), lang = a[0], m = a[1];
    if (!m) {
      var c = cycle(v);
      var langs = c.indexOf(lang) >= 0 ? c.filter(function (x) { return x !== lang; })
        : langOrder(v).filter(function (x) { return x === lang || c.indexOf(x) >= 0; });
      if (langs.length) app().setValue("languages.cycle", langs);
      return;
    }
    var on = ticked(v, lang);
    var methods = on.indexOf(m) >= 0 ? on.filter(function (x) { return x !== m; })
      : allMethods(v, lang).filter(function (x) { return x === m || on.indexOf(x) >= 0; });
    var shown = methodOrder(v, lang);
    if (methods.some(function (x) { return shown.indexOf(x) >= 0; })) app().setValue("languages." + lang + ".methods", methods);
  }
  function setNow(key) {
    var a = key.split("|");
    app().setValue(currentPath(a[0]), a[0] === "en" ? a[1] === "words" : a[1]);
  }
  // A row dropped at `to` (or moved by Alt+↑/↓): the new order of its list.
  function gripTarget(grip) {
    var a = grip.getAttribute("data-grip").split("|");
    return a[0] === "L" ? { path: "languages.order", id: a[1], name: langName(a[1]) }
      : { path: "languages." + a[1] + ".order", lang: a[1], id: a[2], name: methodName(a[1], a[2]) };
  }
  function moved(grip, to) {
    var g = gripTarget(grip);
    var all = (values(view())[g.path] || []).slice();
    var list = g.lang ? methodOrder(view(), g.lang) : all.slice();  // the rows shown
    var from = list.indexOf(g.id);
    if (from < 0 || to === from) return;
    list.splice(from, 1);
    list.splice(to, 0, g.id);
    // A method without a row (its files not installed) keeps a place after the shown ones.
    app().setValue(g.path, list.concat(all.filter(function (x) { return list.indexOf(x) < 0; })));
    announce(t("input.moved_to", g.name, to + 1, list.length));
  }
  // While a language is dragged, the switch card's chips show the order it would make.
  function preview(grip, to) {
    var g = gripTarget(grip);
    if (g.path !== "languages.order") return;
    var order = langOrder(view()).slice();
    if (to !== null) {
      order.splice(order.indexOf(g.id), 1);
      order.splice(to, 0, g.id);
    }
    var el = document.getElementById("in-chips");
    if (el) el.outerHTML = chips(view(), order);
    drawn["in-switch"] = null;  // drawn again with the next view
  }

  function copyMenu(button) {
    if (U.menuOpenFor(button)) { U.closeMenu(true); return; }
    var target = { lang: sel.lang, method: sel.method };
    var items = copySources(view()).map(function (s) { return { v: s.lang + "|" + s.method, text: pairName(s.lang, s.method) }; });
    U.showMenu(button, items, null, function (value) {
      var a = value.split("|");
      B.call("input.copyFrom", { lang: target.lang, method: target.method, fromLang: a[0], fromMethod: a[1] }).then(function (r) {
        app().setView(r.view);
        U.toast(t("input.copied", pairName(a[0], a[1])));
      }).catch(function (e) { app().footerError((e && e.text) || t("web.invalid_value")); });
    });
  }
  function resetMethod() {
    var target = { lang: sel.lang, method: sel.method };
    U.confirm(t("input.reset"), t("input.reset_confirm", pairName(target.lang, target.method))).then(function (yes) {
      if (!yes) return;
      B.call("input.reset", target).then(function (r) {
        app().setView(r.view);
        U.toast(t("input.reset_done"));
      }).catch(function (e) { app().footerError((e && e.text) || t("web.invalid_value")); });
    });
  }

  function clearLanguages(button) {
    U.confirm(t("input.memory_clear"), t("input.memory_clear_confirm"), { danger: true, ok: t("input.memory_clear") }).then(function (yes) {
      if (!yes) return;
      button.disabled = true;
      B.call("input.clearAppLanguages", { confirmed: true }).then(function () {
        U.toast(t("input.memory_cleared"));
      }, function () {
        U.toast(t("input.memory_clear_failed"), "error");
      }).finally(function () { button.disabled = false; });
    });
  }

  function uninstallHant() {
    var pack = view().input.hantPack;
    if (installing || !pack || pack.state !== "ready" || pack.busy) return;
    U.confirm(t("input.hant_uninstall_title"), t("input.hant_uninstall_confirm", megabytes(pack.installedBytes)),
      { ok: t("input.hant_uninstall"), danger: true }).then(function (yes) {
      if (!yes || installing) return;
      installing = "uninstall";
      app().setBusy(true, t("input.hant_uninstalling"));
      if (root) app().sync();
      B.call("input.uninstallHant", { confirmed: true }).finally(function () {
        installing = "";
        app().setBusy(false);
      }).then(function (r) {
        app().setView(r.view);
        if (r.code === -2) return;
        if (r.code === 0) return U.toast(t("input.hant_uninstalled"));
        var reason = { 10: "input.hant_reinstall", 11: "input.hant_bad_lock",
          15: "input.hant_other_install", 17: "input.hant_in_use", 18: "input.hant_unfinished_install" };
        U.toast(t(reason[r.code] || "input.hant_uninstall_failed"), "error");
      }, function (e) {
        if (root) app().sync();
        U.toast((e && e.text) || t("input.hant_uninstall_failed"), "error");
      });
    });
  }

  function installHant(source) {
    var pack = view().input.hantPack;
    if (installing || !pack || !pack.canInstall || pack.busy) return;
    var offline = source === "file";
    var detail = offline ? t("input.hant_file_confirm", pack.file) : packSize(pack);
    U.confirm(t("input.hant_pack"), detail + "\n\n" + t("input.hant_shared"),
      { ok: t(offline ? "input.hant_offline" : "input.hant_download"), focusCancel: true }).then(function (yes) {
      if (!yes || installing) return;
      installing = source;
      if (root) app().sync();
      B.call("input.installHant", { source: source, confirmed: true }).then(function (r) {
        if (!r.job) return finish(r);
        var host = document.createElement("div");
        host.innerHTML = U.progressRow({ id: "hant-pack", title: t("input.hant_pack") });
        downloadRow = host.firstElementChild;
        if (root) app().sync();
        U.trackJob(r.job, downloadRow, {
          onProgress: function (d) {
            if (d.installing) downloadRow.querySelector("[data-job-cancel]").hidden = true;
          },
          onDone: function (ok, result) { if (ok) finish(result); else failed(); }
        });
      }, failed);
      function finish(r) {
        installing = "";
        downloadRow = null;
        app().setView(r.view);
        if (r.code === -2) return;
        if (r.code === 0) return U.toast(t(r.view.input.hantPack.wanted ? "input.hant_restored" : "input.hant_enabled_hint"));
        var reason = { 10: "input.hant_reinstall", 11: "input.hant_bad_lock", 12: "input.hant_bad_zip",
          13: "input.hant_network", 14: "input.hant_disk", 15: "input.hant_other_install",
          16: "input.hant_elevation_cancelled" };
        U.toast(t(reason[r.code] || "input.hant_failed"), "error");
      }
      function failed() {
        installing = "";
        downloadRow = null;
        if (root) app().sync();
        U.toast(t("input.hant_failed"), "error");
      }
    });
  }

  // The user's aux-code tables (one file for every pinyin method), read again on each visit.
  function auxUser() {
    B.call("advanced.auxUser").then(function (r) {
      auxUserText = t("advanced.aux_code_user_status", r.chars || 0, r.skipped || 0);
      (r.problems || []).forEach(function (p) {
        var text = t.apply(null, [p.key].concat(p.args));
        auxUserText += " · " + (text.indexOf(p.file) < 0 ? p.file + ": " : "") + text;
      });
      fillAuxUser();
    }).catch(function () {});
  }

  // ---------------------------------------------------------------- events
  // What input_tables.js needs of the page.
  function tableCtx() {
    if (!sel) return { show: show, langName: langName };  // the list: "Import a table…"
    return { lang: sel.lang, method: sel.method, methodName: methodName(sel.lang, sel.method), show: show, langName: langName };
  }
  function onClick(e) {
    var box = sel && P.fuzzy(sel.lang, sel.method);
    if (box) box.onClick(e);
    var el;
    if (e.target.closest("[data-grip]")) return;  // a handle never ticks or opens
    if (window.ZhiyiSchemeBlock.onClick(e)) return;  // a scheme's own block (scheme_block.js)
    if (sel && e.target.closest("#in-panel-card") && P.onClick(e)) return;  // jyutping's lazy pairs, data links
    if (sel && P.kind(sel.lang, sel.method) === "table" && e.target.closest("#in-panel-card") && T.onClick(e, tableCtx())) return;
    if (e.target.closest("[data-in-back]")) {
      back(true);
    } else if ((el = e.target.closest("[data-in-import]"))) {
      T.openImport(el.getAttribute("data-in-import"), tableCtx());
    } else if ((el = e.target.closest("[data-in-tick]"))) {
      if (el.getAttribute("aria-disabled") !== "true") setTick(el.getAttribute("data-in-tick"));
    } else if ((el = e.target.closest("[data-in-now]"))) {
      setNow(el.getAttribute("data-in-now"));
    } else if ((el = e.target.closest("[data-in-pick]"))) {
      var a = el.getAttribute("data-in-pick").split("|");
      show(a[0], a[1], true);
    } else if ((el = e.target.closest("[data-in-go]"))) {
      var page = el.getAttribute("data-in-go");
      if (page === "mixed") app().goTo("playground", "uni-mixed-key");
      else app().goTo(page, page === "keys" ? "switch-ascii" : "");
    } else if ((el = e.target.closest("[data-act]"))) {
      var act = el.getAttribute("data-act");
      if (act === "in-copy") copyMenu(el);
      else if (act === "in-reset") resetMethod();
      else if (act === "in-clear-languages") clearLanguages(el);
      else if (act === "in-hant-uninstall") uninstallHant();
      else if (act === "in-hant-online") installHant("online");
      else if (act === "in-hant-file") installHant("file");
      else if (act === "in-hant-preview") previewZhuyin(el);
      else if (act === "in-hant-url") {
        var pack = view().input.hantPack;
        if (pack && pack.canInstall) B.call("app.openUrl", { url: pack.url }).catch(function () { U.toast(t("web.open_failed"), "error"); });
      }
      else if (act === "in-punct") window.ZhiyiPunct.open(el.getAttribute("data-lang") || "zh_hans");
      else if (act === "in-aux-doc") B.call("app.openUrl", { url: t("advanced.aux_code_user_doc_url") }).catch(function () {});
      else if (act === "in-aux-folder") {
        B.call("advanced.openAuxFolder").then(auxUser, function (err) { U.toast((err && err.text) || t("web.open_failed"), "error"); });
      }
    }
  }
  function onInput(e) { var box = sel && P.fuzzy(sel.lang, sel.method); if (box) box.onInput(e); }
  function onChange(e) {
    if (sel && P.kind(sel.lang, sel.method) === "table" && e.target.closest && e.target.closest("#in-panel-card")) T.onChange(e, tableCtx());
  }
  // The switch keys were pressed (P10): the list's ● moves.
  function nowKey() { var n = now(view()); return n.mixed ? "mixed" : n.language + "/" + n.method; }
  function onNow() { if (root && nowKey() !== lastNow) app().sync(); }
  // Enter on a row's handle opens the row (the name and › are buttons: Enter clicks them).
  function onKey(e) {
    var box = sel && P.fuzzy(sel.lang, sel.method);
    if (box) box.onKey(e);
    var grip = e.key === "Enter" && !e.altKey && !e.ctrlKey && e.target.closest && e.target.closest("[data-grip]");
    if (grip && !e.defaultPrevented) {
      var g = gripTarget(grip);
      show(g.lang || g.id, g.lang ? g.id : null, true);
      e.preventDefault();
    }
  }
  // app.js asks first (after its menus, drawers and sheets): Esc (not in a text box) or Alt+← leave a
  // sub-page.
  function key(e) {
    if (!sel || e.defaultPrevented) return false;
    var typing = e.target.closest && e.target.closest("input, textarea, [contenteditable]");
    if ((e.key === "Escape" && !typing && !e.altKey && !e.ctrlKey && !e.shiftKey) ||
        (e.key === "ArrowLeft" && e.altKey && !e.ctrlKey && !e.shiftKey)) return back(true);
    return false;
  }

  function mount(el) {
    root = el;
    P.reset();
    el.addEventListener("click", onClick);
    el.addEventListener("input", onInput);
    el.addEventListener("change", onChange);
    el.addEventListener("keydown", onKey);
    B.on("input.now", onNow);
    sorter = U.sortable(el, { onMove: moved, onPreview: preview, onCancel: function () { announce(t("input.drag_cancelled")); } });
    auxUser();
  }
  function unmount() {
    if (root) {
      root.removeEventListener("click", onClick);
      root.removeEventListener("input", onInput);
      root.removeEventListener("change", onChange);
      root.removeEventListener("keydown", onKey);
    }
    B.off("input.now", onNow);
    if (sorter) sorter.destroy();
    sorter = null;
    root = null;
    P.reset();
    window.ZhiyiPunct.forget();
  }

  function options(path, v) { return P.options(path, v) || []; }

  // ---------------------------------------------------------------- panels and search places
  // Where each search anchor is: the kind of panel it is in (reveal shows one of that kind), or the
  // page itself ("page": the switch card and the list).
  var PLACES = [
    { anchor: "hant-pack", kind: "page" },
    { anchor: "language-memory", kind: "page" },
    { anchor: "switch-lang", kind: "page" }, { anchor: "switch-method", kind: "page" }, { anchor: "languages", kind: "page" },
    { anchor: "shuangpin-scheme", kind: "shuangpin" },
    { anchor: "fuzzy-enable", kind: "pinyin" }, { anchor: "fuzzy-region", kind: "pinyin" },
    { anchor: "fuzzy-initials", kind: "pinyin" }, { anchor: "fuzzy-finals", kind: "pinyin" },
    { anchor: "aux-code", kind: "pinyin" }, { anchor: "aux-scheme", kind: "pinyin" }, { anchor: "aux-key", kind: "pinyin" },
    { anchor: "aux-match", kind: "pinyin" }, { anchor: "aux-show", kind: "pinyin" }, { anchor: "aux-user", kind: "pinyin" },
    { anchor: "aux-direct", kind: "shuangpin" }, { anchor: "aux-direct-sentence", kind: "shuangpin" }, { anchor: "aux-direct-first", kind: "shuangpin" },
    { anchor: "aux-gather", kind: "shuangpin" },
    { anchor: "tab-key", kind: "pinyin" },
    { anchor: "shift-letter", kind: "pinyin" }, { anchor: "english-candidates", kind: "pinyin" }, { anchor: "english-mixed", kind: "pinyin" }, { anchor: "mixed-space", kind: "pinyin" },
    { anchor: "table-name", kind: "table" }, { anchor: "table-source", kind: "table" }, { anchor: "table-max-len", kind: "table" },
    { anchor: "wubi-sentence", kind: "wubi" },
    { anchor: "wubi-auto-commit", kind: "table" }, { anchor: "wubi-overflow", kind: "table" }, { anchor: "table-before-empty", kind: "table" },
    { anchor: "wubi-empty", kind: "table" }, { anchor: "table-select-keys", kind: "table" }, { anchor: "table-short-first", kind: "table" },
    { anchor: "table-words", kind: "table" }, { anchor: "wubi-code-hint", kind: "table" },
    { anchor: "table-pinyin", kind: "table" }, { anchor: "table-pinyin-key", kind: "table" }, { anchor: "table-make", kind: "table" },
    { anchor: "english-correction", kind: "words" }, { anchor: "auto-space", kind: "words" },
    { anchor: "punctuation", kind: "lang" }, { anchor: "punctuation-en", kind: "lang_en" },
    { anchor: "table-import", kind: "page" },
    { anchor: "hant-variant", kind: "lang_hant" }, { anchor: "punctuation-preset", kind: "lang_hant" },
    { anchor: "hant-tables", kind: "hant_table" },
    { anchor: "zy-layout", kind: "zhuyin" }, { anchor: "zy-mode", kind: "zhuyin" }, { anchor: "zy-tone", kind: "zhuyin" },
    { anchor: "zy-initials", kind: "zhuyin" }, { anchor: "zy-select-from", kind: "zhuyin" }, { anchor: "zy-space", kind: "zhuyin" },
    { anchor: "zy-esc", kind: "zhuyin" }, { anchor: "zy-tab-break", kind: "zhuyin" }, { anchor: "zy-select-keys", kind: "zhuyin" },
    { anchor: "jp-initials", kind: "jyutping" }, { anchor: "jp-tab-key", kind: "jyutping" }, { anchor: "jp-lazy", kind: "jyutping" }, { anchor: "jp-pairs", kind: "jyutping" },
    { anchor: "jp-colloquial", kind: "jyutping" }, { anchor: "jp-data", kind: "jyutping" },
  ];
  // Traditional's built-in tables, the first installed one opened by a search for them.
  var HANT_TABLES = ["table:cangjie5", "table:cangjie3", "table:quick3", "table:array30"];
  // Every panel: "<lang>/" (the language's) and "<lang>/<method>".
  function panels() {
    var v = view(), out = [];
    langOrder(v).forEach(function (lang) {
      out.push(lang + "/");
      methodOrder(v, lang).forEach(function (m) { out.push(lang + "/" + m); });
    });
    return out;
  }
  // Opens a sub-page by its id, or the one a search anchor is in (the one open, or else the one in use,
  // if it is of that kind); the list's own anchors close the sub-page.
  function reveal(x) {
    if (!x) return;
    if (x.indexOf("/") >= 0) {
      var a = x.split("/");
      show(a[0], a[1]);
      return;
    }
    var place = PLACES.find(function (p) { return p.anchor === x; });
    if (!place) return;
    if (place.kind === "page") { back(false); return; }
    var v = view(), n = now(v);
    var cur = sel || { lang: n.language, method: n.method };
    var k = P.kind(cur.lang, cur.method);
    if (k === "lang" && cur.lang === "en") k = "lang_en";  // English's page has its own rows (punctuation-en)
    var fits = k === place.kind || (place.kind === "pinyin" && k === "shuangpin") ||  // a shuangpin page has them too
      (k === "lang" && cur.lang === "zh_hant" && place.kind === "lang_hant") ||  // Traditional's own rows
      (k === "table" && HANT_TABLES.indexOf(cur.method) >= 0 && place.kind === "hant_table");
    if (fits && (sel || methodOrder(v, cur.lang).indexOf(cur.method) >= 0)) {
      if (!sel) show(cur.lang, cur.method);
      return;
    }
    if (place.kind === "pinyin") show("zh_hans", "full");
    else if (place.kind === "lang") show("zh_hans", null);
    else if (place.kind === "lang_en") show("en", null);
    else if (place.kind === "words") show("en", "words");
    else if (place.kind === "table") show("zh_hans", "wubi");
    else if (place.kind === "lang_hant") show("zh_hant", null);
    else if (place.kind === "hant_table") show("zh_hant", HANT_TABLES.filter(function (m) { return methodOrder(v, "zh_hant").indexOf(m) >= 0; })[0] || HANT_TABLES[0]);
    else if (place.kind === "zhuyin" || place.kind === "jyutping") show("zh_hant", place.kind);
    else show("zh_hans", place.kind);
  }

  // Settings search (search.js): one entry per row, `id` = the row's anchor (PLACES above says which
  // panel it is in). A setting every pinyin method has is one entry; it opens the pinyin panel shown,
  // else Simplified full pinyin's.
  var search = [
    { id: "hant-pack", title: "input.hant_pack", desc: "input.hant_contents", options: ["input.hant_download", "input.hant_offline", "input.hant_repair", "input.hant_uninstall"],
      keywords: "繁体中文 繁體中文 注音 粤拼 仓颉 繁体包 下载 离线 导入 修复 卸载 解除安裝 traditional chinese hant pack download install repair uninstall" },
    { id: "language-memory", title: "input.memory_scope", desc: "input.memory_hint", path: "languages.memory_scope",
      options: ["input.memory_global", "input.memory_app", "input.memory_clear"], keywords: "软件 应用 程序 中英文 标点 形码 全半角 输入方式 模式 状态 记忆 独立 全局 軟體 應用 程式 記憶 app program input state language memory scope" },
    { id: "languages", title: "input.card_langs", desc: "input.langs_note", path: "languages.cycle", keywords: "语言 輪換 轮换 勾选 顺序 拖动 简体 English language order tick drag" },
    { id: "switch-lang", title: "input.switch_lang", desc: "input.switch_lang_hint", path: "shortcuts.ascii_toggle", keywords: "中英切换 切换语言 shift language switch" },
    { id: "switch-method", title: "input.switch_method", desc: "input.switch_method_hint", path: "shortcuts.english_style", keywords: "输入方式切换 全拼 双拼 五笔 ctrl space method switch" },
    { id: "shuangpin-scheme", title: "general.shuangpin_scheme", path: "methods.zh_hans.shuangpin.shuangpin_scheme",
      options: ["general.shuangpin_microsoft", "general.shuangpin_xiaohe", "general.shuangpin_ziranma", "general.shuangpin_sogou", "general.shuangpin_abc", "general.shuangpin_shoudao", "scheme.import", "input.scheme_all"],
      keywords: "双拼 方案 导入 管理 键盘 键位 键位图 double pinyin scheme layout keyboard key map" },
    { id: "fuzzy-enable", title: "fuzzy.enable", desc: "fuzzy.hint", path: "methods.zh_hans.full.fuzzy_pinyin", keywords: "模糊 模糊音 前后鼻音 平翘舌 fuzzy" },
    { id: "fuzzy-region", title: "fuzzy.region", path: "methods.zh_hans.full.fuzzy_groups", keywords: "模糊音 川渝 两湖 江浙沪 闽台 广东 地区 口音 保存 方案 region preset save" },
    { id: "fuzzy-initials", title: "fuzzy.initials", path: "methods.zh_hans.full.fuzzy_groups", keywords: "模糊音 z=zh c=ch s=sh n=l l=r f=h 平舌 翘舌" },
    { id: "fuzzy-finals", title: "fuzzy.finals", path: "methods.zh_hans.full.fuzzy_groups", keywords: "模糊音 an=ang en=eng in=ing wang=huang 前鼻音 后鼻音" },
    { id: "aux-code", title: "advanced.aux_code", desc: "advanced.aux_code_hint", path: "methods.zh_hans.full.aux_code", keywords: "辅助码 形码 选字 aux code shape code auxiliary code" },
    { id: "aux-scheme", title: "advanced.aux_code_scheme", path: "methods.zh_hans.full.aux_code_scheme",
      options: ["advanced.aux_code_scheme_components", "advanced.aux_code_scheme_wubi", "advanced.aux_code_scheme_strokes", "advanced.aux_code_scheme_user"],
      keywords: "辅助码方案 部件 笔画 五笔 aux scheme auxiliary code" },
    { id: "aux-key", title: "advanced.aux_code_key", path: "methods.zh_hans.full.aux_code_key", options: ["advanced.aux_code_key_backtick", "advanced.aux_code_key_slash"], keywords: "辅助码 引导键 反引号 斜杠 aux key auxiliary code" },
    { id: "aux-match", title: "advanced.aux_code_match", path: "methods.zh_hans.full.aux_code_match", options: ["advanced.aux_code_match_last", "advanced.aux_code_match_any"], keywords: "辅助码 aux match auxiliary code" },
    { id: "aux-show", title: "advanced.aux_code_show", path: "methods.zh_hans.full.aux_code_show", keywords: "辅助码 显示编码 aux show auxiliary code" },
    { id: "aux-direct", title: "input.aux_direct", desc: "input.aux_direct_hint", path: "methods.zh_hans.shuangpin.aux_direct",
      keywords: "辅助码 直接辅助码 双拼 万象 direct aux code shuangpin" },
    { id: "aux-direct-first", title: "input.aux_direct_first", desc: "input.aux_direct_first_hint", path: "methods.zh_hans.shuangpin.aux_direct_first",
      keywords: "辅助码 直接辅助码 带辅码 首选 排第一 双拼 万象 direct aux code first shuangpin" },
    { id: "aux-direct-sentence", title: "input.aux_direct_sentence", desc: "input.aux_direct_sentence_hint", path: "methods.zh_hans.shuangpin.aux_direct_sentence",
      keywords: "辅助码 直接辅助码 句中 句子 整句 双拼 万象 direct aux code sentence shuangpin" },
    { id: "aux-gather", title: "input.aux_gather_key", desc: "input.aux_gather_key_hint", path: "methods.zh_hans.shuangpin.aux_gather_key",
      options: ["advanced.aux_code_key_backtick", "advanced.aux_code_key_slash", "advanced.aux_code_key_comma"], keywords: "辅助码 聚拢键 斜杠 反引号 逗号 双拼 gather key aux code" },
    { id: "aux-user", title: "advanced.aux_code_user", options: ["advanced.aux_code_user_open"], keywords: "辅助码 我的码表 码表 aux_user.tsv auxiliary code" },
    { id: "tab-key", title: "input.tab_key", desc: "input.tab_key_hint", path: "methods.zh_hans.full.tab_key",
      options: ["input.tab_key_cycle", "input.tab_key_lock"], keywords: "tab 锁定 鎖定 切换候选 切換候選 lock cycle candidates" },
    { id: "shift-letter", title: "input.shift_letter", desc: "input.shift_letter_hint", path: "methods.zh_hans.full.shift_letter",
      options: ["input.shift_letter_english", "input.shift_letter_capital"], keywords: "shift 大写 大写字母 英文 capital letter uppercase" },
    { id: "english-candidates", title: "input.english_candidates", desc: "input.english_candidates_hint", path: "methods.zh_hans.full.mixed_in_chinese", keywords: "中英混输 英文单词 english word candidates" },
    { id: "english-mixed", title: "general.english_mixed", desc: "general.english_mixed_hint", path: "methods.zh_hans.full.mixed_in_sentence", keywords: "中英混输 混合 整句 mixed english chinese" },
    { id: "mixed-space", title: "input.mixed_space", desc: "input.mixed_space_hint", path: "methods.zh_hans.full.mixed_space", keywords: "空格 中英 space between" },
    { id: "table-name", title: "tables.name", path: "methods.zh_hans.wubi.name", keywords: "码表 名字 改名 形码 table name rename" },
    { id: "table-source", title: "tables.source_file", options: ["tables.reimport", "tables.export", "tables.delete"], keywords: "码表 导入 重新导入 导出 删除 形码 table import export delete" },
    { id: "table-max-len", title: "tables.max_code_len", path: "methods.zh_hans.wubi.max_code_len", keywords: "码表 码长 最长码长 形码 code length" },
    { id: "wubi-sentence", title: "tables.sentence_input", desc: "tables.sentence_input_hint", path: "methods.zh_hans.wubi.sentence_input", keywords: "五笔 五筆 整句 连打 連打 四码 四碼 wubi sentence" },
    { id: "wubi-auto-commit", title: "tables.auto_commit", desc: "tables.auto_commit_hint", path: "methods.zh_hans.wubi.auto_commit_unique", keywords: "五笔 码表 上屏 唯一 wubi commit" },
    { id: "wubi-overflow", title: "tables.overflow", desc: "tables.overflow_hint", path: "methods.zh_hans.wubi.commit_on_overflow", keywords: "五笔 码表 顶屏 第五码 wubi fifth key" },
    { id: "table-before-empty", title: "tables.before_empty", desc: "tables.before_empty_hint", path: "methods.zh_hans.wubi.commit_before_empty_code", keywords: "码表 顶屏 顶功 空码 虎码 小鹤音形 形码 commit before empty code" },
    { id: "wubi-empty", title: "tables.empty_code", desc: "tables.empty_code_hint", path: "methods.zh_hans.wubi.empty_code", options: ["tables.empty_clear", "tables.empty_hint", "tables.empty_keep"], keywords: "五笔 码表 空码 wubi empty code" },
    { id: "table-select-keys", title: "tables.select_keys", desc: "tables.select_keys_hint", path: "methods.zh_hans.wubi.select_keys", options: ["tables.keys_digits", "tables.keys_space_digits", "tables.keys_custom"], keywords: "选字键 码表 五笔 数字 自定义 select keys" },
    { id: "table-short-first", title: "tables.short_first", path: "methods.zh_hans.wubi.short_code_first", keywords: "简码 码表 五笔 short code" },
    { id: "table-words", title: "tables.words", desc: "tables.words_hint", path: "methods.zh_hans.wubi.words", options: ["tables.words_words", "tables.words_chars"], keywords: "出词 单字 码表 五笔 words characters" },
    { id: "wubi-code-hint", title: "tables.code_hint", desc: "tables.code_hint_hint", path: "methods.zh_hans.wubi.code_hint", keywords: "五笔 码表 编码提示 剩余编码 wubi code hint" },
    { id: "table-pinyin", title: "tables.pinyin_lookup", desc: "tables.pinyin_lookup_hint", path: "methods.zh_hans.wubi.pinyin_lookup", keywords: "临时拼音 反查 码表 五笔 pinyin lookup" },
    { id: "table-pinyin-key", title: "tables.pinyin_key", desc: "tables.pinyin_key_hint", path: "methods.zh_hans.wubi.pinyin_lookup_key", keywords: "引导键 临时拼音 反引号 码表 lead key" },
    { id: "table-make", title: "tables.make_auto", options: ["tables.my_words", "tables.add_word"], keywords: "造词 自动造词 添加词 我造的词 码表 五笔 make words" },
    { id: "english-correction", title: "general.english_correction", desc: "general.english_correction_hint", path: "methods.en.words.correction", keywords: "拼写 纠错 spelling spell check" },
    { id: "auto-space", title: "general.auto_space", desc: "input.auto_space_hint", path: "methods.en.words.auto_space", keywords: "空格 英文 space" },
    { id: "punctuation", title: "input.punct", desc: "input.punct_zh_hans_hint", path: "punctuation.keys", options: ["punct.edit", "punct.copy_from", "punct.reset_all"],
      keywords: "标点 符号 中文标点 全角 半角 自定义标点 繁体标点 繁體標點 复制 複製 punctuation copy" },
    { id: "punctuation-en", title: "input.punct", desc: "input.punct_en_hint", path: "punctuation.en.keys", options: ["punct.edit", "punct.copy_from"], keywords: "英文标点 English 标点 符号 全角 半角 自定义标点 复制 複製 punctuation copy" },
    { id: "table-import", title: "tables.import_link", keywords: "导入码表 導入碼表 码表 碼表 形码 自定义码表 import table shape code" },
    // Traditional's rows (`need`: shown only while Traditional and that method are installed, search.js).
    { id: "hant-variant", need: "", title: "input.variant", desc: "input.variant_hint", path: "languages.zh_hant.variant",
      options: ["input.variant_generic", "input.variant_tw", "input.variant_hk"], keywords: "繁体 繁體 字形 字形标准 台湾 台灣 香港 traditional glyph variant taiwan hong kong" },
    { id: "punctuation-preset", need: "", title: "input.hant_punct_preset", desc: "input.hant_punct_preset_hint", path: "punctuation.zh_hant.preset",
      keywords: "繁体 繁體 标点 標點 引号 引號 直角引号 「」 弯引号 traditional quotes" },
    { id: "hant-tables", need: "", title: "input.m_cangjie5", options: ["input.m_cangjie3", "input.m_quick3", "input.m_array30"],
      keywords: "仓颉 倉頡 速成 简易 簡易 行列 内置码表 內建碼表 繁体 繁體 cangjie quick array30 built-in table" },
    { id: "zy-layout", need: "zhuyin", title: "zhuyin.layout", path: "methods.zh_hant.zhuyin.layout",
      options: ["zhuyin.layout_dachen", "zhuyin.layout_eten", "zhuyin.layout_eten26", "zhuyin.layout_hsu", "zhuyin.layout_ibm", "zhuyin.layout_pinyin"],
      keywords: "注音 键盘 鍵盤 ㄅㄆㄇ 大千 倚天 许氏 許氏 zhuyin bopomofo keyboard layout" },
    { id: "zy-mode", need: "zhuyin", title: "zhuyin.mode", desc: "zhuyin.mode_hint", path: "methods.zh_hant.zhuyin.mode",
      options: ["zhuyin.mode_sentence", "zhuyin.mode_char"], keywords: "注音 整句 逐字 组字 組字 zhuyin bopomofo sentence" },
    { id: "zy-tone", need: "zhuyin", title: "zhuyin.tone", desc: "zhuyin.tone_hint", path: "methods.zh_hant.zhuyin.tone",
      options: ["zhuyin.tone_optional", "zhuyin.tone_required"], keywords: "注音 声调 聲調 ˊˇˋ˙ zhuyin bopomofo tone" },
    { id: "zy-initials", need: "zhuyin", title: "zhuyin.initials_only", desc: "zhuyin.initials_only_hint", path: "methods.zh_hant.zhuyin.initials_only",
      keywords: "注音 声母 聲母 简拼 簡拼 zhuyin bopomofo initials" },
    { id: "zy-select-from", need: "zhuyin", title: "zhuyin.select_from", desc: "zhuyin.select_from_hint", path: "methods.zh_hant.zhuyin.select_from",
      options: ["zhuyin.select_before", "zhuyin.select_after"], keywords: "注音 选字 選字 光标 游標 zhuyin bopomofo cursor" },
    { id: "zy-space", need: "zhuyin", title: "zhuyin.space", desc: "zhuyin.space_hint", path: "methods.zh_hant.zhuyin.space",
      options: ["zhuyin.space_select", "zhuyin.space_commit"], keywords: "注音 空格 上屏 zhuyin bopomofo space" },
    { id: "zy-esc", need: "zhuyin", title: "zhuyin.esc", desc: "zhuyin.esc_hint", path: "methods.zh_hant.zhuyin.esc",
      options: ["zhuyin.esc_clear", "zhuyin.esc_close"], keywords: "注音 Esc 清空 zhuyin bopomofo escape" },
    { id: "zy-tab-break", need: "zhuyin", title: "zhuyin.tab_break", desc: "zhuyin.tab_break_hint", path: "methods.zh_hant.zhuyin.tab_break",
      keywords: "注音 断词 斷詞 tab zhuyin bopomofo" },
    { id: "zy-select-keys", need: "zhuyin", title: "zhuyin.select_keys", desc: "zhuyin.select_keys_hint", keywords: "注音 选字键 選字鍵 数字 數字 1-9 zhuyin bopomofo select keys" },
    { id: "jp-initials", need: "jyutping", title: "jyutping.initials_only", desc: "jyutping.initials_only_hint", path: "methods.zh_hant.jyutping.initials_only",
      keywords: "粤拼 粵拼 粤语 粵語 广东话 廣東話 声母 聲母 简拼 簡拼 jyutping cantonese initials" },
    { id: "jp-tab-key", need: "jyutping", title: "input.tab_key", desc: "input.tab_key_hint", path: "methods.zh_hant.jyutping.tab_key",
      options: ["input.tab_key_cycle", "input.tab_key_lock"], keywords: "粤拼 粵拼 粤语 粵語 jyutping cantonese tab 锁定 鎖定 切换候选 切換候選 lock cycle candidates" },
    { id: "jp-lazy", need: "jyutping", title: "jyutping.lazy", desc: "jyutping.lazy_hint", path: "methods.zh_hant.jyutping.lazy",
      keywords: "粤拼 粵拼 粤语 粵語 懒音 懶音 容错 容錯 模糊 jyutping cantonese lazy fuzzy" },
    { id: "jp-pairs", need: "jyutping", title: "jyutping.pairs", path: "methods.zh_hant.jyutping.lazy_pairs",
      options: ["jyutping.pair_n_l", "jyutping.pair_ng_zero", "jyutping.pair_gw_g", "jyutping.pair_kw_k", "jyutping.pair_ng_n", "jyutping.pair_k_t", "jyutping.pair_ng_m"],
      keywords: "粤拼 粵拼 懒音 懶音 n=l ng gw kw jyutping cantonese lazy pairs" },
    { id: "jp-colloquial", need: "jyutping", title: "jyutping.colloquial_first", desc: "jyutping.colloquial_first_hint", path: "methods.zh_hant.jyutping.colloquial_first",
      keywords: "粤拼 粵拼 粤语 粵語 口语 口語 佢 哋 jyutping cantonese colloquial" },
    { id: "jp-data", need: "jyutping", title: "input.group_data", keywords: "粤拼 粵拼 词库 詞庫 数据来源 資料來源 rime-cantonese words.hk jyutping data source" },
  ];

  window.ZhiyiPages.register({ id: "input", render: render, options: options, update: update, mount: mount, unmount: unmount,
    panels: panels, reveal: reveal, key: key, home: function () { back(false); }, isOpen: function () { return sel ? sel.lang + "/" + (sel.method || "") : ""; }, search: search });
})();
