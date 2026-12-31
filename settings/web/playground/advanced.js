// The Playground page's 高级模型: its sub-page with the switch, the model's files (download, update, remove,
// offline package), where it runs and its functions; a function's own sub-page is in `pages`. What the page shows is view.playground.uni (settings/web_api_uni.cc)
// and view.models.own (settings/web_api_models.cc: the functions' models). The card on the page and the way in and out: pages/playground.js.
(function () {
  "use strict";
  var U = window.ZhiyiUI;
  var B = window.ZhiyiBridge;
  var C = window.ZhiyiModelCards;
  var t = U.t, esc = U.esc;

  // The functions the user's own model can do: the row of view.models.own -> the function's switch.
  var OWN = {
    convert: "playground.uni.mixed", correct: "playground.uni.correct.enable", remember: "playground.uni.memory.model_access",
    advanced_rank: "playground.uni.choice.enable", advanced_next: "playground.uni.predict.enable",
  };

  // Their numbers of characters before the caret.
  var CONTEXT = {
    convert: "playground.uni.own_model.convert_chars", advanced_rank: "playground.uni.own_model.rank_chars",
    advanced_next: "playground.uni.own_model.next_chars",
  };

  function create(anchors) {
    var root = null, info = null, own = null;  // view.playground.uni, view.models.own
    var memory = window.ZhiyiMemory.create(anchors, functionRow, ownRow);
    var boxes = window.ZhiyiKeyBoxes.create({ page: "playground", slots: [
      { slot: 5, path: "shortcuts.correct", title: "keys.correct" },
      { slot: 6, path: "shortcuts.mixed", title: "playground.uni.mixed_key" },
    ], restore: [6], confirm: "keys.mixed_restore" });

    function html() {
      var model = '<span class="model-state" id="uni-state"></span>' +
        '<div class="progress" id="uni-bar" hidden role="progressbar" aria-valuemin="0" aria-valuemax="100"><i></i></div>';
      return U.card(
        U.row({ anchor: anchors.enable, title: esc(t("playground.uni.title")), desc: " ", descAttrs: ' id="uni-desc"', ctl: U.sw("playground.uni.enable") }) +
        U.row({ anchor: anchors.model, title: esc(t("playground.uni.model")), desc: " ", descAttrs: ' id="uni-model-desc"', ctl: U.seg("playground.uni.model", [["0.5b", "playground.uni.model_small"], ["1.7b", "playground.uni.model_large"]]) }) +
        U.row({ anchor: anchors.files, cls: "child", title: '<span id="uni-name"></span>', desc: model, ctl: '<div class="row-ctl" id="uni-actions"></div>' }) +
        U.block({ anchor: anchors.offline, cls: "sub-links uni-links" }, C.link(t("offline.link"), "uni-offline-link") +
          '<span class="models-grow"></span>' + U.btn(t("offline.import"), "uni-import")) +
        U.row({ anchor: anchors.device, title: esc(U.label("learning.translator_device")), desc: " ", descAttrs: ' id="uni-hint" aria-live="polite"', attrs: ' data-on="playground.uni.device"',
          ctl: U.sel("playground.uni.device", "wide") })) +
        U.section(t("playground.uni.functions"), U.card(
          functionRow("playground.uni.mixed", anchors.mixed, t("playground.uni.mixed"), t("playground.uni.mixed_desc"), "mixed") +
          U.row({ anchor: anchors.toggle, cls: "child kbox-row", attrs: ' data-paths="shortcuts.mixed" data-instead="uni-mixed" hidden',
            title: esc(t("playground.uni.mixed_key")), desc: esc(t("playground.uni.mixed_key_hint")) +
              '<span class="kbox-note warning" id="uni-mixed-key-issue" role="status"></span>' + boxes.note(6),
            ctl: boxes.box(6) + U.btn(t("keys.change"), "uni-change-mixed") + U.btn(t("keys.restore"), "uni-restore-mixed") }) + ownRow("convert") +
          functionRow("playground.uni.correct.enable", anchors.correct, t("playground.uni.correct"), t("playground.uni.correct_desc")) +
          U.collapsible("playground.uni.correct.enable", U.row({ anchor: anchors.shortcut, cls: "child kbox-row", attrs: ' data-paths="shortcuts.correct"',
            title: esc(t("playground.uni.correct_key")), desc: boxes.note(5), ctl: boxes.box(5) })) + ownRow("correct") +
          functionRow("playground.uni.memory.enable", anchors.memory, t("playground.uni.memory"), t("playground.uni.memory_desc"), "memory") +
          functionRow("playground.uni.choice.enable", anchors.choice, t("playground.uni.choice"), t("playground.uni.choice_desc")) + ownRow("advanced_rank") +
          functionRow("playground.uni.predict.enable", anchors.predict, t("playground.uni.predict"), t("playground.uni.predict_desc")) + ownRow("advanced_next")));
    }
    // › to a function's sub-page (pages/playground.js opens it).
    function opens(page, name) {
      var text = esc(t("input.open_settings", name));
      return '<button type="button" class="in-open" data-exp-open="' + page + '" aria-label="' + text + '" title="' + text + '"><span aria-hidden="true">›</span></button>';
    }
    // A function's row: its switch (or `ctl`), the hint of web_api_uni.cc after the description, › to its sub-page (`page`) when it
    // has one.
    function functionRow(path, anchor, title, desc, page, ctl) {
      return U.row({ anchor: anchor, title: esc(title), attrs: ' data-on="' + path + '"',
        desc: esc(desc) + '<span data-fn-hint="' + path + '"></span>', ctl: (ctl || U.sw(path)) + (page ? opens(page, title) : "") });
    }
    // Which model the function uses; shown when a plugin can do it. The page handles the choice itself (consent).
    function ownRow(name) {
      return U.row({ cls: "child uni-own", attrs: ' data-own-row="' + name + '" data-paths="plugins.' + name + '" hidden', title: esc(t("playground.uni.own_model")), desc: " ",
        ctl: U.sel("models.own-" + name).replace('data-path="models.own-' + name + '"', 'data-own="' + name + '"') +
          (CONTEXT[name] ? U.sel(CONTEXT[name], "ctx").replace(' aria-haspopup', ' aria-label="' + esc(t("models.context")) + '" aria-haspopup') : "") });
    }
    function paintOwn(name) {
      var r = own[name], can = info.functions[OWN[name]].choose && !window.ZhiyiApp.view().models.choosing;
      var item = r.items.filter(function (o) { return o.v === r.value; })[0];
      document.querySelectorAll('[data-own-row="' + name + '"]').forEach(function (el) {
        var sel = el.querySelector("[data-own]"), desc = el.querySelector(".row-desc");
        el.hidden = !r.shown;
        sel.querySelector(".val").textContent = item ? item.text : r.value;
        if (can) sel.removeAttribute("aria-disabled"); else sel.setAttribute("aria-disabled", "true");
        desc.textContent = r.note;
        desc.hidden = !r.note;
        var context = el.querySelector(".select.ctx");
        if (context) context.hidden = window.ZhiyiApp.view().enabled[CONTEXT[name]] === false;
      });
    }
    function chooseOwn(button) {
      var name = button.dataset.own, r = own[name];
      if (button.getAttribute("aria-disabled") === "true") return;
      if (U.menuOpenFor(button)) { U.closeMenu(false); return; }
      U.showMenu(button, r.items, r.value, function (v) {
        var item = r.items.filter(function (o) { return o.v === v; })[0];
        if (!item || item.gone || v === r.value) return;
        B.call("models.choose", { row: name, value: v }).then(C.showResult).catch(C.failed);
      });
    }

    // Over the document: a function's row may stand on another sub-page.
    function setFunctionHint(path, text, warn) {
      document.querySelectorAll('[data-fn-hint="' + path + '"]').forEach(function (el) {
        var shown = text ? " · " + text : "";
        if (el.textContent !== shown) el.textContent = shown;
        el.classList.toggle("warn-text", warn);
      });
    }

    // 混输's sub-page: how each script is typed in it. A method without its data is left out.
    function mixedHtml() {
      var input = window.ZhiyiApp.view().input;
      var hant = [["full", "input.m_pinyin"], ["zhuyin", "input.m_zhuyin"], ["jyutping", "input.m_jyutping"]]
        .filter(function (m) { return input.hantMissing.indexOf(m[0]) < 0; });
      return U.card(
        U.row({ anchor: anchors.hans, title: esc(t("mcp.short_zh_hans")), ctl: U.seg("methods.mixed.hans", [["full", "input.m_full"], ["shuangpin", "input.m_shuangpin"]]) }) +
        U.row({ anchor: anchors.en, title: esc(t("mcp.short_en")), ctl: U.sw("methods.mixed.en") }) +
        (input.hantReady ? U.row({ anchor: anchors.hant, title: esc(t("mcp.short_zh_hant")), ctl: U.seg("methods.mixed.hant", hant) }) : "") +
        U.row({ anchor: anchors.space, title: esc(t("playground.uni.mixed_space")), ctl: U.sw("methods.mixed.space") }) +
        U.row({ anchor: anchors.expand, title: esc(t("playground.uni.mixed_expand")), ctl: U.sw("methods.mixed.expand_on_down") }));
    }

    function update(view) {
      info = view.playground.uni;
      own = view.models.own;
      if (!root) return;
      var mixedIssue = root.querySelector("#uni-mixed-key-issue");
      mixedIssue.closest(".row").hidden = !view.values["playground.uni.mixed"];
      mixedIssue.textContent = view.input.mixedKeyIssue ? t(view.input.mixedKeyIssue) : "";
      boxes.update(view);
      document.getElementById("exp-uni-d").textContent = root.querySelector("#uni-desc").textContent = info.desc;
      root.querySelector("#uni-model-desc").textContent = info.modelDesc;
      root.querySelector("#uni-name").textContent = info.modelName;
      C.paintHead(root, "uni", info, "uni");
      var hint = root.querySelector("#uni-hint");
      if (hint.textContent !== info.hint) hint.textContent = info.hint;
      hint.hidden = !info.hint;
      hint.classList.toggle("warn-text", info.hintWarn);
      root.querySelector('[data-act="uni-import"]').disabled = !info.importEnabled;
      Object.keys(info.functions).forEach(function (path) { setFunctionHint(path, info.functions[path].hint, info.functions[path].warn); });
      Object.keys(OWN).forEach(function (name) {
        paintOwn(name);
        if (own[name].problem && !info.functions[OWN[name]].hint) setFunctionHint(OWN[name], own[name].problem, true);
      });
    }

    // job.progress: the bar and the text, without a whole view.
    function onProgress(d) {
      if (!info || !info.job || info.job !== d.job) return;
      C.setBar(root, "#uni-bar", d);
      root.querySelector("#uni-state").lastElementChild.textContent = d.text;
      if (info.jobFunction) setFunctionHint(info.jobFunction, d.text, false);
    }
    // The row says why too; the sub-page may be closed by now.
    function onDone(d) {
      if (info && info.job && info.job === d.job && !d.ok && d.error.code !== "cancelled") U.toast(d.error.text, "error");
    }

    // The files, the cards and the plugins again: another program may have changed them.
    function refresh() {
      B.call("models.state").then(C.showResult).catch(function () {});
      B.call("uni.state").then(C.showResult).catch(function () {});
    }
    function onActive(d) { if (d && d.active && (!root.hidden || memoryShown())) refresh(); }
    function memoryShown() { return !document.querySelector('[data-exp-page="memory"]').hidden; }

    function call(type) { B.call(type).then(C.showResult).catch(C.failed); }
    function onClick(e) {
      var b = e.target.closest("[data-act]");
      if (!b || b.disabled) return;
      switch (b.dataset.act) {
        case "uni-change-mixed": boxes.edit(6); return;
        case "uni-restore-mixed": boxes.restore(); return;
        case "uni-download": call("uni.download"); return;
        case "uni-check": call("uni.check"); return;
        case "uni-cancel": B.call("job.cancel", { job: info.job }).catch(function () {}); return;
        case "uni-remove":
          U.confirm(t("window.title"), t("playground.uni.remove_confirm", info.modelName), { ok: t("learning.remove"), danger: true }).then(function (yes) {
            if (yes) call("uni.remove");
          });
          return;
        case "uni-offline-link": B.call("app.openUrl", { url: window.ZhiyiApp.view().models.offlineUrl }).catch(C.failed); return;
        case "uni-import": C.importOffline("uni.importOffline"); return;
      }
    }

    // Over the document, as setFunctionHint.
    function onOwn(e) {
      var sel = e.target.closest("[data-own]");
      if (sel) chooseOwn(sel);
    }

    function mount(el) {
      root = el;
      document.addEventListener("click", onOwn);
      root.addEventListener("click", onClick);
      boxes.mount(root);
      B.on("job.progress", onProgress);
      B.on("job.done", onDone);
      B.on("app.active", onActive);
    }
    function unmount() {
      boxes.unmount();
      document.removeEventListener("click", onOwn);
      root.removeEventListener("click", onClick);
      B.off("job.progress", onProgress);
      B.off("job.done", onDone);
      B.off("app.active", onActive);
      root = null;
    }

    return {
      id: "uni", icon: '<rect x="6.5" y="6.5" width="11" height="11" rx="2.5"/><path d="M9.5 3v3.5M14.5 3v3.5M9.5 17.5V21M14.5 17.5V21M3 9.5h3.5M3 14.5h3.5M17.5 9.5H21M17.5 14.5H21"/>',
      title: "playground.uni.title", desc: "playground.uni.desc", path: "playground.uni.enable",
      page: true, back: "playground.uni.back", opened: refresh,
      anchor: anchors.enable, html: html, mount: mount, unmount: unmount, update: update,
      pages: [{ id: "mixed", title: "playground.uni.mixed", back: "playground.uni.mixed_back", anchor: anchors.hans, html: mixedHtml,
        reveal: function (anchor) { return [anchors.hans, anchors.en, anchors.hant, anchors.space, anchors.expand].indexOf(anchor) >= 0; } }, memory],
      reveal: function (anchor) { return [anchors.enable, anchors.model, anchors.files, anchors.offline, anchors.device, anchors.mixed, anchors.toggle, anchors.correct, anchors.shortcut, anchors.memory, anchors.choice, anchors.predict].indexOf(anchor) >= 0; },
      options: function (path, view) {
        return path.indexOf("playground.uni.") !== 0 || !view.options[path] ? null
          : view.options[path].map(function (o) { return { v: o.v, text: o.text }; });
      },
    };
  }

  window.ZhiyiAdvanced = { create: create };
})();
