// The built-in models' cards and the "now using" lines, shared by the Learning page (the translator), the
// Voice page (SenseVoice-Small, Qwen3-ASR) and the General page (2026-12-10: dev/settings_models_pages/
// DESIGN.md 2.1-2.3). The states come from view.models (settings/web_api_models.cc translator_view,
// voice_model_view, rows, using); the pages send what the user did.
//
//   C.head(prefix, kind)                   a model's line: icon, name, state, progress bar, buttons
//   C.paintHead(root, prefix, panel, act)  fills it from a panel of view.models ({name, state, dot, progress,
//                                          action, actionEnabled, remove, removeEnabled}); `act` prefixes the
//                                          remove button's data-act ("mt" -> "mt-remove")
//   C.setBar(root, sel, progress)          a progress bar from {done, total}
//   C.using(row) -> html; C.paintUsing(root, m, row)  "Now using: X [Change model]" + the row's hints
//   C.importOffline(type, onJob)           the offline import with its "older version" question
//   C.showResult(r) / C.failed(e)          an answer's view, error sheet or note toast
(function () {
  "use strict";
  var U = window.ZhiyiUI;
  var B = window.ZhiyiBridge;
  var t = U.t, esc = U.esc;

  var ICON = {
    translate: '<path d="M3.5 5.5h9M8 3.5v2M5.5 5.5c.6 3 2.6 5.3 5.5 6.5M10.5 5.5c-.7 3.2-2.8 5.7-6 7"/><path d="m11.5 20 3.8-9 3.8 9M12.8 17h5"/>',
    mic: '<rect x="9" y="3.5" width="6" height="10.5" rx="3"/><path d="M5.8 11.2a6.2 6.2 0 0 0 12.4 0M12 17.5v3"/>',
    ext: '<path d="M4 2.5h5.5V8M9.5 2.5 3 9"/>',
  };
  function app() { return window.ZhiyiApp; }

  function link(text, act, extra) {
    return '<button type="button" class="link" data-act="' + act + '"' + (extra || "") + ">" + esc(text) + U.svg(ICON.ext, "0 0 12 12") + "</button>";
  }

  function head(prefix, kind) {
    return '<div class="model-head"><span class="model-icon' + (kind === "mt" ? "" : " voice") + '">' + U.svg(kind === "mt" ? ICON.translate : ICON.mic) + "</span>" +
      '<div class="model-meta"><div class="model-name" id="' + prefix + '-name"></div><div class="model-state" id="' + prefix + '-state"></div>' +
      '<div class="progress" id="' + prefix + '-bar" hidden role="progressbar" aria-valuemin="0" aria-valuemax="100"><i></i></div></div>' +
      '<div class="row-ctl" id="' + prefix + '-actions"></div></div>';
  }

  function stateHtml(panel) {
    return (panel.dot ? '<span class="dot ' + panel.dot + '"></span>' : '<span class="dot"></span>') + "<span>" + esc(panel.state || "") + "</span>";
  }

  function setBar(root, sel, progress) {
    var bar = root && root.querySelector(sel);
    if (!bar) return;
    bar.hidden = !progress;
    if (!progress) return;
    var pct = progress.total > 0 ? Math.min(100, 100 * progress.done / progress.total) : null;
    bar.classList.toggle("indeterminate", pct === null);
    bar.querySelector("i").style.width = (pct === null ? 30 : pct) + "%";
    if (pct !== null) bar.setAttribute("aria-valuenow", String(Math.round(pct)));
  }

  // extra: more buttons' html after the action (the Voice page's "use this").
  function paintHead(root, prefix, panel, act, extra) {
    if (!root || !panel) return;
    var name = root.querySelector("#" + prefix + "-name");
    if (name && panel.name !== undefined && name.textContent !== panel.name) name.textContent = panel.name;
    var st = root.querySelector("#" + prefix + "-state");
    if (st) { var h = stateHtml(panel); if (st.innerHTML !== h) st.innerHTML = h; }
    setBar(root, "#" + prefix + "-bar", panel.progress);
    var box = root.querySelector("#" + prefix + "-actions");
    if (!box) return;
    var html = (extra || "") + (panel.action ? U.btn(panel.action.text, panel.action.act) : "") +
      (panel.remove ? '<button type="button" class="btn small danger" data-act="' + act + '-remove">' + esc(t("learning.remove")) + "</button>" : "");
    if (box.innerHTML !== html) box.innerHTML = html;
    var a = panel.action && box.querySelector('[data-act="' + panel.action.act + '"]');
    if (a) a.disabled = !(panel.actionEnabled || /cancel$/.test(panel.action.act));
    var rm = box.querySelector('[data-act="' + act + '-remove"]');
    if (rm) rm.disabled = !panel.removeEnabled;
  }

  // ---- "Now using: X [Change model]" and what the row cannot do (3.1, 3.2)
  function using(rowName) {
    return '<div class="mc-using" data-using="' + rowName + '"><span class="mc-using-text"></span>' +
      '<button type="button" class="btn small" data-act="change-model" data-row="' + rowName + '">' + esc(t("models.change_model")) + "</button></div>" +
      '<div class="mc-hint" data-using-hint="' + rowName + '" hidden></div>';
  }
  function paintUsing(root, m, rowName) {
    var box = root && root.querySelector('[data-using="' + rowName + '"]');
    if (!box || !m || !m.rows || !m.rows[rowName]) return;
    var r = m.rows[rowName];
    var text = r.gone ? t("models.now_using", r.text) + t("models.missing_mark")
      : r.notChosen ? t("models.now_using", r.text) + t("models.not_downloaded_mark")
      : t("models.now_using", r.text);
    var span = box.querySelector(".mc-using-text");
    if (span.textContent !== text) span.textContent = text;
    var hint = root.querySelector('[data-using-hint="' + rowName + '"]');
    if (!hint) return;
    var parts = [];
    var mt = rowName === "translate";
    if (r.gone) parts.push(t("models.gone_hint"));
    else if (!r.usable && !r.usableCount) parts.push(t(mt ? "models.need_download_translate" : "models.need_download_voice"));
    else if (!r.usable) parts.push(t("models.builtin_not_downloaded"));
    if (r.plugin && !r.gone) parts.push(t(mt ? "models.plugin_private_translate" : "models.plugin_private_voice"));
    var html = parts.map(function (p) { return "<div>" + esc(p) + "</div>"; }).join("");
    if (hint.innerHTML !== html) hint.innerHTML = html;
    hint.hidden = !parts.length;
  }

  function showResult(r) {
    if (!r) return;
    if (r.view) app().setView(r.view);
    if (r.error) U.sheet(t("window.title"), r.error, [{ id: "ok", text: t("button.ok"), primary: true }]);
    else if (r.note) U.toast(r.note);
  }
  function failed(e) {
    if (e && e.code === "busy") return;
    U.toast((e && e.text) || t("web.invalid_value"), "error");
  }

  // type: translator.importOffline / voice.importOffline / learning.importOffline; onAnswer(r) sees every
  // answer first (a language pack import's job).
  function importOffline(type, onAnswer, confirmed) {
    B.call(type, confirmed ? { confirmed: true } : {}).then(function (r) {
      if (onAnswer && onAnswer(r)) return;
      if (r && r.confirm) {
        // The "older version" question; the answer goes to the model's own import (the file is kept there).
        var again = type === "learning.importOffline" ? "translator.importOffline" : type;
        return U.confirm(t("window.title"), r.confirm).then(function (yes) { if (yes) importOffline(again, onAnswer, true); });
      }
      showResult(r);
    }).catch(failed);
  }

  window.ZhiyiModelCards = {
    ICON: ICON, link: link, head: head, paintHead: paintHead, setBar: setBar, using: using, paintUsing: paintUsing,
    showResult: showResult, failed: failed, importOffline: importOffline,
  };
})();
