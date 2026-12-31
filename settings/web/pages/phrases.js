// The Phrases page (INVENTORY §3.7): the switches of the Win32 page (editor_phrase_panel.cc), saved
// with Apply, and the phrase list, whose changes are written to phrases\phrases.ini at once as
// before: Add / Edit in a drawer (the old dialog), Remove, Import (Sogou or Rime), Export, Clear.
// The checks are in C++ (lists_view_model.h phrase_problem); the drawer only mirrors them to keep
// Save off. How a page module is written: the top of ui.js; its search entries: search.js.
(function () {
  "use strict";
  var U = window.ZhiyiUI;
  var B = window.ZhiyiBridge;
  var t = U.t, esc = U.esc, label = U.label, row = U.row;

  function failed(e) {
    if (!e || e.code === "busy") return;
    U.sheet(t("window.title"), e.text || t("web.invalid_value"), [{ id: "ok", text: t("button.ok"), primary: true }]);
  }
  function info(text) { U.sheet(text, "", [{ id: "ok", text: t("button.ok"), primary: true }]); }
  function split(text) {
    var at = text.indexOf("\n\n");
    return at < 0 ? [text, ""] : [text.slice(0, at), text.slice(at + 2)];
  }
  function button(act, key, cls) {
    return '<button type="button" class="btn small' + (cls ? " " + cls : "") + '" data-ph="' + act + '">' + esc(t(key)) + "</button>";
  }

  function render(p) {
    var switches = U.card(
      row({ anchor: "phrases-enable", title: esc(t("phrases.enable")), ctl: U.sw("phrases.enable") }) +
      row({ anchor: "phrases-builtin", cls: "child", attrs: ' data-on="phrases.builtin_date"', title: esc(t("phrases.builtin_date")),
        desc: esc(t("phrases.date_hint")), ctl: U.sw("phrases.builtin_date") }) +
      row({ cls: "child", attrs: ' data-on="phrases.builtin_time"', title: esc(t("phrases.builtin_time")), ctl: U.sw("phrases.builtin_time") }) +
      row({ cls: "child", attrs: ' data-on="phrases.builtin_week"', title: esc(t("phrases.builtin_week")), ctl: U.sw("phrases.builtin_week") })
    );
    var list = U.card(
      U.block({ anchor: "phrases-list", id: "ph-list", cls: "ph-list" }, '<div class="list-empty">' + esc(t("phrases.loading")) + "</div>") +
      '<div class="card-foot ph-more" id="ph-more" hidden></div>' +
      '<div class="toolbar">' + button("add", "phrases.add") + button("edit", "phrases.edit") + button("remove", "phrases.remove", "danger") +
        button("try-date", "phrases.try_date") + '<span class="toolbar-gap"></span>' + button("import", "phrases.import") +
        button("export", "phrases.export") + button("clear", "phrases.clear", "danger") + "</div>"
    );
    var followers = U.card(row({
      anchor: "phrases-followers", cls: "stack",
      title: esc(t("wordlists.card_imported")),
      desc: esc(t("followers.hint")),
      ctl: button("followers-manage", "wlgroup.manage"),
    }));
    return U.pageHead(p) + U.section("", switches) + U.section(t("phrases.list_label"), list) +
      U.section(t("followers.title"), followers);
  }

  var root = null, data = null, chosen = -1, picker = null;

  function rowAt(i) { return data && data.rows ? data.rows.find(function (r) { return r.i === i; }) : null; }
  function isTemplate(r) { return !!r && r.templateVersion === 1 && Array.isArray(r.outputs); }
  function expectOf(r) {
    var p = { code: r.code, position: r.position, text: r.text };
    if (isTemplate(r)) { p.templateVersion = 1; p.outputs = r.outputs.slice(); }
    return p;
  }

  function draw() {
    var host = root && root.querySelector("#ph-list");
    if (!host || !data) return;
    if (!rowAt(chosen)) chosen = data.rows.length ? data.rows[0].i : -1;
    host.innerHTML = U.list({
      id: "phrases", label: t("phrases.list_label"), empty: t("phrases.empty"),
      cols: [{ title: t("phrases.col_code"), width: "minmax(80px, 0.8fr)" }, { title: t("phrases.col_position"), width: "80px" },
        { title: t("phrases.text_label"), width: "3fr" }],
      rows: data.rows.map(function (r) {
        var badge = isTemplate(r) ? '<span class="ph-tag">' + esc(t("phrases.n_outputs", r.outputs.length)) + "</span>" : "";
        return { id: String(r.i), cells: ['<span class="ph-code">' + esc(r.code) + "</span>", esc(r.positionText), badge + esc(r.first)] };
      }),
    });
    picker = U.bindList(host.querySelector(".list"), {
      onSelect: function (ids) { if (ids[0] !== undefined) { chosen = +ids[0]; buttons(); } },
      onActivate: function (id) { chosen = +id; edit(rowAt(chosen)); },
    });
    if (chosen >= 0) picker.select([String(chosen)]);
    var more = root.querySelector("#ph-more");
    more.hidden = !data.more;
    more.textContent = data.moreText || "";
    buttons();
  }
  function buttons() {
    if (!root) return;
    var has = !!rowAt(chosen), any = !!(data && data.total > 0);
    var on = { edit: has, remove: has, export: any, clear: any, add: !(data && data.full) };
    root.querySelectorAll("[data-ph]").forEach(function (b) { if (on[b.dataset.ph] !== undefined) b.disabled = !on[b.dataset.ph]; });
  }
  function shown(r) {
    if (!r) return;
    if (r.list) { data = r.list; draw(); }
    if (r.changed && r.text) U.toast(r.text, "error");
  }
  function load() { return B.call("phrases.list").then(shown, failed); }

  // What "Insert date" offers: a text key and the variables it inserts (docs/custom-phrases.md).
  function dates() {
    var english = document.documentElement.lang.indexOf("en") === 0;
    return [
      { key: "phrases.date_full", v: english ? "$year-$month_mm-$day_dd" : "$year年$month月$day日" },
      { key: "phrases.date_month_day", v: english ? "$month_mm-$day_dd" : "$month月$day日" },
      { key: "phrases.date_digits", v: "$year$month_mm$day_dd" },
      { key: "phrases.date_week", v: "$week" },
      { key: "phrases.date_weekday", v: "星期$weekday_cn" },
      { key: "phrases.date_time", v: "$fullhour:$minute" },
    ];
  }
  // Puts the variables at the caret, after the "#" (and its day offset, "#[+1]") a phrase with
  // variables starts with. insertText keeps Ctrl+Z.
  function insertDate(box, variables) {
    var start = /^(#(\[[+-]\d+\])?)?/.exec(box.value)[0].length;
    var from = Math.max(start, box.selectionStart), to = Math.max(start, box.selectionEnd);
    box.focus();
    if (!start) {
      box.setSelectionRange(0, 0);
      document.execCommand("insertText", false, "#");
      from++;
      to++;
    }
    box.setSelectionRange(from, to);
    document.execCommand("insertText", false, variables);
  }
  function dateMenu(button, box, onRelative) {
    if (U.menuOpenFor(button)) { U.closeMenu(true); return; }
    var items = dates();
    B.call("phrases.expand", { texts: items.map(function (d) { return "#" + d.v; }) }).then(function (r) {
      if (!document.contains(button)) return;  // the drawer was closed meanwhile
      var menu = items.map(function (d, i) { return { v: d.v, text: t(d.key), sub: r.texts[i] }; });
      menu.push({ sep: true }, { v: "relative", text: t("phrases.insert_relative") });
      U.showMenu(button, menu, null, function (v) {
        if (v === "relative") onRelative(); else insertDate(box, v);
      });
    }, failed);
  }
  // The line under the box: what a phrase with variables would type now, a moment after the last key.
  function bindPreview(box, line) {
    var timer = 0, asked = 0;
    function show(text) { line.textContent = text ? t("phrases.now", text) : ""; }
    function ask() {
      var mine = asked;
      B.call("phrases.expand", { texts: [box.value] }).then(function (r) { if (mine === asked) show(r.texts[0]); }, function () {});
    }
    function changed() {
      asked++;  // an answer still on its way is late
      clearTimeout(timer);
      if (box.value[0] === "#") timer = setTimeout(ask, 200); else show("");
    }
    box.addEventListener("input", changed);
    changed();
  }

  // Dates and expressions have exactly the same storage. The date controls are only offered when
  // they can round-trip the source. The engine alone parses expressions and renders the outputs.
  function option(v, text) { return '<option value="' + esc(v) + '">' + esc(text) + "</option>"; }
  function localDay() {
    var now = new Date();
    return new Date(now.getTime() - now.getTimezoneOffset() * 60000).toISOString().slice(0, 10);
  }
  function dateSource(kind, n, day) {
    var expr = kind === "week" ? "weekday(" + n + ", " + day + ")" : "addDays(today(), " + n + ")";
    return "${let d = " + expr + "}";
  }
  function dateOutput(format, before, after) {
    return (before || "") + "${format(d, " + JSON.stringify(format) + ")}" + (after || "");
  }
  function dateParts(s) {
    // Consume escaped dollar pairs before looking for the one live date expression.
    var m = /^((?:[^$]|\$\$|\$(?![$\{]))*)\$\{format\(d, ("(?:[^"\\]|\\.)*")\)\}([\s\S]*)$/.exec(s);
    if (!m || /\$\{/.test(m[3].replace(/\$\$/g, ""))) return null;
    var fmt;
    try { fmt = JSON.parse(m[2]); } catch (_) { return null; }
    if (/[\r\n]/.test(fmt) || dateOutput(fmt, m[1], m[3]) !== s) return null;
    return { fmt: fmt, before: m[1], after: m[3] };
  }
  function dateSettings(p) {
    if (!p || !p.outputs.every(dateParts)) return null;
    var week = /^\$\{let d = weekday\((-1|0|1), ([1-7])\)\}$/.exec(p.text);
    if (week && p.text === dateSource("week", +week[1], +week[2])) {
      return { kind: "week", week: +week[1], day: +week[2], offset: 0 };
    }
    var days = /^\$\{let d = addDays\(today\(\), (-?\d+)\)\}$/.exec(p.text);
    if (days && p.text === dateSource("days", +days[1])) return { kind: "days", week: 1, day: 2, offset: +days[1] };
    return null;
  }
  function templateFields() {
    function choices(id, key, items) {
      return '<div class="ph-choices" id="' + id + '" role="group" aria-label="' + esc(t(key)) + '">' +
        items.map(function (item, i) { return '<button type="button" class="btn small" data-choice="' + i + '">' + esc(item) + "</button>"; }).join("") + "</div>";
    }
    return '<div id="ph-template" hidden>' +
      '<div class="ph-flex"><label class="field"><span class="field-label">' + esc(t("phrases.reference_day")) +
        '</span><input class="text-input" id="ph-base" type="date" min="0001-01-01" max="9999-12-31"></label>' +
        '<button type="button" class="btn small" id="ph-today">' + esc(t("phrases.back_today")) + "</button></div>" +
      '<div id="ph-calendar" class="field">' +
        choices("ph-kind", "phrases.date_template", [t("phrases.weekday"), t("phrases.relative_day")]) +
        '<div id="ph-weeks">' + choices("ph-week", "phrases.weekday", [t("phrases.last_week"), t("phrases.this_week"), t("phrases.next_week")]) +
          choices("ph-weekday", "phrases.weekday", t("phrases.week_days").split("|")) + "</div>" +
        '<div id="ph-days" hidden>' + choices("ph-offsets", "phrases.relative_day", t("phrases.day_names").split("|")) +
          '<label class="ph-flex">' + esc(t("phrases.offset")) + '<input class="text-input" id="ph-offset" type="number" step="1" min="-3660000" max="3660000"></label></div>' +
      "</div>" +
      '<label id="ph-defs" class="field"><span class="field-label">' + esc(t("phrases.definitions")) + "</span>" +
        '<textarea class="text-input ph-script" id="ph-def" rows="2" spellcheck="false"></textarea>' +
        '<span class="ph-soft">' + esc(t("phrases.definition_hint")) + "</span></label>" +
      '<div id="ph-outputs"></div><div class="ph-flex"><button type="button" class="btn small" id="ph-more-output">' + esc(t("phrases.add_output")) + '</button>' +
        '<button type="button" class="btn small" id="ph-code-view">' + esc(t("phrases.edit_script")) + "</button></div>" +
      '<div id="ph-note" class="ph-soft" role="status"></div></div>';
  }
  function templateEditor(panel, row, check) {
    var find = function (selector) { return panel.querySelector(selector); };
    var mode = find("#ph-type"), error = find("#ph-error"), base = find("#ph-base"), defs = find("#ph-def");
    var host = find("#ph-outputs"), more = find("#ph-more-output"), offset = find("#ph-offset");
    var formats = [t("phrases.long_format"), "YYYY-MM-DD", t("phrases.short_format"), "MM/DD", "YYYYMMDD"];
    var formatNames = [t("phrases.long_format_name"), "YYYY-MM-DD", t("phrases.date_month_day"), "MM/DD", t("phrases.date_digits")];
    var draft = isTemplate(row) ? { text: row.text, outputs: row.outputs.slice() } : null;
    var modeNow = "fixed", cal = null, valid = false, serial = 0, timer = 0;
    var dateOption = mode.querySelector('[value="date"]');
    base.value = localDay();

    function ready() { return modeNow === "fixed" || valid; }
    function clearResults() {
      host.querySelectorAll(".ph-result").forEach(function (el) { el.textContent = ""; });
      panel.querySelectorAll("#ph-template [aria-invalid]").forEach(function (el) { el.removeAttribute("aria-invalid"); });
    }
    function showProblem(msg, control) {
      if (control) {
        control.setAttribute("aria-invalid", "true");
        var result = control.closest(".ph-output");
        if (result) {
          result.querySelector(".ph-result").textContent = msg;
          return;
        }
      }
      error.textContent = msg || t("web.invalid_value");
    }
    function sync() {
      var mine = ++serial;
      clearTimeout(timer);
      error.textContent = "";
      valid = false;
      check();
      if (modeNow === "fixed") return;
      clearResults();
      if (modeNow === "expression") {
        draft.text = defs.value;
        dateOption.disabled = !dateSettings(draft);
        find("#ph-note").textContent = dateOption.disabled ? t("phrases.keep_source") : "";
      } else {
        if (cal.kind === "days" && (!offset.value || !offset.validity.valid)) return showProblem(t("phrases.invalid_offset"), offset);
        draft.text = dateSource(cal.kind, cal.kind === "week" ? cal.week : cal.offset, cal.day);
      }
      if (!base.value || !base.validity.valid) return showProblem(t("phrases.invalid_day"), base);
      var empty = draft.outputs.findIndex(function (value) {
        return !value.trim() || (modeNow === "date" && !dateParts(value).fmt.trim());
      });
      if (empty >= 0) return showProblem(t("phrases.empty_output", empty + 1), host.children[empty].querySelector(".ph-value"));
      timer = setTimeout(function () {
        if (!document.contains(panel)) return;
        B.call("phrases.previewTemplate", { text: draft.text, outputs: draft.outputs.slice(), date: base.value }).then(function (result) {
          if (mine !== serial || !document.contains(panel)) return;
          var issue = result.error;
          if (issue) {
            var part = issue.output ? t("phrases.output", issue.output) : t("phrases.definitions");
            var target = issue.output ? host.children[issue.output - 1] : null;
            showProblem(t("phrases.problem", part, issue.line, issue.column, issue.message),
              target ? target.querySelector(".ph-value") : defs);
            return;
          }
          if (!Array.isArray(result.texts) || result.texts.length !== draft.outputs.length) return showProblem();
          result.texts.forEach(function (text, i) { host.children[i].querySelector(".ph-result").textContent = text; });
          valid = true;
          check();
        }, function (e) { if (mine === serial && document.contains(panel)) showProblem(e && e.text); });
      }, 160);
    }
    function calendar() {
      var week = cal.kind === "week";
      find("#ph-weeks").hidden = !week;
      find("#ph-days").hidden = week;
      function highlight(id, selected) {
        find(id).querySelectorAll("button").forEach(function (b, i) { b.setAttribute("aria-pressed", String(i === selected)); });
      }
      highlight("#ph-kind", week ? 0 : 1);
      highlight("#ph-week", cal.week + 1);
      highlight("#ph-weekday", cal.day - 1);
      highlight("#ph-offsets", offset.value !== "" ? cal.offset + 2 : -1);
      // Civil days for the picker only. Never use these labels as candidate text.
      var date = new Date(base.value + "T12:00:00Z");
      date.setUTCDate(date.getUTCDate() + 7 * cal.week - (date.getUTCDay() + 6) % 7);
      find("#ph-weekday").querySelectorAll("button").forEach(function (b) {
        var sub = b.querySelector("small") || b.appendChild(document.createElement("small"));
        sub.textContent = isNaN(date.getTime()) ? "" : (date.getUTCMonth() + 1) + "/" + date.getUTCDate();
        date.setUTCDate(date.getUTCDate() + 1);
      });
    }
    function renderOutputs(focus) {
      var date = modeNow === "date", count = draft.outputs.length;
      host.replaceChildren();
      draft.outputs.forEach(function (value, i) {
        var item = document.createElement("div"), name = t("phrases.output", i + 1);
        item.className = "ph-output";
        function control(action, key, disabled) {
          var text = t(key, i + 1);
          return '<button type="button" class="btn small" data-ph-output="' + action + '" aria-label="' + esc(text) + '"' +
            (disabled ? " disabled" : "") + ">" + (action === "up" ? "↑" : action === "down" ? "↓" : esc(t("phrases.remove"))) + "</button>";
        }
        item.innerHTML = '<div class="ph-flex"><label for="ph-out-' + i + '" class="field-label">' + esc(name) +
          '</label><span class="toolbar-gap"></span>' + control("up", "phrases.up_output", i === 0) +
          control("down", "phrases.down_output", i === count - 1) + control("remove", "phrases.remove_output", count === 1) + "</div>" +
          (date ? '<div class="ph-formats"><select class="native-select" aria-label="' + esc(t("phrases.format")) + '">' +
              formats.map(function (f, n) { return option(f, formatNames[n]); }).join("") + option("", t("phrases.custom_format")) + "</select>" +
              '<input class="text-input ph-value" id="ph-out-' + i + '" spellcheck="false"></div>' :
            '<textarea class="text-input ph-script ph-value" id="ph-out-' + i + '" rows="2" spellcheck="false"></textarea>') +
          '<div class="ph-result" role="status" aria-label="' + esc(t("phrases.preview")) + '"></div>';
        var box = item.querySelector(".ph-value"), parts = date && dateParts(value), select = item.querySelector("select");
        box.value = date ? parts.fmt : value;
        function changed() {
          if (date) select.value = formats.indexOf(box.value) === -1 ? "" : box.value;
          draft.outputs[i] = date ? dateOutput(box.value, parts.before, parts.after) : box.value;
          sync();
        }
        box.addEventListener("input", changed);
        if (date) {
          select.value = formats.indexOf(parts.fmt) === -1 ? "" : parts.fmt;
          select.addEventListener("change", function () {
            if (!select.value) { box.focus(); box.select(); return; }
            box.value = select.value;
            changed();
          });
        }
        item.addEventListener("click", function (e) {
          var b = e.target.closest("[data-ph-output]");
          if (!b || b.disabled) return;
          var move = b.dataset.phOutput, to = move === "up" ? i - 1 : move === "down" ? i + 1 : i;
          var entry = draft.outputs.splice(i, 1)[0];
          if (move !== "remove") draft.outputs.splice(to, 0, entry);
          renderOutputs(Math.min(to, draft.outputs.length - 1));
        });
        host.appendChild(item);
      });
      more.disabled = count >= 8;
      if (focus !== undefined) host.children[focus].querySelector(".ph-value").focus();
      sync();
    }
    function selectMode(next, insert) {
      var fixed = find("#ph-text");
      if (next !== "fixed" && (!draft || insert)) {
        if (fixed.value.startsWith("#") && /\$[a-z]/i.test(fixed.value)) {
          mode.value = modeNow;
          showProblem(t("phrases.old_variables"));
          return;
        }
        var before = insert ? fixed.value.slice(0, fixed.selectionStart) : fixed.value;
        var after = insert ? fixed.value.slice(fixed.selectionEnd) : "";
        // Treat any existing text literally, even a pasted expression.
        draft = { text: dateSource("week", 1, 2),
          outputs: [dateOutput(formats[0], before.replace(/\$/g, "$$$$"), after.replace(/\$/g, "$$$$"))] };
      }
      if (next === "date") {
        cal = dateSettings(draft);
        if (!cal) { mode.value = modeNow; showProblem(t("phrases.keep_source")); return; }
        offset.value = String(cal.offset);
        calendar();
      }
      modeNow = mode.value = next;
      find("#ph-fixed").hidden = next !== "fixed";
      find("#ph-template").hidden = next === "fixed";
      find("#ph-calendar").hidden = next !== "date";
      find("#ph-code-view").hidden = next !== "date";
      find("#ph-defs").hidden = next !== "expression";
      find("#ph-copy-hint").hidden = !(row && !isTemplate(row) && next !== "fixed");
      find("#ph-note").textContent = "";
      if (next === "fixed") { sync(); return; }
      if (next === "expression") defs.value = draft.text;
      renderOutputs();
    }
    mode.addEventListener("change", function () { selectMode(mode.value); });
    find("#ph-code-view").addEventListener("click", function () { selectMode("expression"); defs.focus(); });
    defs.addEventListener("input", sync);
    find("#ph-calendar").addEventListener("click", function (e) {
      var b = e.target.closest("[data-choice]");
      if (!b) return;
      var key = b.parentElement.id, i = Number(b.dataset.choice);
      if (key === "ph-kind") cal.kind = i ? "days" : "week";
      if (key === "ph-week") cal.week = i - 1;
      if (key === "ph-weekday") cal.day = i + 1;
      if (key === "ph-offsets") offset.value = String(cal.offset = i - 2);
      calendar();
      sync();
    });
    offset.addEventListener("input", function () { cal.offset = offset.valueAsNumber; calendar(); sync(); });
    function refresh() { if (modeNow === "date") calendar(); sync(); }
    base.addEventListener("input", refresh);
    find("#ph-today").addEventListener("click", function () { base.value = localDay(); refresh(); });
    more.addEventListener("click", function () {
      if (draft.outputs.length >= 8) return;
      var fmt = formats.find(function (f) { return draft.outputs.indexOf(dateOutput(f)) === -1; });
      draft.outputs.push(modeNow === "date" ? dateOutput(fmt || "") : "");
      renderOutputs(draft.outputs.length - 1);
    });
    return {
      init: function (example) {
        selectMode((example || dateSettings(draft)) ? "date" : draft ? "expression" : "fixed");
      },
      insert: function () { selectMode("date", true); },
      valid: ready,
      value: function () { return modeNow === "fixed" ? null : { templateVersion: 1, text: draft.text, outputs: draft.outputs.slice() }; },
    };
  }

  function edit(r, example) {
    var editing = !!r;
    var position = r ? r.position : example ? 2 : 1;
    var template, check, saving = false;
    U.drawer({
      title: t(editing ? "phrases.dialog_edit" : "phrases.dialog_add"),
      body: '<label class="field"><span class="field-label">' + esc(t("phrases.code_label")) +
          '</span><input type="text" class="text-input ph-code-input" id="ph-code" maxlength="32" spellcheck="false" autocomplete="off"></label>' +
        '<div class="ph-flex"><label class="field"><span class="field-label">' + esc(t("phrases.type")) +
          '</span><select class="native-select" id="ph-type">' +
          (isTemplate(r) ? "" : option("fixed", t("phrases.fixed"))) + option("date", t("phrases.date_template")) +
          option("expression", t("phrases.expression")) + "</select></label>" +
        '<div class="field"><span class="field-label" id="ph-pos-label">' + esc(label("phrases.position_label")) + '</span><button type="button" class="select ph-pos" id="ph-pos"' +
          ' data-kind="select" aria-haspopup="listbox" aria-expanded="false" aria-labelledby="ph-pos-label ph-pos-val"><span class="val" id="ph-pos-val">' + position + "</span>" +
          U.svg('<path d="M3 4.5 6 7.5 9 4.5"/>', "0 0 12 12") + "</button></div></div>" +
        '<div id="ph-copy-hint" class="ph-soft" hidden>' + esc(t("phrases.copy_hint")) + "</div>" +
        '<div class="field" id="ph-fixed"><div class="ph-text-head"><label class="field-label" for="ph-text">' + esc(t("phrases.text_label")) + "</label>" +
          '<button type="button" class="select" id="ph-date" data-kind="select" aria-haspopup="listbox" aria-expanded="false"><span class="val">' + esc(t("phrases.insert_date")) + "</span>" +
          U.svg('<path d="M3 4.5 6 7.5 9 4.5"/>', "0 0 12 12") + "</button></div>" +
          '<textarea class="text-input ph-text" id="ph-text" rows="8" spellcheck="false"></textarea><div class="ph-now" id="ph-now" role="status"></div></div>' +
        templateFields() + '<div class="field-error" id="ph-error" role="alert"></div>',
      buttons: [{ id: "ok", text: t(editing ? "phrases.save" : "phrases.add"), primary: true }, { id: "cancel", text: t("phrases.cancel") }],
      onOpen: function (panel) {
        var code = panel.querySelector("#ph-code"), text = panel.querySelector("#ph-text"), ok = panel.querySelector('[data-drawer="ok"]');
        code.value = r ? r.code : "";
        text.value = r && !isTemplate(r) ? r.text : "";
        // The Win32 dialog's rule, to keep Save off; C++ checks again (phrases.save).
        check = function () {
          var c = code.value.toLowerCase();
          var templated = !!template.value(), copy = editing && !isTemplate(r) && templated;
          ok.textContent = t(copy ? "phrases.save_copy" : editing ? "phrases.save" : "phrases.add");
          ok.disabled = saving || !(/^[a-z]+\/?$/.test(c) && c.length <= 32 && (!/^[uv]/.test(c) || (r && !copy && c === r.code)) &&
            (templated ? template.valid() : text.value.replace(/[\n\r ]+$/, "") !== ""));
        };
        code.addEventListener("input", function () {
          var at = code.selectionStart;
          code.value = code.value.toLowerCase();
          code.setSelectionRange(at, at);
          check();
        });
        // Enter in the code box is the drawer's button, as in the skin and word list drawers.
        code.addEventListener("keydown", function (e) {
          if (e.key === "Enter" && !e.isComposing) { e.preventDefault(); if (!ok.disabled) ok.click(); }
        });
        text.addEventListener("input", check);
        template = templateEditor(panel, r, check);
        template.init(example);
        if (example) code.focus();
        bindPreview(text, panel.querySelector("#ph-now"));
        var date = panel.querySelector("#ph-date");
        date.addEventListener("click", function () { dateMenu(date, text, template.insert); });
        // Position 1..9 in the same list button as the pages' (app.js opens it on ↓ too).
        var pos = panel.querySelector("#ph-pos");
        var items = [];
        for (var i = 1; i <= 9; i++) items.push({ v: i, text: String(i) });
        pos.addEventListener("click", function () {
          if (U.menuOpenFor(pos)) { U.closeMenu(true); return; }
          U.showMenu(pos, items, position, function (v) { position = v; pos.querySelector(".val").textContent = String(v); });
        });
      },
      onButton: function (id, panel) {
        if (id !== "ok") return true;
        var ok = panel.querySelector('[data-drawer="ok"]');
        if (saving || ok.disabled || !template.valid()) return false;
        var value = template.value(), update = editing && (!value || isTemplate(r));
        var phrase = value || { text: panel.querySelector("#ph-text").value };
        phrase.code = panel.querySelector("#ph-code").value;
        phrase.position = position;
        var args = { index: update ? r.i : -1, phrase: phrase };
        if (update) args.expect = expectOf(r);
        saving = ok.disabled = true;
        return B.call("phrases.save", args).then(function (a) {
          shown(a);
          if (a && a.changed) return true;
          if (!update && data) chosen = data.total - 1;
          draw();
          return true;
        }, function (e) {
          saving = false;
          check();
          panel.querySelector("#ph-error").textContent = (e && e.text) || t("web.invalid_value");
          return false;
        });
      },
    });
  }

  function remove() {
    var r = rowAt(chosen);
    if (!r) return;
    var s = split(r.removeText || "");
    U.confirm(s[0], s[1], { ok: t("phrases.remove"), danger: true }).then(function (yes) {
      if (yes) B.call("phrases.remove", { index: r.i, expect: expectOf(r) }).then(shown, failed);
    });
  }
  function clearAll() {
    if (!data || !data.total) return;
    U.confirm(t("phrases.clear"), data.clearText || "", { ok: t("phrases.clear"), danger: true }).then(function (yes) {
      if (yes) B.call("phrases.clear").then(shown, failed);
    });
  }

  function onClick(e) {
    var b = e.target.closest("[data-ph]");
    if (!b || b.disabled) return;
    var act = b.dataset.ph;
    if (act === "add") edit(null);
    else if (act === "try-date") edit(null, true);
    else if (act === "edit") edit(rowAt(chosen));
    else if (act === "remove") remove();
    else if (act === "clear") clearAll();
    else if (act === "followers-manage") window.ZhiyiApp.goTo("wordlists", "group-filter");
    else if (act === "import") B.call("phrases.import").then(function (r) { if (r && !r.cancelled) { shown(r); info(r.text); } }, failed);
    else if (act === "export") B.call("phrases.export").then(function (r) { if (r && !r.cancelled) info(r.text); }, failed);
  }
  function mount(el) {
    root = el;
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
    { id: "phrases-enable", title: "phrases.enable", path: "phrases.enable", keywords: "快捷短语 自定义短语 phrase quick phrases custom phrases" },
    { id: "phrases-builtin", title: "phrases.builtin_date", path: "phrases.builtin_date", options: ["phrases.builtin_time", "phrases.builtin_week"], keywords: "rq sj xq 日期 时间 星期 date time week" },
    { id: "phrases-list", title: "phrases.list_label", options: ["phrases.add", "phrases.import", "phrases.export", "phrases.clear", "phrases.edit", "phrases.date_template", "phrases.expression"], keywords: "短语 列表 快捷短语 phrases.ini 搜狗 sogou quick phrases 下周二 昨天 后天 表达式 模板 template weekday" },
    { id: "phrases-followers", title: "followers.title", desc: "followers.hint", options: ["wlgroup.manage"], keywords: "跟词 跟詞 候选 候選 对照表 對照表 OpenCC word followers mappings" },
  ];

  window.ZhiyiPages.register({ id: "phrases", render: render, mount: mount, unmount: unmount, search: search });
})();
