// The Dictionary page (INVENTORY §3.5): every control of the Win32 page (editor_backup.cc,
// editor_data_folder.cc, the learning switch and "clear" of editor_general_panel.cc), same config key
// (engine.candidate_learning), same flows; the checks and the work are in C++ (settings/web_api_data_pages.cc,
// dictionary_page.h). The questions are in-page sheets (no message boxes). How a page module is
// written: the top of ui.js; its search entries: search.js.
(function () {
  "use strict";
  var U = window.ZhiyiUI;
  var B = window.ZhiyiBridge;
  var t = U.t, esc = U.esc, label = U.label, row = U.row;
  var App = function () { return window.ZhiyiApp; };

  // "Title?\n\nBody" -> [title, body] (the Win32 message boxes' texts): the first line is the title,
  // the rest (a path, the details) the text.
  function split(text) {
    var at = text.indexOf("\n");
    return at < 0 ? [text, ""] : [text.slice(0, at), text.slice(at + 1).replace(/^\n+/, "")];
  }
  // backup.* texts use {name} fields.
  function named(text, fields) {
    return text.replace(/\{([a-z]+)\}/g, function (m, k) { return fields[k] !== undefined ? String(fields[k]) : m; });
  }
  function failed(e) { U.toast((e && e.text) || t("web.invalid_value"), "error"); }
  function ask(text, buttons) { var s = split(text); return U.sheet(s[0], s[1], buttons); }

  function render(p) {
    var order = U.card(
      row({ anchor: "learning", title: esc(t("dictionary.learning")), desc: esc(t("dictionary.learning_hint")), ctl: U.sw("engine.candidate_learning") }) +
      row({ anchor: "clear-learning", title: esc(t("dictionary.clear")),
        ctl: '<button type="button" class="btn small danger" data-dict="clear">' + esc(t("dictionary.clear_do")) + "</button>" })
    );
    var backup = U.card(
      row({ anchor: "backup", cls: "dict-backup", title: esc(t("backup.hint")),
        ctl: '<button type="button" class="btn small" data-dict="export">' + esc(t("backup.export")) + "</button>" +
          '<button type="button" class="btn small" data-dict="import">' + esc(t("backup.import")) + "</button>" })
    );
    var folder = U.card(
      row({ anchor: "data-location", title: '<span class="dict-path" id="dict-path"></span>', desc: '<span class="dict-hint" id="dict-hint"></span>',
        ctl: '<button type="button" class="btn small" data-dict="move">' + esc(t("general.data_change")) + "</button>" +
          '<button type="button" class="btn small" data-dict="reset">' + esc(t("general.data_default")) + "</button>" }) +
      '<div class="dict-progress">' + U.progressRow({ id: "data-move", title: t("general.data_moving"), cancel: false }) + "</div>"
    );
    return U.pageHead(p) +
      U.section(t("dictionary.card"), order) +
      U.section(t("backup.card"), backup) +
      U.section(label("general.data_location"), folder);
  }

  var root = null, last = null, movingJob = null;

  function update(view) {
    last = view;
    var d = view.dictionary;
    if (!root || !d) return;
    var path = root.querySelector("#dict-path"), hint = root.querySelector("#dict-hint");
    if (path) { path.textContent = d.folder.path; path.title = d.folder.path; }
    if (hint) { hint.textContent = U.msg(d.folder.hint); hint.classList.toggle("warn", !!d.folder.unavailable); }
    var busy = { clear: d.clearing, export: d.backupBusy, import: d.backupBusy, move: d.moving, reset: d.moving || !d.folder.chosen };
    root.querySelectorAll("[data-dict]").forEach(function (b) { b.disabled = !!busy[b.dataset.dict]; });
    // A move running (also one started before the page was opened again): its bar.
    if (d.moving && d.moveJob) {
      track(d.moveJob);
      var bar = moveBar();
      if (bar && bar.hidden) showMove({ done: d.moveDone, total: d.moveTotal });
    }
  }

  // ---- learning data
  function clear() {
    var s = split(t("dictionary.clear_confirm"));
    U.confirm(s[0], s[1], { ok: t("dictionary.clear_do"), danger: true }).then(function (yes) {
      if (!yes) return;
      B.call("lexicon.clear").then(function () { U.toast(t("dictionary.clear_done")); }, failed);
    });
  }

  // ---- backup (editor_backup.cc): apply first? -> plugins too? -> folder -> export -> open its folder?
  // The backup before an import never takes the model plugins (the import keeps this computer's).
  // -> the answer of C++, null when it was cancelled or failed
  function exportBackup(forImport, withPlugins) {
    return B.call("backup.export", { forImport: !!forImport, withPlugins: !!withPlugins }).then(function (r) {
      return r && r.path ? r : null;
    }, function (e) { failed(e); return null; });
  }
  // What was left out, a line for each reason; "" when nothing was.
  var PROBLEM_TEXTS = {
    broken: "backup.problem.broken",
    bad_lines: "backup.problem.bad_lines",
    in_use: "backup.problem.in_use",
    too_large: "backup.problem.too_large",
    no_room: "backup.problem.no_room",
    not_written: "backup.problem.not_written",
  };
  function leftOut(problems) {
    return Object.keys(PROBLEM_TEXTS).filter(function (reason) { return problems && problems[reason]; }).map(function (reason) {
      return named(t(PROBLEM_TEXTS[reason]), { names: problems[reason].join(lang() === "en-US" ? ", " : "、") });
    }).join("\n");
  }
  // Model plugins can be large: over 50 MB the export asks. -> true / false, null = cancelled
  var ASK_PLUGINS_BYTES = 50 * 1024 * 1024;
  function choosePlugins() {
    return B.call("backup.plugins").then(function (r) {
      if (!r || r.bytes <= ASK_PLUGINS_BYTES) return true;
      return ask(named(t("backup.plugins_size"), { size: r.size }), [
        { id: "with", text: t("backup.plugins_with"), primary: true },
        { id: "without", text: t("backup.plugins_without") },
        { id: "cancel", text: t("button.cancel") },
      ]).then(function (id) { return id === "with" ? true : id === "without" ? false : null; });
    }, function (e) { failed(e); return null; });
  }
  function exportFlow() {
    var go = function () {
      choosePlugins().then(function (withPlugins) {
        if (withPlugins === null) return null;
        return exportBackup(false, withPlugins);
      }).then(function (r) {
        if (!r) return;
        var problems = leftOut(r.problems);
        ask(named(t("backup.exported"), { path: r.path }) +
          (problems ? "\n\n" + t("backup.export_left_out") + "\n" + problems : ""), [
          { id: "open", text: t("backup.open_folder"), primary: true },
          { id: "close", text: t("backup.close") },
        ]).then(function (id) {
          if (id === "open") B.call("backup.reveal").catch(failed);
        });
      });
    };
    if (!last || !last.dirtyAny) return go();
    ask(t("backup.apply_first_sheet"), [
      { id: "apply", text: t("backup.apply_export"), primary: true },
      { id: "saved", text: t("backup.export_saved") },
      { id: "cancel", text: t("button.cancel") },
    ]).then(function (id) {
      if (id === "apply") App().apply().then(function (done) { if (done) go(); });
      else if (id === "saved") go();
    });
  }
  // pick -> what it is -> back up first? -> import -> the settings it brought (maybe another language)
  function importFlow() {
    B.call("backup.pick").then(function (r) {
      if (!r || r.cancelled) return;
      var s = split(named(t("backup.import_confirm"), { version: r.version, time: r.time, size: r.size }));
      U.confirm(s[0], s[1], { ok: t("backup.import_do") }).then(function (yes) {
        if (!yes) return;
        ask(t("backup.backup_first_sheet"), [
          { id: "yes", text: t("backup.backup_yes"), primary: true },
          { id: "no", text: t("backup.backup_skip") },
          { id: "cancel", text: t("button.cancel") },
        ]).then(function (id) {
          if (id === "cancel") return;
          var first = id === "yes" ? exportBackup(true) : Promise.resolve("skipped");
          first.then(function (done) {
            if (!done) return null;  // the backup was cancelled or failed: nothing imported
            var problems = leftOut(done.problems);
            if (!problems) return true;
            return ask(t("backup.backup_left_out") + "\n\n" + problems, [
              { id: "yes", text: t("backup.import_do"), primary: true },
              { id: "cancel", text: t("button.cancel") },
            ]).then(function (go) { return go === "yes"; });
          }).then(function (go) {
            if (go) B.call("backup.import").then(imported, failed);
          });
        });
      });
    }, failed);
  }
  function imported(r) {
    App().applyResult(r);
    B.call("uni.imported").then(window.ZhiyiModelCards.showResult).catch(function () {});
    // Items this computer had under the same name were kept; plugins wait to be allowed here.
    var done = r && r.skipped ? named(t("backup.imported_skipped"), { count: r.skipped }) : t("backup.imported");
    if (r && r.plugins) done += " " + t("backup.plugins_reconsent");
    var problems = leftOut(r && r.problems);
    if (!problems) {
      U.toast(done);
      return missingPacks(r);
    }
    ask(done + "\n\n" + t("backup.import_left_out") + "\n" + problems, [
      { id: "ok", text: t("button.ok"), primary: true },
    ]).then(function () { missingPacks(r); });
  }
  function missingPacks(r) {
    var missing = (r && r.packsMissing) || [];
    if (!missing.length) return;
    var name = function (code) { var s = t("lang." + code); return s === "lang." + code ? code : s; };
    var packs = missing.map(function (m) { return name(m.source) + " → " + name(m.target); }).join(lang() === "en-US" ? ", " : "、");
    ask(named(t("backup.packs_missing"), { packs: packs }), [
      { id: "go", text: t("backup.go_learning"), primary: true },
      { id: "later", text: t("backup.later") },
    ]).then(function (id) { if (id === "go") App().navigate("learning"); });
  }
  function lang() { return App().state().lang; }

  // ---- data folder (editor_data_folder.cc): pick -> checks in C++ -> questions -> move job
  function folderAnswer(r) {
    if (!r || r.state === "cancelled" || r.state === "same") return;
    if (r.state === "existing") {
      ask(r.text, [
        { id: "use", text: t("general.data_use_existing"), primary: true },
        { id: "replace", text: t("general.data_replace") },
        { id: "cancel", text: t("button.cancel") },
      ]).then(function (id) {
        if (id === "cancel") return;
        B.call("datadir.decide", { useExisting: id === "use" }).then(folderAnswer, failed);
      });
      return;
    }
    if (r.state === "confirm") {
      var s = split(r.text);
      U.confirm(s[0], s[1], { ok: t("general.data_move_do") }).then(function (yes) {
        if (!yes) return;
        // The edits are saved first (the server restarts with the moved data).
        var first = last && last.dirtyAny ? App().apply() : Promise.resolve(true);
        first.then(function (done) {
          if (!done) return;
          B.call("datadir.move").then(function (m) { if (m && m.job) track(m.job); }, failed);
        });
      });
    }
  }
  // The move's bar: looked up each time (the page may be rendered again while the job runs).
  function moveBar() { return root && root.querySelector('[data-progress="data-move"]'); }
  function showMove(d) {
    var bar = moveBar();
    if (!bar) return;
    bar.hidden = false;
    var track = bar.querySelector(".progress"), fill = bar.querySelector(".progress > i");
    var pct = d && d.total > 0 ? Math.min(100, 100 * d.done / d.total) : null;
    track.classList.toggle("indeterminate", pct === null);
    if (pct !== null) fill.style.width = pct + "%";
    var detail = bar.querySelector(".progress-detail");
    if (detail && d && d.status) detail.textContent = U.msg(d.status);
  }
  function track(job) {
    if (movingJob === job) return;
    movingJob = job;
    showMove(null);
    U.trackJob(job, null, {
      onProgress: showMove,
      onDone: function (ok, r) {
        movingJob = null;
        var bar = moveBar();
        if (bar) bar.hidden = true;
        if (!ok) { failed(r); return; }
        if (r && r.text) U.sheet(r.text, "", [{ id: "ok", text: t("button.ok"), primary: true }]);
        else U.toast(t("general.data_moved"));
      },
    });
  }

  function onClick(e) {
    var b = e.target.closest("[data-dict]");
    if (!b || b.disabled) return;
    var act = b.dataset.dict;
    if (act === "clear") clear();
    else if (act === "export") exportFlow();
    else if (act === "import") importFlow();
    else if (act === "move") B.call("datadir.pick").then(folderAnswer, failed);
    else if (act === "reset") B.call("datadir.reset").then(folderAnswer, failed);
  }
  function mount(el) {
    root = el;
    el.addEventListener("click", onClick);
  }
  function unmount() {
    if (root) root.removeEventListener("click", onClick);
    root = null;  // a running move keeps its listeners; they find the bar again when the page is back
  }

  // Settings search (search.js): one entry per row, `id` = the row's anchor (U.row({anchor})).
  var search = [
    { id: "learning", title: "dictionary.learning", desc: "dictionary.learning_hint", path: "engine.candidate_learning", keywords: "自学习 调频 记忆 词频 learning" },
    { id: "clear-learning", title: "dictionary.clear", keywords: "清除 删除 学习记录 重置 clear learning data" },
    { id: "backup", title: "backup.card", desc: "backup.hint", options: ["backup.export", "backup.import"], keywords: "备份 导出 导入 迁移 换电脑 重装 backup restore export import" },
    { id: "data-location", title: "general.data_location", desc: "general.data_hint", options: ["general.data_change", "general.data_default"], keywords: "数据位置 文件夹 目录 移动数据 data folder location" },
  ];

  window.ZhiyiPages.register({ id: "dictionary", render: render, update: update, mount: mount, unmount: unmount, search: search });
})();
