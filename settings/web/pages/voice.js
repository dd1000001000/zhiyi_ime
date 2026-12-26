// The Voice page (2026-12-10: dev/settings_models_pages/DESIGN.md 2.3; the Win32 window has no such page, its
// voice settings stay on its Models page): the voice.enable switch and what recognizes now, the voice key (the
// box moved here from the Keys page, with its mode), where the text while speaking is shown, the two built-in voice models (download, update, cancel,
// remove, "use this"; one download at a time) and the recognition settings shared by both models and the
// plugins (device, language, numbers). Everything is decided in C++ (settings/web_api_models.cc): the switch
// never changes the choice and a download never chooses (user decision, DESIGN section 8).
(function () {
  "use strict";
  var U = window.ZhiyiUI;
  var B = window.ZhiyiBridge;
  var C = window.ZhiyiModelCards;
  var t = U.t, esc = U.esc, label = U.label, row = U.row;
  function app() { return window.ZhiyiApp; }

  var boxes = window.ZhiyiKeyBoxes.create({
    page: "voice",
    slots: [{ slot: 4, path: "shortcuts.voice_input", title: "keys.voice" }],
    restore: [4],
    confirm: "voice.key_restore_confirm",
  });

  var root = null;
  var last = null;      // view.models
  var listeners = [];

  function render(p) {
    var keyCtl = boxes.box(4) + U.sel("voice.key_mode", "kbox-mode");
    var main = U.card(
      row({ anchor: "voice-enable", title: esc(t("voice.enable")), desc: esc(t("voice.enable_desc")), ctl: U.sw("voice.enable") }) +
      '<div class="sub-note vp-using" data-anchor="voice-using">' + C.using("voice") + "</div>" +
      row({ anchor: "voice-key", cls: "kbox-row", attrs: ' data-paths="shortcuts.voice_input voice.key_mode"', title: esc(label("voice.key")),
        desc: esc(t("voice.usage")) + boxes.note(4) + '<span class="vp-key-empty warn-text" id="vp-key-empty" hidden>' + esc(t("voice.key_empty")) + "</span>", ctl: keyCtl }) +
      row({ anchor: "voice-text-in-box", title: esc(t("voice.text_in_box")), desc: esc(t("voice.text_in_box_hint")), ctl: U.sw("voice.text_in_box") }) +
      U.block({ anchor: "voice-restore", cls: "toolbar" }, U.btn(t("keys.restore"), "voice-key-restore"))
    );
    var lineOf = function (i) {
      return '<div class="sub"><div class="sub-panel">' + C.head("vm" + i, "voice") + '<div class="sub-note" id="vm' + i + '-hint"></div></div></div>';
    };
    var models = U.card(
      U.block({ anchor: "voice-models" }, lineOf(0) + lineOf(1)) +
      U.block({ anchor: "voice-offline", cls: "sub-links" }, C.link(t("offline.link"), "offline-link") +
        '<span class="models-grow"></span>' + U.btn(t("offline.import"), "voice-import"))
    );
    var recognize = U.card(
      '<div class="sub-note vp-provided" id="vp-provided" hidden></div>' +
      row({ anchor: "voice-device", attrs: ' data-on="voice.device"', title: esc(label("voice.device")), desc: esc(t("voice.device_hint")), descAttrs: ' id="vp-device-hint"', ctl: U.sel("voice.device", "wide") }) +
      row({ anchor: "voice-language", attrs: ' data-on="voice.language"', title: esc(label("voice.language")), desc: esc(t("voice.language_hint")),
        ctl: U.seg("voice.language", [["auto", "voice.lang_auto"], ["zh", "voice.lang_zh"], ["en", "voice.lang_en"], ["yue", "voice.lang_yue"]]) }) +
      row({ anchor: "voice-itn", attrs: ' data-on="voice.itn"', title: esc(t("voice.itn")), desc: esc(t("voice.itn_hint")), ctl: U.sw("voice.itn") })
    );
    return U.pageHead(p) +
      U.section(t("voice.card"), main) +
      U.section(t("voice.card_builtin"), models, t("voice.card_builtin_hint")) +
      U.section(t("voice.card_recognize"), recognize);
  }

  function options(path, view) {
    if (path === "voice.key_mode") {
      return [["tap", "keys.voice_tap"], ["hold", "keys.voice_hold"]].map(function (o) { return { v: o[0], text: label(o[1]) }; });
    }
    var list = (view.options && view.options[path]) || [];
    return list.map(function (o) { return { v: o.v, text: o.text }; });
  }

  function update(view) {
    boxes.update(view);
    var m = view && view.models;
    if (!m || !root) return;
    last = m;
    C.paintUsing(root, m, "voice");
    var p = m.voice || {};
    // The key: empty by default (config.h): say so next to the box.
    var empty = root.querySelector("#vp-key-empty");
    var key = view.values && view.values["shortcuts.voice_input"];
    if (empty) empty.hidden = !!(key && key.kind !== "none");
    (m.voiceModels || []).forEach(function (vm, i) {
      var use = vm.canUse ? U.btn(t("voice.use_this"), "voice-use") : "";
      var name = vm.name + (vm.recommended ? t("voice.recommended") : "") + (vm.inUse ? " · " + t("voice.in_use") : "");
      C.paintHead(root, "vm" + i, { name: name, state: vm.state, dot: vm.dot, progress: vm.progress, action: vm.action, actionEnabled: vm.actionEnabled,
        remove: vm.remove, removeEnabled: vm.removeEnabled }, "voice" + i, use);
      // The buttons say which model they are for.
      var box = root.querySelector("#vm" + i + "-actions");
      if (box) box.querySelectorAll("[data-act]").forEach(function (b) { b.dataset.qwen = String(vm.qwen); });
      var hint = root.querySelector("#vm" + i + "-hint");
      var text = vm.hint + (vm.otherBusy ? " " + t("voice.other_busy") : "");
      if (hint && hint.textContent !== text) hint.textContent = text;
    });
    var provided = root.querySelector("#vp-provided");
    if (provided) { provided.textContent = p.provided || ""; provided.hidden = !p.provided; }
    var hint = root.querySelector("#vp-device-hint");
    if (hint) { hint.textContent = p.deviceHint || t("voice.device_hint"); hint.classList.toggle("warn-text", !!p.deviceWarn); }
    var imp = root.querySelector('[data-act="voice-import"]');
    if (imp) imp.disabled = !p.importEnabled;
  }

  function job() { return last && last.voice && last.voice.job; }

  function onClick(e) {
    var a = e.target.closest("[data-act]");
    if (!a || a.disabled) return;
    var qwen = a.dataset.qwen === "true";
    switch (a.dataset.act) {
      case "change-model": app().goTo("models", "model-voice"); break;
      case "voice-key-restore": boxes.restore(); break;
      case "offline-link": if (last) B.call("app.openUrl", { url: last.offlineUrl }).catch(function () {}); break;
      case "voice-import": C.importOffline("voice.importOffline"); break;
      case "voice-download": B.call("voice.download", { qwen: qwen }).then(C.showResult).catch(C.failed); break;
      case "voice-check": B.call("voice.check", { qwen: qwen }).then(C.showResult).catch(C.failed); break;
      case "voice-cancel": if (job()) B.call("job.cancel", { job: job() }).catch(function () {}); break;
      case "voice-use":
        // "Use this": only the choice (R7); the switch stays as it is.
        B.call("models.choose", { row: "voice", value: qwen ? "@qwen" : "@sensevoice" }).then(C.showResult).catch(C.failed);
        break;
      case "voice0-remove":
      case "voice1-remove":
        U.confirm(t("window.title"), t("voice.remove_model_confirm", a.closest(".sub-panel").querySelector(".model-name").textContent),
          { ok: t("learning.remove"), danger: true }).then(function (yes) {
          if (yes) B.call("voice.delete", { qwen: a.dataset.act === "voice1-remove" }).then(C.showResult).catch(C.failed);
        });
        break;
    }
  }

  // Download progress between the views.
  function onProgress(d) {
    if (!last || !d || !last.voice || last.voice.job !== d.job) return;
    var i = last.voice.jobQwen ? 1 : 0;
    C.setBar(root, "#vm" + i + "-bar", { done: d.done, total: d.total });
    var st = root && root.querySelector("#vm" + i + "-state");
    if (st && typeof d.text === "string") st.innerHTML = '<span class="dot"></span><span>' + esc(d.text) + "</span>";
  }
  // A download's end: the lists change, never the choice (section 8): say where to choose it.
  function onDone(d) {
    if (!last || !d || !last.voice || last.voice.job !== d.job) return;
    if (!d.ok) {
      if (d.error && d.error.code !== "cancelled" && d.error.text) U.toast(d.error.text, "error");
      return;
    }
    var r = d.result || {};
    if (!r.installed) return;
    var on = app().view().values["voice.enable"];
    // Section 8: the chosen model downloaded: only the switch may be left; another model while the choice
    // already serves: nothing to say (its line shows "use this").
    if (r.chosen) { if (!on) U.toast(t("models.downloaded_switch_on_only")); return; }
    if (last.rows && last.rows.voice && last.rows.voice.usable) return;
    U.sheet(t("window.title"), t("models.downloaded_choose") + (on ? "" : t("models.downloaded_switch_on")), [
      { id: "go", text: t("models.go"), primary: true },
      { id: "ok", text: t("button.ok") },
    ]).then(function (id) { if (id === "go") app().goTo("models", "model-voice"); });
  }
  function onActive(d) {
    if (d && d.active) B.call("models.state").then(function (r) { app().setView(r.view); }).catch(function () {});
  }
  function listen(type, fn) { B.on(type, fn); listeners.push([type, fn]); }

  function mount(el) {
    root = el;
    boxes.mount(el);
    el.addEventListener("click", onClick);
    listen("job.progress", onProgress);
    listen("job.done", onDone);
    listen("app.active", onActive);
    // The models and cards again (another program may have changed them).
    B.call("models.state").then(function (r) { if (root === el) app().setView(r.view); }).catch(function () {});
  }
  function unmount() {
    boxes.unmount();
    if (root) root.removeEventListener("click", onClick);
    listeners.forEach(function (l) { B.off(l[0], l[1]); });
    listeners = [];
    root = null;
    last = null;
  }

  // Settings search (search.js): one entry per row, `id` = the row's anchor (U.row({anchor})).
  var search = [
    { id: "voice-enable", title: "voice.enable", desc: "voice.enable_desc", path: "voice.enable", keywords: "语音输入 开关 打开 关闭 麦克风 voice input on off microphone" },
    { id: "voice-key", title: "voice.key", desc: "voice.usage", path: "voice.key_mode", options: ["keys.voice_tap", "keys.voice_hold"], keywords: "语音 快捷键 按键 说话 按住说话 voice key hotkey shortcut shortcuts.voice_input" },
    { id: "voice-text-in-box", title: "voice.text_in_box", desc: "voice.text_in_box_hint", path: "voice.text_in_box", keywords: "语音 实时 上屏 边说边出字 输入框 光标 语音条 voice live text streaming caret input box" },
    { id: "voice-models", title: "voice.card_builtin", desc: "voice.card_builtin_hint", options: ["models.row_sensevoice", "models.row_qwen", "learning.download", "voice.use_this"], keywords: "语音模型 下载 识别 SenseVoice Qwen ASR voice model download" },
    { id: "voice-offline", title: "offline.link", options: ["offline.import"], keywords: "离线包 离线 导入 语音 offline package import" },
    { id: "voice-device", title: "voice.device", desc: "voice.device_hint", path: "voice.device", keywords: "语音 显卡 GPU DirectML 设备 device" },
    { id: "voice-language", title: "voice.language", desc: "voice.language_hint", path: "voice.language", options: ["voice.lang_auto", "voice.lang_zh", "voice.lang_en", "voice.lang_yue"], keywords: "语音 粤语 普通话 英语 cantonese language" },
    { id: "voice-itn", title: "voice.itn", desc: "voice.itn_hint", path: "voice.itn", keywords: "语音 数字 阿拉伯数字 日期 numbers" },
  ];

  window.ZhiyiPages.register({ id: "voice", render: render, options: options, update: update, mount: mount, unmount: unmount, search: search });
})();
