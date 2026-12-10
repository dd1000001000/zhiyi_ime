// The Update page (INVENTORY §3.12): the reminder switch, checking, downloading and starting the
// installer of the Win32 page (editor_update_panel.cc). The program does the work (update.h, in
// web_api_basic.cc): the page shows its state (view.update, event update.state), the download is
// a job with progress and cancel, the installer asks for administrator rights itself (UAC). The
// automatic check's reminder (the old task dialog) is a sheet over whatever page is shown.
(function () {
  "use strict";
  var U = window.ZhiyiUI;
  var B = window.ZhiyiBridge;
  var t = U.t, esc = U.esc, label = U.label, row = U.row;

  var upd = {};  // the program's update state: {busy, status, current, have, version, published, notes, done, total, job}
  var tracked = "";  // the download job the progress row follows

  function render(p) {
    var card = U.card(
      row({ anchor: "update-notify", title: esc(label("update.notify")), desc: esc(t("update.notify_hint")), ctl: U.sw("update.notify") }) +
      row({ anchor: "update-check", title: '<span id="upd-current"></span>', desc: '<span id="upd-status" aria-live="polite"></span>', descCls: "status-line",
        ctl: U.btn(t("update.check"), "update-check", ' id="upd-check"') }) +
      '<div class="sub" id="upd-new" hidden><div class="sub-panel upd-panel">' +
        '<div class="upd-head"><div class="upd-title" id="upd-title"></div>' +
          '<button type="button" class="link" data-act="update-release">' + esc(t("update.view_release")) +
          U.svg('<path d="M4.5 2.5h5v5M9.5 2.5 3 9"/>', "0 0 12 12") + "</button></div>" +
        '<div class="upd-notes" id="upd-notes"></div>' +
        '<div class="upd-foot"><div class="upd-hint">' + esc(t("update.install_hint")) + "</div>" +
          '<button type="button" class="btn btn-primary small" data-act="update-install" id="upd-install"></button></div>' +
        '<div class="upd-progress">' + U.progressRow({ id: "update", title: "", cancel: false }) + "</div>" +
      "</div></div>");
    return U.pageHead(p) + U.section("", card);  // no title: it would say the page's name again
  }

  function $(id) { return document.getElementById(id); }

  function paint() {
    if (!$("upd-current")) return;
    var busy = upd.busy || "none";
    $("upd-current").textContent = t("update.current", upd.current || "");
    $("upd-status").textContent = upd.status ? U.msg(upd.status) : "";
    $("upd-check").disabled = busy !== "none";
    var panel = $("upd-new");
    panel.hidden = !upd.have;
    if (!upd.have) return;
    $("upd-title").textContent = t("update.available", upd.version || "") + (upd.published ? " · " + upd.published : "");
    var notes = $("upd-notes");
    notes.textContent = upd.notes || t("update.no_notes");
    notes.classList.toggle("empty", !upd.notes);
    var install = $("upd-install");
    install.textContent = busy === "downloading" ? t("update.cancel") : t("update.install");
    install.classList.toggle("btn-primary", busy !== "downloading");
    install.disabled = busy === "checking";
    if (busy === "downloading" && upd.job && tracked !== upd.job) track(upd.job);
  }

  function track(job) {
    var rowEl = document.querySelector('#page [data-progress="update"]');
    if (!rowEl) return;
    tracked = job;
    U.trackJob(job, rowEl, {
      onProgress: function (d) {
        upd.done = d.done;
        upd.total = d.total;
        if (d.status) upd.status = d.status;
        var detail = rowEl.querySelector(".progress-detail");
        if (detail && d.status) detail.textContent = U.msg(d.status);
        var st = $("upd-status");
        if (st && d.status) st.textContent = U.msg(d.status);
      },
      onDone: function () { tracked = ""; },
    });
  }

  function install() {
    if (upd.busy === "downloading") {
      if (upd.job) B.call("job.cancel", { job: upd.job }).catch(function () {});
      return;
    }
    B.call("update.download").then(function (r) {
      upd = r.update || upd;
      paint();
    }).catch(function () {});
  }

  function update(view) {
    if (view && view.update) { upd = view.update; paint(); }
  }

  var root = null;
  function onClick(e) {
    var a = e.target.closest("[data-act]");
    if (!a) return;
    if (a.dataset.act === "update-check") {
      B.call("update.check").then(function (r) { if (r && r.update) { upd = r.update; paint(); } }).catch(function () {});
    } else if (a.dataset.act === "update-install") {
      install();
    } else if (a.dataset.act === "update-release") {
      B.call("about.openLink", { link: "release" }).catch(function (err) { U.toast((err && err.text) || t("about.open_failed"), "error"); });
    }
  }
  function mount(el) { root = el; tracked = ""; el.addEventListener("click", onClick); }
  function unmount() { if (root) root.removeEventListener("click", onClick); root = null; tracked = ""; }

  // The program's state changed (a check or a download ended, wherever the page is).
  B.on("update.state", function (d) {
    upd = d || upd;
    var v = window.ZhiyiApp && window.ZhiyiApp.view();
    if (v) v.update = upd;
    if (root) paint();
  });
  // The automatic check found a version the user did not skip: ask, in the page.
  B.on("update.prompt", function (d) {
    if (!d || !d.version) return;
    U.sheet(t("update.prompt_main", d.version, d.current || ""), d.notes || t("update.no_notes"), [
      { id: "install", text: t("update.install"), primary: true },
      { id: "skip", text: t("update.prompt_skip") },
      { id: "later", text: t("update.prompt_later") },
    ]).then(function (choice) {
      if (choice === "install") {
        window.ZhiyiApp.navigate("update");
        install();
      } else if (choice === "skip") {
        B.call("update.skip", { version: d.version }).catch(function () {});
      }
    });
  });

  // Settings search (search.js): one entry per row, `id` = the row's anchor (U.row({anchor})).
  var search = [
    { id: "update-notify", title: "update.notify", desc: "update.notify_hint", path: "update.notify", keywords: "自动更新 检查更新 提醒 update" },
    { id: "update-check", title: "update.check", options: ["update.install", "update.view_release"], keywords: "新版本 升级 下载 安装 upgrade version" },
  ];

  window.ZhiyiPages.register({ id: "update", render: render, update: update, mount: mount, unmount: unmount, search: search });
})();
