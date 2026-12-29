// The Learning page (INVENTORY §3.8): every control of the Win32 page (editor_learning_panel.cc,
// editor_offline.cc): the two translation lists (gray = not downloaded, the translation plugin's
// languages), the preview, the number keys switch, the language packs (download with progress and
// cancel, sha256 + signature checked in C++, check for updates, remove, offline import). Same config
// keys (learning.*), checked again in C++ (settings/web_api_data_pages.cc, learning_page.h). 2026-12-10
// (dev/settings_models_pages/DESIGN.md 2.2): the translation switch (learning.translator) and what translates
// now, and the built-in translator's card (download, update, remove, device, offline package) moved here from
// the Models page; one "import from file" takes a language pack or a translator package (the package says
// which: learning.importOffline, settings/web_api_models.cc). How a page module is written: the top of ui.js;
// its search entries: search.js.
(function () {
  "use strict";
  var U = window.ZhiyiUI;
  var B = window.ZhiyiBridge;
  var C = window.ZhiyiModelCards;
  var t = U.t, esc = U.esc, label = U.label, row = U.row;
  var App = function () { return window.ZhiyiApp; };

  function langName(code) {
    var s = t("lang." + code);
    return s === "lang." + code ? code : s;
  }
  function failed(e) { U.toast((e && e.text) || t("web.invalid_value"), "error"); }

  // The lists' items from view.options[path] ({v, off, installed, offered, byPlugin, translateOff}).
  function options(path, view) {
    var list = (view.options && view.options[path]) || [];
    // The translator's devices (web_api_models.cc): their own texts.
    if (path === "learning.translator_device") return list.map(function (o) { return { v: o.v, text: o.text }; });
    return list.map(function (o) {
      if (o.off) return { v: "", text: label("learning.off") };
      var text = langName(o.v) + (o.byPlugin ? t("learning.by_plugin") + (o.translateOff ? t("learning.target_translate_off") : "") : o.translateOff ? t("learning.target_translate_off") : !o.offered ? t("learning.not_downloaded") : "");
      return { v: o.v, text: text, disabled: !o.offered };
    });
  }

  var tab = "zh";  // the packs card shows one source language at a time (the Win32 tabs)

  function render(p) {
    var lists = U.card(
      row({ anchor: "chinese-target", title: esc(label("learning.chinese")), desc: esc(t("learning.hint")), ctl: U.sel("learning.chinese_target") }) +
      row({ anchor: "english-target", title: esc(label("learning.english")), ctl: U.sel("learning.english_target") }) +
      '<div class="sub-note lp-target-hint warn-text" id="lp-target-hint" hidden></div>' +
      row({ anchor: "translator-switch", title: esc(t("learning.translator_switch")), desc: esc(t("learning.translator_switch_desc")), ctl: U.sw("learning.translator") }) +
      '<div class="sub-note lp-using" data-anchor="translator-using">' + C.using("translate") + "</div>" +
      row({ anchor: "translator-only", attrs: ' data-on="learning.translator_only"', title: esc(t("learning.translator_only")), desc: esc(t("learning.translator_only_desc")),
        descAttrs: ' id="lp-only-desc"', ctl: U.sw("learning.translator_only") }) +
      '<div class="lp-preview" id="lp-preview" aria-live="polite"></div>' +
      row({ anchor: "digits-translation", attrs: ' data-on="learning.digits_type_translation"', title: esc(t("learning.digits_translation")),
        desc: esc(t("learning.digits_translation_hint")), ctl: U.sw("learning.digits_type_translation") })
    );
    var tabs = '<div class="lp-tabs" role="tablist">' + [["zh", "learning.tab_chinese"], ["en", "learning.tab_english"]].map(function (x) {
      return '<button type="button" class="chip" role="tab" data-lp-tab="' + x[0] + '" aria-selected="false">' + esc(t(x[1])) + "</button>";
    }).join("") + "</div>";
    var packs = U.card(
      row({ anchor: "packs", cls: "lp-bar stack", title: tabs,
        ctl: '<button type="button" class="btn small" data-lp="check-all">' + esc(t("learning.check_all")) + "</button>" +
          '<button type="button" class="btn small" data-lp="offline-link">' + esc(t("offline.link")) + "</button>" +
          '<button type="button" class="btn small" data-lp="offline-import" title="' + esc(t("offline.import_auto")) + '">' + esc(t("offline.import")) + "</button>" }) +
      '<div class="lp-status" id="lp-status" aria-live="polite" hidden></div>' +
      '<div class="lp-packs" id="lp-packs" role="tabpanel"></div>'
    );
    // The built-in translator (the Models page's panel until 2026-12-10).
    var translator = U.card(
      U.block({ anchor: "translator-builtin" }, '<div class="sub"><div class="sub-panel">' + C.head("mt", "mt") +
        '<div class="sub-note" id="mt-provided" hidden></div></div></div>') +
      row({ anchor: "translator-device", attrs: ' data-on="learning.translator_device"', title: esc(label("learning.translator_device")), desc: esc(t("learning.translator_hint")), descAttrs: ' id="mt-hint"', ctl: U.sel("learning.translator_device", "wide") }) +
      U.block({ anchor: "translator-offline", cls: "sub-links" }, C.link(t("offline.link"), "mt-offline-link") +
        '<span class="models-grow"></span>' + U.btn(t("offline.import"), "mt-import", ' title="' + esc(t("offline.import_auto")) + '"'))
    );
    return U.pageHead(p) +
      U.section(t("learning.card_translation"), lists) +
      U.section(t("learning.card_packs"), packs) +
      U.section(t("learning.card_translator_builtin"), translator, t("learning.card_translator_builtin_hint"));
  }

  // ---- the preview: the sample candidates with their glosses, as the candidate window shows them in
  // the chosen layout (style.layout, set on the Skin page): vertical, the gloss on the right of its
  // candidate; horizontal, the candidates side by side, each gloss under its candidate from the left
  // edge of its number, wrapped and never cut (learning.css; ui/src/layout.cc
  // calculate_horizontal_layout, docs/learning-mode.md).
  // As there, a part of speech stays with its word and " · " with the word before it.
  function keepTogether(gloss) {
    return gloss.replace(/ \u00b7 /g, "\u00a0\u00b7 ").replace(/(^|\u00b7 )([a-z]+\.) /g, "$1$2\u00a0");
  }
  function renderPreview(pv, layout) {
    var el = root && root.querySelector("#lp-preview");
    if (!el || !pv) return;
    var on = !!pv.target;
    var html = '<div class="lp-preview-head"><span>' + esc(t("learning.preview")) + "</span>" +
      (on ? '<span class="lp-query">' + esc(pv.query) + "</span>" : "") + "</div>";
    html += '<ol class="lp-cands">' + (pv.items || []).map(function (it, i) {
      return '<li><span class="lp-num">' + (i + 1) + '</span><span class="lp-word">' + esc(it.text) + "</span>" +
        (on && it.gloss ? '<span class="lp-gloss">' + esc(keepTogether(it.gloss)) + "</span>" : "") + "</li>";
    }).join("") + "</ol>";
    if (!on) html += '<div class="lp-preview-off">' + esc(t("learning.preview_off")) + "</div>";
    el.innerHTML = html;
    el.classList.toggle("off", !on);
    el.classList.toggle("horizontal", layout === "horizontal");
  }

  // ---- the packs of one tab
  // Each language in its own writing, gray after its name (the Win32 rows: native_name).
  var NATIVE = { zh: "简体中文", en: "English", ja: "日本語", ko: "한국어", fr: "Français", de: "Deutsch", es: "Español", ru: "Русский" };
  function packRow(p) {
    var a = p.action;
    var detail = p.busy === "downloading" ? "" : p.note ? '<span class="lp-note' + (p.noteGood ? " good" : "") + '">' + esc(U.msg(p.note)) + "</span>" : "";
    var bar = p.busy === "downloading" ? '<div class="progress" role="progressbar" aria-valuemin="0" aria-valuemax="100"><i></i></div>' : "";
    var actionCls = "btn small";  // no blue buttons in the page (a.primary is the Win32 default button)
    var ctl = '<button type="button" class="' + actionCls + '" data-lp="action" data-id="' + esc(p.id) + '"' + (a.enabled ? "" : " disabled") + ">" +
      esc(U.msg(a)) + "</button>" +
      (p.installed ? '<button type="button" class="btn small" data-lp="remove" data-id="' + esc(p.id) + '"' + (p.removable ? "" : " disabled") + ">" +
        esc(t("learning.remove")) + "</button>" : "");
    return '<div class="row lp-pack" data-pack="' + esc(p.id) + '"><div class="row-text"><div class="row-title">' +
      esc(langName(p.source) + " → " + langName(p.target)) +
      (NATIVE[p.target] && NATIVE[p.target] !== langName(p.target) ? '<span class="lp-native" lang="' + esc(p.target) + '">' + esc(NATIVE[p.target]) + "</span>" : "") +
      '</div><div class="row-desc"><span class="lp-state">' + esc(U.msg(p.status)) + "</span>" +
      detail + "</div>" + bar + '</div><div class="row-ctl">' + ctl + "</div></div>";
  }
  var shownPacks = "";
  function renderPacks(view) {
    var el = root && root.querySelector("#lp-packs");
    var l = view.learning;
    if (!el || !l) return;
    var mine = l.packs.filter(function (p) { return p.source === tab; });
    var key = tab + JSON.stringify(mine);
    if (key !== shownPacks) {
      // Only when something changed: the focus stays on its button otherwise.
      var focused = document.activeElement && el.contains(document.activeElement) ? document.activeElement : null;
      var again = focused ? '[data-lp="' + focused.dataset.lp + '"][data-id="' + focused.dataset.id + '"]' : null;
      el.innerHTML = mine.map(packRow).join("");
      shownPacks = key;
      mine.forEach(function (p) { if (p.busy === "downloading") progress(p.id, p.done, p.total); });
      if (again) { var b = el.querySelector(again); if (b && !b.disabled) b.focus(); }
    }
    root.querySelectorAll("[data-lp-tab]").forEach(function (b) {
      var on = b.dataset.lpTab === tab;
      b.classList.toggle("on", on);
      b.setAttribute("aria-selected", String(on));
    });
    var all = root.querySelector('[data-lp="check-all"]');
    if (all) all.disabled = !!l.checkingAll || !l.packs.some(function (p) { return p.installed && p.busy === "none"; });
    var imp = root.querySelector('[data-lp="offline-import"]');
    if (imp) imp.disabled = !!l.importing;
    var status = root.querySelector("#lp-status");
    if (status) {
      status.hidden = !l.importing && !l.checkingAll;
      status.textContent = l.importing ? t("offline.importing") : l.checkingAll ? t("learning.checking") : "";
    }
  }
  function progress(id, done, total, statusMsg) {
    var r = root && root.querySelector('[data-pack="' + id + '"]');
    if (!r) return;
    var track = r.querySelector(".progress"), fill = r.querySelector(".progress > i");
    if (track) {
      var pct = total > 0 ? Math.min(100, 100 * done / total) : null;
      track.classList.toggle("indeterminate", pct === null);
      if (pct !== null) { fill.style.width = pct + "%"; track.setAttribute("aria-valuenow", String(Math.round(pct))); }
    }
    if (statusMsg) { var s = r.querySelector(".lp-state"); if (s) s.textContent = U.msg(statusMsg); }
  }

  var root = null, last = null;
  function update(view) {
    last = view;
    renderPreview(view.learning && view.learning.preview, view.values && view.values["style.layout"]);
    renderPacks(view);
    renderTranslator(view);
  }

  // The translation switch's line, the built-in translator's card, and what the targets need.
  function renderTranslator(view) {
    var m = view.models;
    if (!root || !m) return;
    C.paintUsing(root, m, "translate");
    var p = m.translator || {};
    C.paintHead(root, "mt", p, "mt");
    var provided = root.querySelector("#mt-provided");
    if (provided) { provided.textContent = p.provided ? t("learning.translator_not_used") : ""; provided.hidden = !p.provided; }
    var hint = root.querySelector("#mt-hint");
    if (hint) { hint.textContent = p.hint || t("learning.translator_hint"); hint.classList.toggle("warn-text", !!p.hintWarn); }
    var imp = root.querySelector('[data-act="mt-import"]');
    if (imp) imp.disabled = !p.importEnabled;
    var v = view.values || {};
    // Why learning.translator_only cannot be switched on.
    var only = root.querySelector("#lp-only-desc");
    if (only) only.textContent = t(view.enabled && view.enabled["learning.translator_only"] !== false ? "learning.translator_only_desc"
      : m.rows.translate && m.rows.translate.usable ? "learning.translator_only_needs_on" : "learning.translator_only_needs_model");
    // Translation shows only with a target language, and a target needs its language pack, a plugin that has
    // it, or learning.translator_only.
    var packs = (view.learning && view.learning.packs) || [];
    var target = root.querySelector("#lp-target-hint");
    if (target) {
      var text = !packs.some(function (x) { return x.installed; }) && !(m.rows.translate && m.rows.translate.plugin) && !v["learning.translator_only"] ? t("learning.need_lang_pack")
        : !v["learning.chinese_target"] && !v["learning.english_target"] && v["learning.translator"] ? t("learning.need_target") : "";
      if (target.textContent !== text) target.textContent = text;
      target.hidden = !text;
    }
  }

  // job.progress of a download: its row's bar and text, without a whole view.
  function onProgress(d) {
    if (!last || !d) return;
    var mt = last.models && last.models.translator;
    if (mt && mt.job && mt.job === d.job) {
      C.setBar(root, "#mt-bar", { done: d.done, total: d.total });
      var st = root && root.querySelector("#mt-state");
      if (st && typeof d.text === "string") st.innerHTML = '<span class="dot"></span><span>' + esc(d.text) + "</span>";
      return;
    }
    if (!last.learning) return;
    var p = last.learning.packs.find(function (x) { return x.job === d.job; });
    if (p) progress(p.id, d.done, d.total, d.status);
  }
  // job.done of a pack job: the view follows (config.changed); errors as a toast. The translator's: a
  // download never chooses it (user decision, DESIGN section 8): say where to choose it and switch it on.
  function onDone(d) {
    var mt = last && last.models && last.models.translator;
    if (d && mt && mt.job && mt.job === d.job) {
      if (!d.ok) {
        if (d.error && d.error.code !== "cancelled" && d.error.text) U.toast(d.error.text, "error");
        return;
      }
      var r = d.result || {};
      var on = last.values && last.values["learning.translator"];
      var choice = last.models.rows && last.models.rows.translate;
      if (r.installed && !r.chosen && !(choice && choice.usable)) {  // section 8: only when the choice cannot serve
        U.sheet(t("window.title"), t("models.downloaded_choose") + (on ? "" : t("models.downloaded_switch_on")), [
          { id: "go", text: t("models.go"), primary: true },
          { id: "ok", text: t("button.ok") },
        ]).then(function (id) { if (id === "go") App().goTo("models", "model-translate"); });
      } else if (r.installed && r.chosen && !on) {
        U.toast(t("models.downloaded_switch_on_only"));
      }
      return;
    }
    if (!d || d.ok || !d.error || !d.error.text) return;
    if (!last || !last.learning) return;
    var mine = last.learning.packs.some(function (x) { return x.job === d.job; }) || importJob === d.job;
    if (mine) U.toast(d.error.text, "error");
    if (importJob === d.job) importJob = null;
  }
  var importJob = null;

  function packAction(id) {
    B.call("packs.action", { id: id }).then(function (r) {
      if (r && r.cancel) B.call("job.cancel", { job: r.cancel }).catch(function () {});
    }, failed);
  }
  function removePack(id) {
    var p = last && last.learning.packs.find(function (x) { return x.id === id; });
    if (!p) return;
    var text = t("learning.remove_confirm", langName(p.source) + " → " + langName(p.target));
    var at = text.indexOf("\n");
    U.confirm(at < 0 ? text : text.slice(0, at), at < 0 ? "" : text.slice(at + 1).replace(/^\n+/, ""), { ok: t("learning.remove"), danger: true, focusCancel: true }).then(function (yes) {
      if (yes) B.call("packs.delete", { id: id }).catch(failed);
    });
  }
  // One import for the page (2.2): the package says whether it is a language pack or the translator.
  function importOffline() {
    C.importOffline("learning.importOffline", function (r) {
      if (!r || r.kind !== "glossary" || !r.job) return false;
      trackPackImport(r);
      return true;
    });
  }
  function trackPackImport(r) {
    importJob = r.job;
    var done = function (d) {
      if (!d || d.job !== r.job) return;
      B.off("job.done", done);
      importJob = null;
      if (!d.ok) return;  // onDone shows the error
      var n = d.result.imported, bad = d.result.failed;
      var text = n > 0 ? t("offline.packs_imported", n) : bad > 0 ? "" : t("offline.packs_none");
      if (bad > 0) text += (text ? " " : "") + t("offline.packs_failed", bad);
      U.toast(text, bad > 0 ? "error" : undefined);
    };
    B.on("job.done", done);
  }

  function onClick(e) {
    var tb = e.target.closest("[data-lp-tab]");
    if (tb) { tab = tb.dataset.lpTab; if (last) renderPacks(last); return; }
    var a = e.target.closest("[data-act]");
    if (a && !a.disabled) {
      var job = last && last.models && last.models.translator && last.models.translator.job;
      switch (a.dataset.act) {
        case "change-model": App().goTo("models", "model-translate"); return;
        case "mt-offline-link": if (last && last.models) B.call("app.openUrl", { url: last.models.offlineUrl }).catch(failed); return;
        case "mt-import": importOffline(); return;
        case "mt-download": B.call("translator.download", {}).then(C.showResult).catch(C.failed); return;
        case "mt-check": B.call("translator.check").then(C.showResult).catch(C.failed); return;
        case "mt-cancel": if (job) B.call("job.cancel", { job: job }).catch(function () {}); return;
        case "mt-remove":
          U.confirm(t("window.title"), t("learning.translator_remove_confirm"), { ok: t("learning.remove"), danger: true }).then(function (yes) {
            if (yes) B.call("translator.delete").then(C.showResult).catch(C.failed);
          });
          return;
      }
    }
    var b = e.target.closest("[data-lp]");
    if (!b || b.disabled) return;
    var act = b.dataset.lp;
    if (act === "action") packAction(b.dataset.id);
    else if (act === "remove") removePack(b.dataset.id);
    else if (act === "check-all") B.call("packs.checkAll").catch(failed);
    else if (act === "offline-import") importOffline();
    else if (act === "offline-link" && last) B.call("app.openUrl", { url: last.learning.offlineUrl }).catch(failed);
  }
  // Arrow keys move between the two tabs (role tablist).
  function onKey(e) {
    var tb = e.target.closest && e.target.closest("[data-lp-tab]");
    if (!tb || (e.key !== "ArrowLeft" && e.key !== "ArrowRight")) return;
    tab = tab === "zh" ? "en" : "zh";
    if (last) renderPacks(last);
    var next = root.querySelector('[data-lp-tab="' + tab + '"]');
    if (next) next.focus();
    e.preventDefault();
  }
  function mount(el) {
    root = el;
    shownPacks = "";
    el.addEventListener("click", onClick);
    el.addEventListener("keydown", onKey);
    B.on("job.progress", onProgress);
    B.on("job.done", onDone);
    B.on("app.active", onActive);
    // The translator's state and the cards again (another program may have changed them).
    B.call("models.state").then(function (r) { if (root === el) App().setView(r.view); }).catch(function () {});
  }
  function onActive(d) {
    if (d && d.active) B.call("models.state").then(function (r) { App().setView(r.view); }).catch(function () {});
  }
  function unmount() {
    if (root) { root.removeEventListener("click", onClick); root.removeEventListener("keydown", onKey); }
    B.off("job.progress", onProgress);
    B.off("job.done", onDone);
    B.off("app.active", onActive);
    root = null;
  }

  // Settings search (search.js): one entry per row, `id` = the row's anchor (U.row({anchor})).
  var search = [
    { id: "chinese-target", title: "learning.chinese", desc: "learning.hint", path: "learning.chinese_target", keywords: "学习模式 翻译 外语 释义 预览 translation learning mode preview" },
    { id: "english-target", title: "learning.english", path: "learning.english_target", keywords: "学习模式 翻译 释义 translation" },
    { id: "digits-translation", title: "learning.digits_translation", desc: "learning.digits_translation_hint", path: "learning.digits_type_translation", keywords: "数字键 翻译 上屏 ctrl" },
    { id: "translator-switch", title: "learning.translator_switch", desc: "learning.translator_switch_desc", path: "learning.translator", keywords: "翻译 翻译模型 开关 打开 关闭 释义 translator translation on off" },
    { id: "translator-only", title: "learning.translator_only", desc: "learning.translator_only_desc", path: "learning.translator_only", keywords: "语言包 不用语言包 只用模型 全部翻译 翻译模型 translator only language pack model" },
    { id: "translator-builtin", title: "learning.card_translator_builtin", desc: "learning.card_translator_builtin_hint", options: ["learning.download", "learning.check", "learning.remove"], keywords: "翻译模型 离线翻译 下载 卸载 V5 translator download" },
    { id: "translator-device", title: "learning.translator_device", desc: "learning.translator_hint", path: "learning.translator_device", keywords: "显卡 GPU CPU 设备 翻译 device" },
    { id: "translator-offline", title: "offline.link", options: ["offline.import"], keywords: "离线包 离线 导入 下载 魔搭 翻译模型 offline package import modelscope" },
    { id: "packs", title: "learning.card_packs", options: ["learning.tab_chinese", "learning.tab_english", "learning.check_all", "learning.download", "offline.link", "offline.import"], keywords: "语言包 下载 词典 离线 更新 卸载 glossary language pack download offline update remove" },
  ];

  window.ZhiyiPages.register({ id: "learning", render: render, options: options, update: update, mount: mount, unmount: unmount, search: search });
})();
