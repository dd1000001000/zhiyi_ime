// The Models page (INVENTORY §3.9; the approved prototype's layout): which model serves 选词 / 组句 / 联想 /
// 翻译 / 语音 and how much text before the caret each gets, the built-in translator and voice models under
// their rows (state, download with progress and cancel, update, uninstall, device, language, numbers, the
// voice key, offline packages), and the installed plugins. Everything is decided in C++
// (settings/web_api_models.cc): the page draws the view and sends what the user did. Plugin consent and the
// voice confirmation stay native dialogs (the host opens them); the rest asks in the page.
(function () {
  "use strict";
  var U = window.ZhiyiUI;
  var B = window.ZhiyiBridge;
  var t = U.t, esc = U.esc, label = U.label, row = U.row;

  var ROWS = ["rank", "compose", "next", "translate", "voice"];
  var CTX = { rank: "context.rank", compose: "context.compose", next: "context.next", translate: "context.translate" };
  var JUMPS = [["sec-use", "models.card_use"], ["sec-translate", "models.translate"], ["sec-voice", "models.voice"], ["sec-installed", "models.card_installed"]];
  var ICON = {
    translate: '<path d="M3.5 5.5h9M8 3.5v2M5.5 5.5c.6 3 2.6 5.3 5.5 6.5M10.5 5.5c-.7 3.2-2.8 5.7-6 7"/><path d="m11.5 20 3.8-9 3.8 9M12.8 17h5"/>',
    mic: '<rect x="9" y="3.5" width="6" height="10.5" rx="3"/><path d="M5.8 11.2a6.2 6.2 0 0 0 12.4 0M12 17.5v3"/>',
    info: '<circle cx="12" cy="12" r="8.5"/><path d="M12 11v5"/><path d="M12 7.9h0" stroke-width="2.4"/>',
    ext: '<path d="M4 2.5h5.5V8M9.5 2.5 3 9"/>',
  };

  var pageEl = null;
  var content = null;
  var last = null;          // view.models of the last view
  var privacyOpen = false;
  var collisionAsked = "";  // the import whose "already installed" question is open or answered
  var listeners = [];

  function M(view) { return (view && view.models) || null; }
  function $(sel) { return pageEl ? pageEl.querySelector(sel) : null; }
  function $$(sel) { return pageEl ? Array.prototype.slice.call(pageEl.querySelectorAll(sel)) : []; }
  function app() { return window.ZhiyiApp; }

  // ---------------------------------------------------------------- building blocks
  // A row's model list: a select the page handles itself (consent, downloads), not a data-path one.
  function rowSel(name, wide) {
    return U.sel("models.row-" + name, wide ? "wide" : "").replace('data-path="models.row-' + name + '"', 'data-mrow="' + name + '"');
  }
  function num(name) {
    return '<label class="num"><span class="num-label">' + esc(t("models.context")) + '</span><input type="text" inputmode="numeric" maxlength="6" data-ctx="' +
      CTX[name] + '" aria-label="' + esc(t("models." + name) + " " + t("models.context")) + '"><span class="num-unit">' + esc(t("models.context_unit")) + "</span></label>";
  }
  function link(text, act) {
    return '<button type="button" class="link" data-act="' + act + '">' + esc(text) + U.svg(ICON.ext, "0 0 12 12") + "</button>";
  }
  // No blue buttons in the page (they are the footer's OK and the drawers' and sheets' own); red for deleting.
  function danger(text, act) {
    return '<button type="button" class="btn small danger" data-act="' + act + '">' + esc(text) + "</button>";
  }
  function block(o, inner) { return '<div data-anchor="' + esc(o.anchor) + '"' + (o.cls ? ' class="' + o.cls + '"' : "") + ">" + inner + "</div>"; }
  function foot(o) {
    return '<div class="card-foot ' + (o.cls || "") + '"' + (o.anchor ? ' data-anchor="' + esc(o.anchor) + '"' : "") + (o.id ? ' id="' + o.id + '"' : "") + ">" + (o.html || "") + "</div>";
  }
  function section(id, title, desc, body) {
    return '<section class="section" id="' + id + '"><h2 class="section-title">' + esc(title) + "</h2>" +
      (desc ? '<p class="section-desc">' + esc(desc) + "</p>" : "") + body + "</section>";
  }
  function chips() {
    return JUMPS.map(function (j, i) {
      return '<button type="button" class="chip' + (i === 0 ? " on" : "") + '" data-jump="' + j[0] + '">' + esc(t(j[1])) + "</button>";
    }).join("");
  }
  function modelHead(kind) {
    var p = kind === "mt" ? "mt" : "vo";
    return '<div class="model-head"><span class="model-icon' + (kind === "mt" ? "" : " voice") + '">' + U.svg(kind === "mt" ? ICON.translate : ICON.mic) + "</span>" +
      '<div class="model-meta"><div class="model-name" id="' + p + '-name"></div><div class="model-state" id="' + p + '-state"></div>' +
      '<div class="progress" id="' + p + '-bar" hidden role="progressbar" aria-valuemin="0" aria-valuemax="100"><i></i></div></div>' +
      '<div class="row-ctl" id="' + p + '-actions"></div></div>';
  }
  function offlineLinks(kind, o) {
    return '<div class="sub-links"' + (o && o.anchor ? ' data-anchor="' + o.anchor + '"' : "") + ">" + link(t("offline.link"), "offline-link") +
      '<span class="models-grow"></span>' + U.btn(t("offline.import"), kind + "-import") + "</div>";
  }

  // ---------------------------------------------------------------- the page
  function render(p) {
    var privacy = U.card('<div class="callout"><span class="callout-icon">' + U.svg(ICON.info) + "</span><div>" +
      '<div class="callout-text' + (privacyOpen ? "" : " clamp") + '" id="privacy-text">' + esc(t("models.privacy")) + "</div>" +
      '<div class="callout-actions"><button type="button" class="link" data-act="privacy" aria-expanded="' + privacyOpen + '">' +
      esc(t(privacyOpen ? "web.show_less" : "web.show_more")) + "</button>" + link(t("plugins.doc_link"), "doc-link") + "</div></div></div>");
    var ctxRow = function (name, o) {
      return row({ anchor: o.anchor, title: esc(t("models." + name)), desc: esc(t("models." + name + "_hint")), descAttrs: ' id="desc-' + name + '"', ctl: rowSel(name) + num(name) });
    };
    var translator = '<div class="collapsible closed" id="mt-wrap"><div class="inner"><div class="sub"><div class="sub-panel">' + modelHead("mt") +
      '<div class="sub-note" id="mt-provided" hidden></div>' +
      row({ anchor: "translator-device", attrs: ' data-on="learning.translator_device"', title: esc(label("learning.translator_device")), desc: esc(t("learning.translator_hint")), descAttrs: ' id="mt-hint"', ctl: U.sel("learning.translator_device", "wide") }) +
      offlineLinks("mt", { anchor: "translator-offline" }) + "</div></div></div></div>";
    var voice = '<div class="collapsible closed" id="vo-wrap"><div class="inner"><div class="sub"><div class="sub-panel">' + modelHead("voice") +
      '<div class="sub-note" id="vo-model-hint"></div>' +
      row({ anchor: "voice-device", attrs: ' data-on="voice.device"', title: esc(label("voice.device")), desc: esc(t("voice.device_hint")), descAttrs: ' id="vo-device-hint"', ctl: U.sel("voice.device", "wide") }) +
      row({ anchor: "voice-language", attrs: ' data-on="voice.language"', title: esc(label("voice.language")), ctl: U.seg("voice.language", [["auto", "voice.lang_auto"], ["zh", "voice.lang_zh"], ["en", "voice.lang_en"], ["yue", "voice.lang_yue"]]) }) +
      row({ anchor: "voice-itn", attrs: ' data-on="voice.itn"', title: esc(t("voice.itn")), ctl: U.sw("voice.itn") }) +
      row({ anchor: "voice-key", title: esc(label("voice.key")), desc: esc(t("voice.usage")),
        ctl: '<span class="keycaps" id="vo-key"></span>' + U.btn(t("voice.key_set"), "goto-keys") }) +
      offlineLinks("voice") + "</div></div></div></div>";
    var use = U.card(
      ctxRow("rank", { anchor: "model-rank" }) + ctxRow("compose", { anchor: "model-compose" }) + ctxRow("next", { anchor: "model-next" }) +
      row({ anchor: "model-translate", attrs: ' id="sec-translate" data-paths="plugins.translate models.translate"', title: esc(t("models.translate")), desc: esc(t("models.translate_hint")), descAttrs: ' id="desc-translate"',
        ctl: rowSel("translate", true) + num("translate") }) + translator +
      row({ anchor: "model-voice", attrs: ' id="sec-voice" data-paths="plugins.voice models.voice"', title: esc(t("models.voice")), desc: esc(t("models.voice_hint")), ctl: rowSel("voice", true) }) + voice +
      foot({ anchor: "model-context", html: U.nobreak(esc(t("models.context_hint"))) + '<span class="models-restart" id="ctx-restart" hidden> ' + esc(t("models.context_restart")) + "</span>" }) +
      foot({ id: "fallback", cls: "models-fallback" })
    );
    var installed = U.card('<div class="models-table-wrap"><table class="table models-table" aria-label="' + esc(t("models.card_installed")) + '"><thead><tr><th>' +
      esc(t("models.col_name")) + "</th><th>" + esc(t("models.col_caps")) + "</th><th>" + esc(t("models.col_used")) + '</th></tr></thead><tbody id="plugin-rows"></tbody></table></div>' +
      '<div class="models-progress">' + U.progressRow({ id: "plugin-import", title: t("models.importing"), cancel: false }) + "</div>" +
      block({ anchor: "installed-models", cls: "toolbar" }, U.btn(t("models.import"), "plugin-import") + danger(t("models.delete"), "plugin-delete") +
      U.btn(t("plugins.reload"), "plugin-reload") + U.btn(t("plugins.open_folder"), "plugin-folder") + U.btn(t("plugins.open_data_folder"), "plugin-data") +
      U.btn(t("models.confirm_voice"), "plugin-voice-ack", " hidden")) +
      foot({ id: "plugin-status", cls: "models-status" }) + foot({ id: "plugin-note", cls: "models-note" }));
    return U.pageHead(p) + '<div class="anchors" id="model-jumps">' + chips() + "</div>" +
      section("sec-privacy", t("models.card"), "", block({ anchor: "models-privacy" }, privacy)) +
      section("sec-use", t("models.card_use"), t("models.use_hint"), use) +
      section("sec-installed", t("models.card_installed"), t("models.installed_hint"), installed);
  }

  // The device lists come from the host (view.options).
  function options(path, view) {
    var list = (view.options && view.options[path]) || [];
    return list.map(function (o) { return { v: o.v, text: o.text }; });
  }

  // ---------------------------------------------------------------- view -> page
  function setText(sel, text) { var el = $(sel); if (el && el.textContent !== text) el.textContent = text; }
  function setBusyButton(btn, on) { if (btn) btn.disabled = !on; }

  function itemOf(r, v) {
    var found = null;
    (r.items || []).forEach(function (o) { if (!o.sep && o.v === v) found = o; });
    return found;
  }

  function update(view) {
    var m = M(view);
    if (!m || !pageEl) return;
    last = m;
    ROWS.forEach(function (name) {
      var r = m.rows[name];
      var sel = $('[data-mrow="' + name + '"]');
      if (!r || !sel) return;
      var it = itemOf(r, r.value);
      sel.querySelector(".val").textContent = it ? it.text : "";
      sel.title = it && it.sub ? it.text + " · " + it.sub : "";
      if (m.choosing) sel.setAttribute("aria-disabled", "true"); else sel.removeAttribute("aria-disabled");
      if (name !== "voice") setText("#desc-" + name, r.desc);
    });
    // The numbers, unless being typed in.
    $$("[data-ctx]").forEach(function (input) {
      if (document.activeElement === input) return;
      var v = view.values[input.dataset.ctx];
      input.value = v === undefined || v === null ? "" : String(v);
    });
    var restart = $("#ctx-restart");
    if (restart) restart.hidden = !m.restart;
    setText("#fallback", m.fallback || "");
    var fb = $("#fallback");
    if (fb) fb.hidden = !m.fallback;
    updateTranslator(m, view);
    updateVoice(m, view);
    updateInstalled(m);
    if (m.collision && collisionAsked !== m.collision.id && !U.sheetIsOpen()) askCollision(m.collision);
  }

  function showPanel(wrap, open) {
    var el = $(wrap);
    if (el) el.classList.toggle("closed", !open);
  }

  function headActions(box, panel, prefix) {
    if (!box) return;
    var html = "";
    if (panel.action) {
      html += U.btn(panel.action.text, panel.action.act);
    }
    if (panel.remove) html += U.btn(t("learning.remove"), prefix + "-remove");
    if (box.innerHTML !== html) box.innerHTML = html;
    var a = panel.action && box.querySelector('[data-act="' + panel.action.act + '"]');
    setBusyButton(a, panel.actionEnabled || /cancel$/.test(panel.action ? panel.action.act : ""));
    setBusyButton(box.querySelector('[data-act="' + prefix + '-remove"]'), panel.removeEnabled);
  }

  function stateHtml(panel) {
    return (panel.dot ? '<span class="dot ' + panel.dot + '"></span>' : '<span class="dot"></span>') + "<span>" + esc(panel.state) + "</span>";
  }

  function setBar(id, progress) {
    var bar = $(id);
    if (!bar) return;
    bar.hidden = !progress;
    if (!progress) return;
    var pct = progress.total > 0 ? Math.min(100, 100 * progress.done / progress.total) : null;
    bar.classList.toggle("indeterminate", pct === null);
    bar.querySelector("i").style.width = (pct === null ? 30 : pct) + "%";
    if (pct !== null) bar.setAttribute("aria-valuenow", String(Math.round(pct)));
  }

  function updateTranslator(m, view) {
    var p = m.translator;
    var rowValue = m.rows.translate.value;
    showPanel("#mt-wrap", rowValue !== "@off" || p.busy !== "none" || p.remove);
    setText("#mt-name", p.name);
    var st = $("#mt-state");
    if (st) { var h = stateHtml(p); if (st.innerHTML !== h) st.innerHTML = h; }
    setBar("#mt-bar", p.progress);
    headActions($("#mt-actions"), p, "mt");
    var hint = $("#mt-hint");
    // A translation plugin: said above the (grayed) device row, as the voice panel does.
    var provided = $("#mt-provided");
    if (provided) { provided.textContent = p.provided || ""; provided.hidden = !p.provided; }
    if (hint) { hint.textContent = p.provided ? t("learning.translator_hint") : p.hint; hint.classList.toggle("warn-text", !!p.hintWarn); }
    setBusyButton($('[data-act="mt-import"]'), p.importEnabled);
  }

  function updateVoice(m, view) {
    var p = m.voice;
    var rowValue = m.rows.voice.value;
    showPanel("#vo-wrap", rowValue !== "@off" || p.busy !== "none" || p.remove);
    setText("#vo-name", p.name);
    var st = $("#vo-state");
    if (st) { var h = stateHtml(p); if (st.innerHTML !== h) st.innerHTML = h; }
    setBar("#vo-bar", p.progress);
    headActions($("#vo-actions"), p, "voice");
    setText("#vo-model-hint", p.modelHint);
    var hint = $("#vo-device-hint");
    if (hint) { hint.textContent = p.deviceHint; hint.classList.toggle("warn-text", !!p.deviceWarn); }
    var key = $("#vo-key");
    if (key) {
      var parts = p.key ? p.key.split(" + ") : [];
      var html = parts.length ? parts.map(function (k) { return "<kbd>" + esc(k) + "</kbd>"; }).join("+") : esc(p.keyNone);
      if (key.innerHTML !== html) key.innerHTML = html;
    }
    setBusyButton($('[data-act="voice-import"]'), p.importEnabled);
  }

  function tags(list) {
    return '<div class="tags">' + (list || []).map(function (x) { return '<span class="tag">' + esc(x) + "</span>"; }).join("") + "</div>";
  }

  function updateInstalled(m) {
    var body = $("#plugin-rows");
    if (!body) return;
    var html = m.installed.map(function (r) {
      var icon = r.builtin ? '<span class="app-mark models-mark" aria-hidden="true">知</span>' : '<span class="models-plug" aria-hidden="true">' + U.svg('<path d="M9 3.5v4M15 3.5v4M6.5 7.5h11v3.2a5.5 5.5 0 0 1-11 0zM12 16.2v4.3"/>') + "</span>";
      var name = "<span>" + esc(r.name) + (r.version ? "<small>" + esc(r.version) + "</small>" : "") + (r.valid ? "" : '<small class="warn-text">' + esc(r.invalid) + "</small>") + "</span>";
      var used = r.used && r.used.length
        ? '<span class="badge"><span class="dot ok models-dot"></span>' + esc(r.used.join(" · ")) + "</span>"
        : '<span class="models-unused">' + esc(r.usedNone || "—") + "</span>";
      return '<tr tabindex="0" data-id="' + esc(r.id) + '" aria-selected="' + (m.selected === r.id) + '"' + (m.selected === r.id ? ' class="sel"' : "") + ">" +
        '<td><div class="name">' + icon + name + "</div></td><td>" + tags(r.caps) + "</td><td>" + used + "</td></tr>";
    }).join("");
    if (body.innerHTML !== html) {
      var focused = document.activeElement && body.contains(document.activeElement) ? document.activeElement.dataset.id : null;
      body.innerHTML = html;
      if (focused) { var again = body.querySelector('tr[data-id="' + CSS.escape(focused) + '"]'); if (again) again.focus(); }
    }
    var idle = !m.importing && !m.working && !m.collision;
    setBusyButton($('[data-act="plugin-import"]'), idle);
    setBusyButton($('[data-act="plugin-reload"]'), idle && !m.choosing);
    setBusyButton($('[data-act="plugin-delete"]'), m.canDelete);
    setBusyButton($('[data-act="plugin-data"]'), m.canData);
    var ack = $('[data-act="plugin-voice-ack"]');
    if (ack) { ack.hidden = !m.confirmVoice; ack.disabled = !idle; }
    var status = $("#plugin-status");
    if (status) {
      var sh = (m.status || []).map(function (line) { return "<div>" + esc(line) + "</div>"; }).join("");
      if (status.innerHTML !== sh) status.innerHTML = sh;
    }
    var note = $("#plugin-note");
    if (note) {
      note.textContent = m.note || "";
      note.hidden = !m.note;
      note.classList.toggle("warn-text", !!m.noteError);
    }
    var prog = $('[data-progress="plugin-import"]');
    if (prog && !m.importing) prog.hidden = true;
  }

  // ---------------------------------------------------------------- actions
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

  // A row's list: plugins after their consent (native, in the host), a built-in model not downloaded
  // after asking to download it (or to import its offline package).
  function chooseRow(name, button) {
    if (!last || last.choosing || button.getAttribute("aria-disabled") === "true") return;
    var r = last.rows[name];
    if (U.menuOpenFor(button)) { U.closeMenu(false); return; }
    U.showMenu(button, r.items, r.value, function (v) {
      var it = itemOf(r, v);
      if (it && it.missing) {
        var mt = name === "translate";
        U.sheet(t("window.title"), t("models.download_ask", it.text), [
          { id: "download", text: t("learning.download"), primary: true },
          { id: "import", text: t("offline.import") },
          { id: "cancel", text: t("button.cancel") },
        ]).then(function (id) {
          if (id === "download") {
            B.call(mt ? "translator.download" : "voice.download", { choose: true, qwen: v === "@qwen" }).then(showResult).catch(failed);
          } else if (id === "import") {
            importOffline(mt ? "translator.importOffline" : "voice.importOffline");
          }
        });
        return;
      }
      B.call("models.choose", { row: name, value: v }).then(showResult).catch(failed);
    });
  }

  function importOffline(type, confirmed) {
    B.call(type, confirmed ? { confirmed: true } : {}).then(function (r) {
      if (r.confirm) {
        return U.confirm(t("window.title"), r.confirm).then(function (yes) { if (yes) importOffline(type, true); });
      }
      showResult(r);
    }).catch(failed);
  }

  function selectPlugin(id) {
    if (!last || last.selected === id) return;
    B.call("models.select", { id: id }).then(showResult).catch(failed);
  }

  function selectedRow() { return last && last.installed.filter(function (r) { return r.id === last.selected; })[0]; }

  function deletePlugin() {
    var r = selectedRow();
    if (!r || r.builtin) return;
    var text = t("models.delete_confirm", r.name);
    if (r.dataFolder) text += "\n\n" + t("models.delete_confirm_data", r.dataFolder);
    U.confirm(t("window.title"), text, { ok: t("models.delete"), danger: true }).then(function (yes) {
      if (yes) B.call("plugins.delete", { id: r.id }).then(showResult).catch(failed);
    });
  }

  function importPlugin() {
    B.call("plugins.import").then(function (r) {
      if (!r || !r.job) return;
      U.trackJob(r.job, $('[data-progress="plugin-import"]'), {
        onDone: function (ok, result) {
          if (ok && result && result.error) U.sheet(t("window.title"), result.error, [{ id: "ok", text: t("button.ok"), primary: true }]);
          else if (ok && result && result.note) U.toast(result.note);
        },
      });
    }).catch(failed);
  }

  function askCollision(c) {
    collisionAsked = c.id;
    U.sheet(c.title, c.text, [
      { id: "replace", text: c.replace, primary: true },
      { id: "saveas", text: c.saveas },
      { id: "cancel", text: c.cancel },
    ]).then(function (choice) {
      B.call("plugins.importFinish", { choice: choice }).then(showResult).catch(failed);
    });
  }

  function onClick(e) {
    var sel = e.target.closest("[data-mrow]");
    if (sel) { chooseRow(sel.dataset.mrow, sel); return; }
    var jump = e.target.closest("[data-jump]");
    if (jump) { jumpTo(jump.dataset.jump); return; }
    var tr = e.target.closest("#plugin-rows tr[data-id]");
    if (tr) { selectPlugin(tr.dataset.id); return; }
    var a = e.target.closest("[data-act]");
    if (!a || a.disabled) return;
    var act = a.dataset.act;
    var job = function (panel) { return last && last[panel] && last[panel].job; };
    switch (act) {
      case "privacy":
        privacyOpen = !privacyOpen;
        $("#privacy-text").classList.toggle("clamp", !privacyOpen);
        a.textContent = t(privacyOpen ? "web.show_less" : "web.show_more");
        a.setAttribute("aria-expanded", String(privacyOpen));
        break;
      case "doc-link": B.call("app.openUrl", { url: t("plugins.doc_url") }).catch(function () {}); break;
      case "offline-link": if (last) B.call("app.openUrl", { url: last.offlineUrl }).catch(function () {}); break;
      case "goto-keys": app().goTo("keys", "switch-voice"); break;
      case "mt-download": B.call("translator.download", {}).then(showResult).catch(failed); break;
      case "mt-check": B.call("translator.check").then(showResult).catch(failed); break;
      case "mt-cancel": if (job("translator")) B.call("job.cancel", { job: job("translator") }).catch(function () {}); break;
      case "mt-remove":
        U.confirm(t("window.title"), t("learning.translator_remove_confirm"), { ok: t("learning.remove"), danger: true }).then(function (yes) {
          if (yes) B.call("translator.delete").then(showResult).catch(failed);
        });
        break;
      case "mt-import": importOffline("translator.importOffline"); break;
      case "voice-download": B.call("voice.download", {}).then(showResult).catch(failed); break;
      case "voice-check": B.call("voice.check").then(showResult).catch(failed); break;
      case "voice-cancel": if (job("voice")) B.call("job.cancel", { job: job("voice") }).catch(function () {}); break;
      case "voice-remove":
        U.confirm(t("window.title"), t("voice.remove_confirm"), { ok: t("learning.remove"), danger: true }).then(function (yes) {
          if (yes) B.call("voice.delete").then(showResult).catch(failed);
        });
        break;
      case "voice-import": importOffline("voice.importOffline"); break;
      case "plugin-import": importPlugin(); break;
      case "plugin-delete": deletePlugin(); break;
      case "plugin-reload": B.call("plugins.reload").then(showResult).catch(failed); break;
      case "plugin-folder": B.call("plugins.openFolder").catch(failed); break;
      case "plugin-data": if (last && last.selected) B.call("plugins.openDataFolder", { id: last.selected }).catch(failed); break;
      case "plugin-voice-ack": B.call("plugins.voiceAck").then(showResult).catch(failed); break;
    }
  }

  // The context boxes: checked in C++ (digits, full-width too; blank keeps the number).
  function onChange(e) {
    var input = e.target.closest && e.target.closest("[data-ctx]");
    if (!input) return;
    app().setValue(input.dataset.ctx, input.value);
  }
  function onKey(e) {
    var input = e.target.closest && e.target.closest("[data-ctx]");
    if (input && e.key === "Enter") { input.blur(); e.preventDefault(); return; }
    var tr = e.target.closest && e.target.closest("#plugin-rows tr[data-id]");
    if (!tr) return;
    if (e.key === "Enter" || e.key === " ") { selectPlugin(tr.dataset.id); e.preventDefault(); }
    else if (e.key === "ArrowDown" || e.key === "ArrowUp") {
      var next = e.key === "ArrowDown" ? tr.nextElementSibling : tr.previousElementSibling;
      if (next) { next.focus(); selectPlugin(next.dataset.id); }
      e.preventDefault();
    } else if (e.key === "Delete") { deletePlugin(); e.preventDefault(); }
  }

  // ---------------------------------------------------------------- in-page sections
  function offsetIn(el) { return el.getBoundingClientRect().top - content.getBoundingClientRect().top + content.scrollTop; }
  function jumpTo(id) {
    var el = document.getElementById(id);
    if (!el || !content) return;
    var still = matchMedia("(prefers-reduced-motion: reduce)").matches;
    content.scrollTo({ top: Math.max(0, offsetIn(el) - 64), behavior: still ? "auto" : "smooth" });
  }
  function spy() {
    if (!content) return;
    var current = JUMPS[0][0];
    JUMPS.forEach(function (j) { var el = document.getElementById(j[0]); if (el && offsetIn(el) - 120 <= content.scrollTop) current = j[0]; });
    if (content.scrollTop + content.clientHeight >= content.scrollHeight - 4) current = JUMPS[JUMPS.length - 1][0];
    document.querySelectorAll("[data-jump]").forEach(function (c) { c.classList.toggle("on", c.dataset.jump === current); });
  }

  // Download progress between the views (job.progress of the translator's and the voice model's jobs).
  function onProgress(d) {
    if (!last || !d) return;
    [["translator", "#mt"], ["voice", "#vo"]].forEach(function (k) {
      var p = last[k[0]];
      if (!p || !p.job || p.job !== d.job) return;
      setBar(k[1] + "-bar", { done: d.done, total: d.total });
      var st = $(k[1] + "-state");
      if (st && typeof d.text === "string") st.innerHTML = '<span class="dot"></span><span>' + esc(d.text) + "</span>";
    });
  }
  function onDone(d) {
    if (!last || !d || d.ok) return;
    var mine = (last.translator && last.translator.job === d.job) || (last.voice && last.voice.job === d.job);
    if (mine && d.error && d.error.code !== "cancelled" && d.error.text) U.toast(d.error.text, "error");
  }
  function onActive(d) {
    if (d && d.active) B.call("models.state").then(function (r) { app().setView(r.view); }).catch(function () {});
  }

  function listen(type, fn) { B.on(type, fn); listeners.push([type, fn]); }

  function mount(el) {
    pageEl = el;
    content = document.getElementById("content");
    var bar = document.querySelector("#topbar .topbar-inner");
    if (bar) bar.insertAdjacentHTML("beforeend", '<span class="tb-chips">' + chips() + "</span>");
    document.getElementById("topbar").addEventListener("click", onTopbar);
    el.addEventListener("click", onClick);
    el.addEventListener("change", onChange);
    el.addEventListener("keydown", onKey);
    if (content) content.addEventListener("scroll", spy, { passive: true });
    listen("job.progress", onProgress);
    listen("job.done", onDone);
    listen("app.active", onActive);
    // The files again (plugins, consents, models, cards): another program may have changed them.
    B.call("models.state").then(function (r) { if (pageEl === el) app().setView(r.view); }).catch(function () {});
  }
  function onTopbar(e) {
    var jump = e.target.closest("[data-jump]");
    if (jump) jumpTo(jump.dataset.jump);
  }
  function unmount() {
    if (pageEl) {
      pageEl.removeEventListener("click", onClick);
      pageEl.removeEventListener("change", onChange);
      pageEl.removeEventListener("keydown", onKey);
    }
    document.getElementById("topbar").removeEventListener("click", onTopbar);
    if (content) content.removeEventListener("scroll", spy);
    listeners.forEach(function (l) { B.off(l[0], l[1]); });
    listeners = [];
    pageEl = null;
    last = null;
    collisionAsked = "";
  }

  // Settings search (search.js): one entry per row, `id` = the row's anchor (U.row({anchor})).
  var search = [
    { id: "models-privacy", title: "models.card", desc: "models.privacy", keywords: "插件 隐私 自定义模型 plugin privacy" },
    { id: "model-rank", title: "models.rank", desc: "models.rank_hint", path: "plugins.rank", options: ["models.builtin"], keywords: "选词 模型 插件 rank model" },
    { id: "model-compose", title: "models.compose", desc: "models.compose_hint", path: "plugins.compose", keywords: "组句 整句 长句 compose sentence" },
    { id: "model-next", title: "models.next", desc: "models.next_hint", path: "plugins.next", keywords: "联想 续写 next word" },
    { id: "model-context", title: "models.context", desc: "models.context_hint", path: "context.rank", keywords: "上文 字数 长度 context length" },
    { id: "model-translate", title: "models.translate", desc: "models.translate_hint", path: "plugins.translate", options: ["models.row_translator", "models.row_off"], keywords: "翻译 离线翻译 翻译模型 下载 translator V5 learning.translator" },
    { id: "translator-device", title: "learning.translator_device", desc: "learning.translator_hint", path: "learning.translator_device", keywords: "显卡 GPU CPU 设备 翻译 device" },
    { id: "translator-offline", title: "offline.link", options: ["offline.import"], keywords: "离线包 离线 导入 下载 魔搭 offline package import modelscope" },
    { id: "model-voice", title: "models.voice", desc: "models.voice_hint", path: "plugins.voice", options: ["models.row_sensevoice", "models.row_qwen", "models.row_off"], keywords: "语音输入 语音识别 麦克风 下载 voice speech recognition voice.model" },
    { id: "voice-device", title: "voice.device", desc: "voice.device_hint", path: "voice.device", keywords: "语音 显卡 GPU DirectML device" },
    { id: "voice-language", title: "voice.language", path: "voice.language", options: ["voice.lang_auto", "voice.lang_zh", "voice.lang_en", "voice.lang_yue"], keywords: "语音 粤语 普通话 英语 cantonese" },
    { id: "voice-itn", title: "voice.itn", path: "voice.itn", keywords: "语音 数字 阿拉伯数字 日期 numbers" },
    { id: "voice-key", title: "voice.key", desc: "voice.usage", options: ["voice.key_set"], keywords: "语音 快捷键 按键 说话 voice key hotkey shortcut" },
    { id: "installed-models", title: "models.card_installed", desc: "models.installed_hint", options: ["models.import", "models.delete", "plugins.reload", "plugins.open_folder", "plugins.open_data_folder"], keywords: "插件 导入 已安装 删除 plugin install" },
  ];

  window.ZhiyiPages.register({ id: "models", render: render, options: options, update: update, mount: mount, unmount: unmount, search: search });
})();
