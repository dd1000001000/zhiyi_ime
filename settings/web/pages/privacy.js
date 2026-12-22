// The Privacy page (INVENTORY §3.11): the experience program, collecting input, the local records
// of the Win32 page (editor_privacy_panel.cc), same config keys (basic_view_model.cc), and the
// diagnostic log's switch. Turning on input collection asks first, in the page; deleting the
// records too. How a page module is written: the top of ui.js.
(function () {
  "use strict";
  var U = window.ZhiyiUI;
  var B = window.ZhiyiBridge;
  var t = U.t, esc = U.esc, label = U.label, row = U.row;

  var COLLECT = "privacy.collect_input";

  function render(p) {
    // Input collection is the page's own switch: turning it on asks first.
    var collect = '<button class="switch" type="button" role="switch" data-privacy-collect aria-checked="false" aria-label="' +
      esc(label(COLLECT)) + '"></button>';
    var program = U.card(
      row({ anchor: "experience", title: esc(label("privacy.experience")), desc: esc(t("privacy.what")), ctl: U.sw("privacy.experience_program") }) +
      row({ anchor: "collect-input", title: esc(label(COLLECT)), desc: esc(t("privacy.input_what")), ctl: collect }));
    // Issue #78: the Profile page's counts. Off keeps them; the button clears them.
    var profile = U.card(
      row({ anchor: "profile-stats", title: esc(label("profile.enabled")), desc: esc(t("privacy.profile_what")),
        ctl: '<button type="button" class="btn small danger" data-act="profile-clear">' + esc(t("privacy.clear_profile")) + "</button>" + U.sw("profile.enabled") }));
    // The section says "Records"; the row says where they stay (no second "Records").
    var records = U.card(
      row({ anchor: "diagnostic-log", title: esc(label("privacy.trace")), desc: esc(t("privacy.trace_what")), ctl: U.sw("diagnostics.trace_mode") }) +
      row({ anchor: "records", title: esc(t("privacy.local")),
        desc: '<button type="button" class="link" data-act="privacy-doc">' + esc(t("privacy.doc_link")) +
        U.svg('<path d="M4.5 2.5h5v5M9.5 2.5 3 9"/>', "0 0 12 12") + "</button>",
        ctl: U.btn(t("privacy.open_logs"), "privacy-open-logs") + '<button type="button" class="btn small danger" data-act="privacy-delete-logs">' + esc(t("privacy.delete_logs")) + "</button>" }));
    return U.pageHead(p) + U.section(t("privacy.card_program"), program) + U.section(t("privacy.card_profile"), profile) +
      U.section(t("privacy.card_records"), records);
  }

  function update(view) {
    var el = document.querySelector("#page [data-privacy-collect]");
    if (el) el.setAttribute("aria-checked", String(!!(view.values && view.values[COLLECT])));
  }

  function failed(e, key) { U.toast((e && e.text) || t(key), "error"); }

  var root = null;
  function onClick(e) {
    var sw = e.target.closest("[data-privacy-collect]");
    if (sw) {
      var on = !(window.ZhiyiApp.view().values || {})[COLLECT];
      if (!on) { window.ZhiyiApp.setValue(COLLECT, false); return; }
      // As the Win32 page: yes also joins the program; no leaves it unchecked (and is the default).
      U.confirm(label(COLLECT), t("privacy.input_confirm"), { focusCancel: true }).then(function (yes) {
        if (yes) window.ZhiyiApp.setValue(COLLECT, true);
      });
      return;
    }
    var a = e.target.closest("[data-act]");
    if (!a) return;
    if (a.dataset.act === "privacy-open-logs") {
      B.call("privacy.openLogs").catch(function (err) { failed(err, "web.open_failed"); });
    } else if (a.dataset.act === "privacy-delete-logs") {
      U.confirm(t("privacy.delete_logs"), t("privacy.delete_confirm"), { danger: true, ok: t("privacy.delete_logs") }).then(function (yes) {
        if (!yes) return;
        B.call("privacy.deleteLogs").then(function () { U.toast(t("privacy.deleted")); }, function (err) { failed(err, "privacy.delete_failed"); });
      });
    } else if (a.dataset.act === "profile-clear") {
      U.confirm(t("privacy.clear_profile"), t("privacy.clear_profile_confirm"), { danger: true, ok: t("privacy.clear_profile") }).then(function (yes) {
        if (!yes) return;
        B.call("profile.clear").then(function () { U.toast(t("privacy.profile_cleared")); }, function (err) { failed(err, "web.invalid_value"); });
      });
    } else if (a.dataset.act === "privacy-doc") {
      B.call("about.openLink", { link: "privacy_doc" }).catch(function (err) { failed(err, "about.open_failed"); });
    }
  }
  function mount(el) { root = el; el.addEventListener("click", onClick); }
  function unmount() { if (root) root.removeEventListener("click", onClick); root = null; }

  // Settings search (search.js): one entry per row, `id` = the row's anchor (U.row({anchor})).
  var search = [
    { id: "experience", title: "privacy.experience", desc: "privacy.what", path: "privacy.experience_program", keywords: "体验改进 统计 隐私 telemetry" },
    { id: "collect-input", title: "privacy.collect_input", desc: "privacy.input_what", path: "privacy.collect_input", keywords: "收集 输入 记录 隐私" },
    { id: "profile-stats", title: "profile.enabled", desc: "privacy.profile_what", path: "profile.enabled", options: ["privacy.clear_profile"], keywords: "个人主页 统计 打字数 清除 profile" },
    { id: "diagnostic-log", title: "privacy.trace", desc: "privacy.trace_what", path: "diagnostics.trace_mode", keywords: "诊断 日志 调试 排查 问题 diagnostic trace debug log" },
    { id: "records", title: "privacy.card_records", desc: "privacy.local", options: ["privacy.open_logs", "privacy.delete_logs", "privacy.doc_link"], keywords: "日志 记录 删除 log" },
  ];

  window.ZhiyiPages.register({ id: "privacy", render: render, update: update, mount: mount, unmount: unmount, search: search });
})();
