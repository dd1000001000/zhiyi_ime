// The shape-code tables on the Languages & input page (issue #76; dev/design/issue62/settings/
// SHAPE_DESIGN.zh-CN.md §2-§7, DESIGN.zh-CN.md §3.4.3, §3.5, §3.8): a table method's panel (Wubi 86
// and the imported "table:<id>" ones), the import drawer, and the 造词 list. The 12 options are
// plain rows on methods.<lang>.<method>.* (saved with Apply, input_view_model.h); what changes files
// (import, reimport, rename, delete, the table's own words) goes through the tables.* messages of
// settings/web_api_tables.cc and is written at once.
//
//   ZhiyiInputTables.isTable(method)              "wubi" or "table:<id>"
//   ZhiyiInputTables.isImported(method)           an imported "table:<id>" (not a built-in one)
//   ZhiyiInputTables.builtinName(method)          a built-in "table:<id>"'s name ("" for any other)
//   ZhiyiInputTables.html(lang, method, names)    the panel's rows (names {lang, method}: shown names)
//   ZhiyiInputTables.update(view, lang, method)   after each view: the text boxes' values
//   ZhiyiInputTables.load(lang, method)           a panel just drawn: its source line and words
//   ZhiyiInputTables.options(path) -> items of max_code_len / select_keys, or null
//   ZhiyiInputTables.onClick(e, ctx) / onChange(e, ctx)  the panel's own controls; ctx {lang, method,
//       show(lang, method), langName(lang)}
//   ZhiyiInputTables.openImport(lang, ctx)        the import drawer (DESIGN §3.5)
//   ZhiyiInputTables.previewHtml(preview, lang)   the drawer's step 2 (the self-test draws one)
(function () {
  "use strict";
  var U = window.ZhiyiUI;
  var B = window.ZhiyiBridge;
  var t = U.t, esc = U.esc, row = U.row;

  // Text keys made from a code (settings_web's key scan reads only literal t("…") keys; these are
  // listed in ui.*.json: tables.err_*, tables.format_*, tables.bad_*, tables.warn_*).
  function coded(kind, code, count) { return t("tables." + kind + "_" + code, count); }

  function app() { return window.ZhiyiApp; }
  // Traditional's built-in tables (impl_shape.md §2.8; engine input_methods.cc kBuiltinTableIds) and
  // the keys of their names (as the IME's menu names them, shared/include/cxxime/ime_menu.h).
  var BUILTIN = { "table:cangjie5": "input.m_cangjie5", "table:cangjie3": "input.m_cangjie3",
    "table:quick3": "input.m_quick3", "table:array30": "input.m_array30" };
  function isBuiltin(method) { return Object.prototype.hasOwnProperty.call(BUILTIN, method || ""); }
  function isTable(method) { return method === "wubi" || /^table:/.test(method || ""); }
  function isImported(method) { return /^table:/.test(method || "") && !isBuiltin(method); }
  function builtinName(method) { return isBuiltin(method) ? t(BUILTIN[method]) : ""; }
  function idOf(method) { return String(method).slice("table:".length); }
  function prefixOf(lang, method) { return "methods." + lang + "." + method; }
  function group(key) { return '<div class="in-group">' + esc(t(key)) + "</div>"; }
  function errorText(e) { return (e && e.text) || t("web.invalid_value"); }
  function tag(text) { return '<span class="in-tag now">' + esc(text) + "</span>"; }
  function textBox(attr, value, max, label, placeholder) {
    return '<input type="text" class="text-input in-tbox" ' + attr + ' maxlength="' + max + '" spellcheck="false" autocomplete="off" aria-label="' +
      esc(label) + '" value="' + esc(value || "") + '"' + (placeholder ? ' placeholder="' + esc(placeholder) + '"' : "") + ">";
  }
  // The select keys of "digits", today's Wubi (user 2026-12-18: the default, shown in full).
  var DIGIT_KEYS = "1234567890";

  // ---------------------------------------------------------------- the panel
  function html(lang, method, names) {
    var p = prefixOf(lang, method);
    var key = lang + "|" + method;
    var imported = isImported(method);
    var v = app().view().values || {};
    var h = group("tables.group_table");
    // The name: an imported table's own (tables.rename, written at once); a built-in table's is fixed.
    h += row({ anchor: "table-name", title: esc(t("tables.name")), attrs: ' data-paths="' + esc(p + ".name") + '"',
      desc: esc(t(imported ? "tables.name_hint" : "tables.name_builtin")),
      ctl: imported ? textBox('data-in-tname="' + esc(key) + '"', v[p + ".name"], 64, t("tables.name")) : '<span class="in-tag">' + esc(names.method) + "</span>" });
    h += row({ anchor: isBuiltin(method) ? "hant-tables" : "", title: esc(t("tables.used_for")), desc: esc(t(imported ? "tables.used_for_hint" : "tables.used_for_builtin")), ctl: tag(names.lang) });
    h += row({ anchor: "table-source", title: esc(t(imported ? "tables.source_file" : "tables.source_builtin")),
      desc: '<span data-in-tinfo="' + esc(key) + '">…</span>', descCls: "status-line",
      ctl: (imported ? U.btn(t("tables.reimport"), "in-treimport") : "") +
        '<button type="button" class="btn small" data-act="in-texport" aria-haspopup="listbox" aria-expanded="false">' + esc(t("tables.export")) + "</button>" +
        (imported ? '<button type="button" class="btn small danger" data-act="in-tdelete">' + esc(t("tables.delete")) + "</button>" : "") });

    h += group("tables.group_length");
    if (lang === "zh_hans" && method === "wubi") {
      h += row({ anchor: "wubi-sentence", title: esc(t("tables.sentence_input")), desc: esc(t("tables.sentence_input_hint")),
        descCls: "in-long", ctl: U.sw(p + ".sentence_input") });
    }
    h += row({ anchor: "table-max-len", title: esc(t("tables.max_code_len")), desc: esc(t(method === "wubi" ? "tables.max_code_len_wubi" : "tables.max_code_len_hint")),
        ctl: U.sel(p + ".max_code_len") }) +
      row({ anchor: "wubi-auto-commit", title: esc(t("tables.auto_commit")), desc: esc(t("tables.auto_commit_hint")), ctl: U.sw(p + ".auto_commit_unique") }) +
      row({ anchor: "wubi-overflow", title: esc(t("tables.overflow")), desc: esc(t("tables.overflow_hint")), ctl: U.sw(p + ".commit_on_overflow") }) +
      row({ anchor: "table-before-empty", title: esc(t("tables.before_empty")), desc: esc(t("tables.before_empty_hint")), ctl: U.sw(p + ".commit_before_empty_code") }) +
      row({ anchor: "wubi-empty", title: esc(t("tables.empty_code")), desc: esc(t("tables.empty_code_hint")), descCls: "in-long",
        ctl: U.seg(p + ".empty_code", [["clear", "tables.empty_clear"], ["hint", "tables.empty_hint"], ["keep", "tables.empty_keep"]]) });

    h += group("tables.group_candidates") +
      row({ anchor: "table-select-keys", title: esc(t("tables.select_keys")), desc: esc(t("tables.select_keys_hint")), ctl: U.sel(p + ".select_keys", "wide") }) +
      row({ cls: "child", title: esc(t("tables.select_keys_custom")), desc: esc(t("tables.select_keys_custom_hint")),
        attrs: ' data-paths="' + esc(p + ".select_keys_custom") + '"',
        ctl: textBox('data-in-tkeys="' + esc(key) + '"', v[p + ".select_keys_custom"], 10, t("tables.select_keys_custom"), DIGIT_KEYS) }) +
      row({ anchor: "table-short-first", title: esc(t("tables.short_first")), desc: esc(t(method === "wubi" ? "tables.short_first_wubi" : "tables.short_first_hint")), ctl: U.sw(p + ".short_code_first") }) +
      row({ anchor: "table-words", title: esc(t("tables.words")), desc: esc(t("tables.words_hint")),
        ctl: U.seg(p + ".words", [["words", "tables.words_words"], ["chars", "tables.words_chars"]]) }) +
      row({ anchor: "wubi-code-hint", title: esc(t("tables.code_hint")), desc: esc(t("tables.code_hint_hint")), ctl: U.sw(p + ".code_hint") });

    h += group("tables.group_pinyin") +
      row({ anchor: "table-pinyin", title: esc(t("tables.pinyin_lookup")), desc: esc(t("tables.pinyin_lookup_hint")), ctl: U.sw(p + ".pinyin_lookup") }) +
      row({ anchor: "table-pinyin-key", cls: "child", attrs: ' data-on="' + esc(p + ".pinyin_lookup_key") + '"', title: esc(t("tables.pinyin_key")),
        desc: esc(t("tables.pinyin_key_hint")),
        ctl: textBox('data-in-tlead="' + esc(key) + '"', v[p + ".pinyin_lookup_key"], 1, t("tables.pinyin_key")) });

    // 造词 (SHAPE_DESIGN §5): the rule, the table's own words, "添加词…".
    h += group("tables.group_make") +
      row({ anchor: "table-make", title: esc(t("tables.make_auto")), desc: '<span data-in-trule="' + esc(key) + '">' + esc(t("tables.make_auto_hint")) + "</span>" }) +
      row({ title: esc(t("tables.my_words")), desc: '<span data-in-tcount="' + esc(key) + '"></span>', descCls: "status-line",
        ctl: U.btn(t("tables.add_word"), "in-tadd") }) +
      '<div class="in-twords" data-in-twords="' + esc(key) + '"></div>';
    return h;
  }

  // The text boxes follow the values (not while typed in).
  function update(view, lang, method) {
    if (!isTable(method)) return;
    var p = prefixOf(lang, method);
    var values = view.values || {};
    var fill = function (attr, path) {
      var el = document.querySelector("#in-panel-card [" + attr + "]");
      if (!el || el === document.activeElement) return;
      el.value = values[path] || "";
      var off = view.enabled && view.enabled[path] === false;
      el.disabled = !!off;
    };
    fill("data-in-tname", p + ".name");
    fill("data-in-tkeys", p + ".select_keys_custom");
    fill("data-in-tlead", p + ".pinyin_lookup_key");
  }

  function options(path) {
    if (/\.max_code_len$/.test(path)) return [2, 3, 4, 5, 6].map(function (n) { return { v: n, text: String(n) }; });
    if (/\.select_keys$/.test(path)) {
      return [{ v: "digits", text: t("tables.keys_digits") }, { v: "space_digits", text: t("tables.keys_space_digits") },
        { v: "custom", text: t("tables.keys_custom") }];
    }
    return null;
  }

  // ---------------------------------------------------------------- source line and words
  var shownKey = "";  // the panel the answers are for ("<lang>|<method>")
  function inPanel(attr, key) { return document.querySelector("#in-panel-card [" + attr + '="' + CSS.escape(key) + '"]'); }

  function sourceText(info, method) {
    if (info.missing) return t("tables.file_missing");
    var entries = info.entries ? t("tables.entries", info.entries) : "";
    if (isImported(method)) return t("tables.file_line", info.file || "", entries);
    return entries ? t("tables.builtin_line", entries) : t("tables.builtin_line_plain");
  }
  function ruleText(method, hasRule) {
    if (method === "wubi") return t("tables.make_auto_hint") + t("tables.rule_wubi");
    return t("tables.make_auto_hint") + t(hasRule ? "tables.rule_schema" : "tables.rule_none");
  }
  function drawWords(key, words) {
    var count = inPanel("data-in-tcount", key);
    if (count) count.textContent = words.length ? t("tables.my_words_count", words.length) : t("tables.my_words_none");
    var box = inPanel("data-in-twords", key);
    if (!box) return;
    box.innerHTML = words.map(function (w) {
      return '<div class="in-tword"><span class="in-tword-text">' + esc(w.text) + '</span><span class="in-tword-code">' + esc(w.code) +
        '</span><button type="button" class="link" data-in-tdel="' + esc(w.code + "\t" + w.text) + '" aria-label="' +
        esc(t("tables.delete_word_label", w.text)) + '">' + esc(t("tables.delete_word")) + "</button></div>";
    }).join("");
  }
  function load(lang, method) {
    var key = lang + "|" + method;
    shownKey = key;
    var args = { lang: lang, method: method };
    B.call("tables.info", args).then(function (info) {
      if (shownKey !== key) return;
      var el = inPanel("data-in-tinfo", key);
      if (el) el.textContent = sourceText(info, method);
      var rule = inPanel("data-in-trule", key);
      if (rule) rule.textContent = ruleText(method, info.hasRule);
    }).catch(function (e) {
      var el = inPanel("data-in-tinfo", key);
      if (el) el.textContent = errorText(e);
    });
    B.call("tables.words", args).then(function (r) {
      if (shownKey === key) drawWords(key, r.words || []);
    }).catch(function () {});
  }

  // ---------------------------------------------------------------- the panel's buttons
  function exportMenu(button, ctx) {
    if (U.menuOpenFor(button)) { U.closeMenu(true); return; }
    var items = [{ v: "tsv", text: t("tables.export_tsv") }];
    if (isImported(ctx.method)) items.push({ v: "original", text: t("tables.export_original") });
    U.showMenu(button, items, null, function (mode) {
      B.call("tables.export", { lang: ctx.lang, method: ctx.method, mode: mode }).then(function (r) {
        if (r.cancelled) return;
        U.toast(r.skipped ? t("tables.exported_skipped", r.path, r.skipped) : t("tables.exported", r.path));
      }).catch(function (e) { U.toast(errorText(e), "error"); });
    });
  }

  // What was left out of a file (settings/tables_service.h skipped_json), one text each.
  function skippedTexts(skipped, refused) {
    var texts = [];
    var bad = skipped.badLines || {};
    if (bad.count) {
      var lines = (bad.first || []).map(function (b) { return t("tables.pv_bad_line", b.line, coded("bad", b.reason)); }).join(t("tables.list_sep"));
      texts.push(refused ? t("tables.pv_bad_refused", bad.count, lines) : t("tables.pv_bad", bad.count, lines));
    }
    if (skipped.unreadableLines) texts.push(t("tables.pv_unreadable", skipped.unreadableLines));
    (skipped.warnings || []).forEach(function (w) { texts.push(coded("warn", w.code, w.count)); });
    return texts;
  }
  // A toast, or with something to read a sheet that stays until it is closed.
  function report(text, notes, kind) {
    if (notes.length) U.sheet(text, notes.join("\n"), [{ id: "ok", text: t("button.ok"), primary: true }]);
    else U.toast(text, kind);
  }

  function reimport(ctx) {
    var id = idOf(ctx.method);
    B.call("tables.reimport", { id: id }).then(function (r) {
      if (r.cancelled) return;
      U.toast(t("tables.reimporting"));
      U.trackJob(r.job, null, {
        onDone: function (ok, res) {
          var notes = skippedTexts((res && res.skipped) || {}, !ok);
          if (!ok) { report(errorText(res), notes, "error"); return; }
          app().setView(res.view);
          load(ctx.lang, ctx.method);
          var longest = (app().view().values || {})[prefixOf(ctx.lang, ctx.method) + ".max_code_len"];
          if (res.maxCodeLen > longest) notes.unshift(t("tables.reimported_longer", res.maxCodeLen, longest));
          report(t("tables.reimported", t("tables.entries", res.entries)), notes);
        },
      });
    }).catch(function (e) { U.toast(errorText(e), "error"); });
  }

  function remove(ctx) {
    var name = ctx.methodName;
    U.confirm(t("tables.delete"), t("tables.delete_confirm", name), { danger: true, ok: t("tables.delete_ok") }).then(function (yes) {
      if (!yes) return;
      B.call("tables.delete", { id: idOf(ctx.method) }).then(function (r) {
        app().setView(r.view);
        U.toast(r.filesRemoved === false ? t("tables.deleted_files_left", name) : t("tables.deleted", name));
      }).catch(function (e) { U.toast(errorText(e), "error"); });
    });
  }

  function deleteWord(ctx, value) {
    var a = value.split("\t");
    var key = ctx.lang + "|" + ctx.method;
    B.call("tables.deleteWord", { lang: ctx.lang, method: ctx.method, code: a[0], text: a[1] }).then(function (r) {
      drawWords(key, r.words || []);
    }).catch(function (e) { U.toast(errorText(e), "error"); });
  }

  // "添加词…": the word; its code by the table's rule (shown as the code box's placeholder), or typed.
  function addWord(ctx) {
    var key = ctx.lang + "|" + ctx.method;
    var args = function (extra) { var o = { lang: ctx.lang, method: ctx.method }; for (var k in extra) o[k] = extra[k]; return o; };
    var asked = 0;
    U.drawer({
      title: t("tables.add_word_title", ctx.methodName),
      body: '<label class="field"><span class="field-label">' + esc(t("tables.add_word_text")) + '</span><input type="text" class="text-input" id="tw-text" maxlength="64" spellcheck="false" autocomplete="off"></label>' +
        '<label class="field"><span class="field-label">' + esc(t("tables.add_word_code")) + '</span><input type="text" class="text-input" id="tw-code" maxlength="6" spellcheck="false" autocomplete="off"></label>' +
        '<p class="row-desc" id="tw-msg" aria-live="polite">' + esc(t("tables.add_word_hint")) + "</p>",
      buttons: [{ id: "add", text: t("tables.add_word_ok"), primary: true }, { id: "cancel", text: t("button.cancel") }],
      onOpen: function (panel) {
        var text = panel.querySelector("#tw-text"), code = panel.querySelector("#tw-code"), msg = panel.querySelector("#tw-msg");
        text.addEventListener("input", function () {
          var mine = ++asked;
          code.placeholder = "";
          if (!text.value.trim()) return;
          B.call("tables.wordCode", args({ text: text.value.trim() })).then(function (r) {
            if (mine !== asked) return;
            code.placeholder = r.code || "";
            msg.textContent = t("tables.add_word_rule", r.code || "");
          }).catch(function (e) { if (mine === asked) msg.textContent = errorText(e); });
        });
      },
      onButton: function (id, panel) {
        if (id !== "add") return true;
        var msg = panel.querySelector("#tw-msg");
        return B.call("tables.addWord", args({ text: panel.querySelector("#tw-text").value.trim(), code: panel.querySelector("#tw-code").value.trim() })).then(function (r) {
          drawWords(key, r.words || []);
          U.toast(t("tables.word_added"));
          return true;
        }, function (e) { msg.textContent = errorText(e); return false; });
      },
    });
  }

  function onClick(e, ctx) {
    var el;
    if ((el = e.target.closest("[data-in-tdel]"))) { deleteWord(ctx, el.getAttribute("data-in-tdel")); return true; }
    if (!(el = e.target.closest("[data-act]"))) return false;
    var act = el.getAttribute("data-act");
    if (act === "in-texport") exportMenu(el, ctx);
    else if (act === "in-treimport") reimport(ctx);
    else if (act === "in-tdelete") remove(ctx);
    else if (act === "in-tadd") addWord(ctx);
    else return false;
    return true;
  }

  // A text box changed (Enter or the focus left it).
  function onChange(e, ctx) {
    var el = e.target;
    var p = prefixOf(ctx.lang, ctx.method);
    var value = el.value.trim();
    var back = function (path) { return function (err) { el.value = (app().view().values || {})[path] || ""; app().footerError(errorText(err)); }; };
    if (el.hasAttribute("data-in-tname")) {
      if (!value || value === (app().view().values || {})[p + ".name"]) { el.value = (app().view().values || {})[p + ".name"] || ""; return; }
      B.call("tables.rename", { id: idOf(ctx.method), name: value }).then(function (r) { app().setView(r.view); }, back(p + ".name"));
    } else if (el.hasAttribute("data-in-tkeys")) {
      if (!value) return;
      // The keys first, then "custom" (input_view_model.h: custom needs its keys).
      B.call("config.set", { path: p + ".select_keys_custom", value: value }).then(function () {
        return B.call("config.set", { path: p + ".select_keys", value: "custom" });
      }).then(function (r) { app().setView(r.view); }, back(p + ".select_keys_custom"));
    } else if (el.hasAttribute("data-in-tlead")) {
      if (!value) { el.value = (app().view().values || {})[p + ".pinyin_lookup_key"] || ""; return; }
      B.call("config.set", { path: p + ".pinyin_lookup_key", value: value }).then(function (r) { app().setView(r.view); }, back(p + ".pinyin_lookup_key"));
    }
  }

  // ---------------------------------------------------------------- import (DESIGN §3.5)
  function previewHtml(preview, lang) {
    var warning = function (text) { return '<p class="in-twarn">' + esc(text) + "</p>"; };
    if (preview.error) {
      return '<p class="in-terror">' + esc(coded("err", preview.error.code)) + (preview.error.detail ? " (" + esc(preview.error.detail) + ")" : "") + "</p>" +
        skippedTexts(preview, true).map(warning).join("");
    }
    var line = function (title, value) { return '<div class="in-tpv"><span>' + esc(title) + "</span><span>" + esc(value) + "</span></div>"; };
    var h = line(t("tables.pv_format"), coded("format", preview.format) + " · " + preview.encoding.toUpperCase()) +
      line(t("tables.pv_alphabet"), preview.alphabet) +
      line(t("tables.pv_max_len"), String(preview.maxCodeLen)) +
      line(t("tables.pv_entries"), String(preview.entries)) +
      (preview.selkey ? line(t("tables.pv_selkey"), preview.selkey) : "") +
      (preview.extraSelect && preview.extraSelect.length ? line(t("tables.pv_extra_select"),
        preview.extraSelect.map(function (k) { return k[0] + " \u2192 " + k[1]; }).join("  ")) : "") +
      line(t("tables.pv_rule"), t(preview.hasRule ? "tables.pv_rule_yes" : "tables.pv_rule_no"));
    if (preview.headLines && preview.headLines.length) {
      h += '<div class="in-thead" aria-label="' + esc(t("tables.pv_head")) + '">' + preview.headLines.map(function (l) {
        var a = l.split("\t");
        return '<div class="in-tword"><span class="in-tword-code">' + esc(a[0]) + '</span><span class="in-tword-text">' + esc(a[1] || "") + "</span></div>";
      }).join("") + "</div>";
    }
    var guess = preview.scriptGuess || {};
    if (guess.lang && guess.lang !== lang) {
      h += warning(t("tables.pv_script", t(guess.lang === "zh_hant" ? "tables.script_hant" : "tables.script_hans"), guess.percent,
        t(lang === "zh_hant" ? "input.lang_zh_hant" : "input.lang_zh_hans")));
    }
    h += skippedTexts(preview, false).map(warning).join("");
    return h;
  }

  function openImport(lang, ctx) {
    var state = { token: "", name: "", job: null, closed: false };
    var langName = ctx.langName(lang);
    function setReady(panel, ready) {
      var b = panel.querySelector('[data-drawer="import"]');
      if (b) b.disabled = !ready;
    }
    function pick(panel) {
      var out = panel.querySelector("#ti-preview");
      B.call("tables.inspect", { lang: lang }).then(function (r) {
        if (r.cancelled) return;
        state.token = r.token || "";
        out.innerHTML = previewHtml(r.preview || {}, lang);
        var name = panel.querySelector("#ti-name");
        if (name && r.preview && !r.preview.error) name.value = r.preview.name || "";
        setReady(panel, !!state.token);
      }).catch(function (e) { out.innerHTML = '<p class="in-terror">' + esc(errorText(e)) + "</p>"; setReady(panel, false); });
    }
    U.drawer({
      title: t("tables.import_title", langName),
      wide: true,
      body: '<p class="row-desc">' + esc(t("tables.import_lead", langName)) + "</p>" +
        '<div class="in-tstep">' + esc(t("tables.step_file")) + "</div>" +
        '<div class="in-tpick">' + U.btn(t("tables.pick_file"), "ti-pick") + '<span class="row-desc">' + esc(t("tables.formats")) + "</span></div>" +
        '<div class="in-tstep">' + esc(t("tables.step_preview")) + '</div><div id="ti-preview" aria-live="polite"><p class="row-desc">' + esc(t("tables.no_file")) + "</p></div>" +
        '<div class="in-tstep">' + esc(t("tables.step_name")) + "</div>" +
        '<label class="field"><span class="field-label">' + esc(t("tables.name_from_file")) + '</span><input type="text" class="text-input" id="ti-name" maxlength="64" spellcheck="false" autocomplete="off"></label>' +
        '<div class="in-trights">' + esc(t("tables.rights")) + "</div>" +
        U.progressRow({ id: "ti-progress", title: t("tables.importing") }),
      buttons: [{ id: "import", text: t("tables.import_ok"), primary: true }, { id: "cancel", text: t("button.cancel") }],
      onOpen: function (panel) {
        setReady(panel, false);
        panel.querySelector('[data-act="ti-pick"]').addEventListener("click", function () { pick(panel); });
      },
      onButton: function (id, panel) {
        if (id !== "import") return true;
        if (!state.token || state.job) return false;
        var name = panel.querySelector("#ti-name").value.trim();
        var out = panel.querySelector("#ti-preview");
        setReady(panel, false);
        return B.call("tables.import", { token: state.token, lang: lang, name: name }).then(function (r) {
          state.token = "";  // used: another import needs another pick
          state.job = U.trackJob(r.job, panel.querySelector("[data-progress]"), {
            onDone: function (ok, res) {
              state.job = null;
              if (!ok) {
                if (res && res.code !== "cancelled") out.innerHTML = '<p class="in-terror">' + esc(errorText(res)) + "</p>";
                return;
              }
              app().setView(res.view);
              if (!state.closed) U.closeDrawer("done");
              var method = "table:" + res.id;
              ctx.show(lang, method);
              U.toast(t("tables.imported", (app().view().values || {})[prefixOf(lang, method) + ".name"] || name, langName));
            },
          });
          return false;
        }, function (e) {
          out.innerHTML = '<p class="in-terror">' + esc(errorText(e)) + "</p>";
          setReady(panel, !!state.token);  // refused before it started (busy, the name): try again
          return false;
        });
      },
    }).then(function () {
      // However it closed (Cancel, Esc, ×, the scrim): an import still running stops.
      state.closed = true;
      if (state.job) state.job.cancel();
    });
  }

  window.ZhiyiInputTables = { isTable: isTable, isImported: isImported, builtinName: builtinName, html: html, update: update, load: load, options: options,
    onClick: onClick, onChange: onChange, openImport: openImport, previewHtml: previewHtml };
})();
