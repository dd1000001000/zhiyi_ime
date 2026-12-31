// The Word lists page (INVENTORY §3.6): the imported word lists and My words, as the Win32 page
// (editor_word_list_panel.cc, editor_my_words.cc). Everything here is immediate: zhiyi-server keeps
// the lists (WordListControlClient, asked on a worker thread by web_api_lists.cc). The old dialogs
// are drawers: Add words (a box with the server's preview) and the My words table (search, pages,
// reading, remove); My words' Import / Export (a text file, issue #61). How a page module is
// written: the top of ui.js; its search entries: search.js.
(function () {
  "use strict";
  var U = window.ZhiyiUI;
  var B = window.ZhiyiBridge;
  var t = U.t, esc = U.esc, row = U.row;

  function failed(e) {
    if (!e || e.code === "busy") return;
    U.sheet(t("window.title"), e.text || t("web.invalid_value"), [{ id: "ok", text: t("button.ok"), primary: true }]);
  }
  function info(text) { U.sheet(text, "", [{ id: "ok", text: t("button.ok"), primary: true }]); }
  function split(text) {
    var at = text.indexOf("\n\n");
    return at < 0 ? [text, ""] : [text.slice(0, at), text.slice(at + 2)];
  }
  // words.* texts use {name} fields.
  function named(text, fields) {
    return text.replace(/\{([a-z]+)\}/g, function (m, k) { return fields[k] !== undefined ? String(fields[k]) : m; });
  }
  function button(act, key, cls, extra) {
    return '<button type="button" class="btn small' + (cls ? " " + cls : "") + '" data-wl="' + act + '"' + (extra || "") + ">" + esc(t(key)) + "</button>";
  }
  function toggle(act, on, id, labelText) {
    return '<button type="button" class="switch" role="switch" data-wl="' + act + '"' + (id ? ' data-id="' + esc(id) + '"' : "") +
      ' aria-checked="' + (on ? "true" : "false") + '" aria-label="' + esc(labelText) + '"></button>';
  }

  // My words first (no section title: the page's name says it), then the imported lists with their
  // Import button under them. A row with buttons puts them under its text in a narrow window.
  function render(p) {
    return U.pageHead(p) +
      U.section("", U.card(row({ anchor: "my-words", cls: "stack", title: esc(t("wordlists.mine")), desc: '<span id="wl-mine-detail">' + esc(t("wordlists.hint_add")) + "</span>",
        ctl: button("add", "wordlists.add_words") + button("import-mine", "words.import", "", ' title="' + esc(t("words.import_tip")) + '"') +
          '<span class="wl-mine-ctl" id="wl-mine-ctl" hidden>' + button("edit-mine", "wordlists.edit") +
          button("export-mine", "words.export", "", ' title="' + esc(t("words.export_tip")) + '"') +
          button("remove-mine", "wordlists.remove", "danger") + toggle("enable-mine", false, "", t("wordlists.mine")) + "</span>" }))) +
      U.section(t("wordlists.card_imported"), U.card(
        U.block({ anchor: "group-filter", cls: "wg-filter" }, '<label class="wg-check"><input type="checkbox" id="wg-filter">' + esc(t("wlgroup.filter")) + "</label>") +
        U.block({ anchor: "wordlists-list", id: "wl-rows", cls: "wl-rows" }, '<div class="list-empty">' + esc(t("wordlists.loading")) + "</div>") +
        U.block({ anchor: "import-wordlist", cls: "toolbar" }, button("import", "wordlists.import"))), t("wordlists.hint"));
  }

  var root = null, state = null;

  function detail(l) {
    var parts = [l.groups && !l.count ? "" : l.detail || ""];
    if (l.groups) parts.push(t("wlgroup.counts", l.groups, l.followers));
    if (l.followersUnavailable) parts.unshift(t("wordlists.followers_unavailable"));
    return U.nobreak(esc(parts.filter(Boolean).join(" · ")));
  }
  function reveal(anchor) {
    if (!root || anchor !== "group-filter") return;
    root.querySelector("#wg-filter").checked = true;
    draw();
  }
  function draw() {
    var host = root && root.querySelector("#wl-rows");
    if (!host || !state) return;
    var mine = state.mine || {};
    root.querySelector("#wl-mine-detail").innerHTML = mine.present ? detail(mine) : esc(t("wordlists.hint_add"));
    root.querySelector("#wl-mine-ctl").hidden = !mine.present;
    root.querySelector('[data-wl="export-mine"]').disabled = !mine.count;
    var mineSwitch = root.querySelector('[data-wl="enable-mine"]');
    mineSwitch.setAttribute("aria-checked", String(!!mine.enabled));
    busy(mineSwitch, false);  // not drawn again with the rows: the answer ends its wait here
    var html = "", filter = root.querySelector("#wg-filter").checked;
    (state.lists || []).forEach(function (l) {
      if (filter && !l.groups) return;
      var format = l.groups ? t(l.count ? "wlgroup.mixed" : "followers.title") : l.format;
      html += row({ cls: "wl-row stack", title: esc(l.name) + (format ? ' <span class="tag">' + esc(format) + "</span>" : ""), desc: detail(l),
        ctl: button("manage", "wlgroup.manage", "", ' data-id="' + esc(l.id) + '"') +
          button("replace", "web.replace", "", ' data-id="' + esc(l.id) + '"') +
          button("remove", "wordlists.remove", "danger", ' data-id="' + esc(l.id) + '"') + toggle("enable", l.enabled, l.id, l.name) });
    });
    if (!html) html = '<div class="list-empty">' + esc(t(filter ? "wlgroup.empty" : "wordlists.empty")) + "</div>";
    host.innerHTML = html;
  }
  function shown(r) { if (r && (r.lists || r.mine)) { state = r; draw(); } }
  function load() {
    return B.call("words.list").then(shown, function (e) {
      var host = root && root.querySelector("#wl-rows");
      if (host) host.innerHTML = '<div class="list-empty error">' + esc((e && e.text) || t("wordlists.error_load")) + "</div>";
    });
  }
  function listOf(id) { return (state && state.lists || []).find(function (l) { return l.id === id; }); }
  function busy(b, on) { if (b) { b.disabled = on; b.setAttribute("aria-busy", String(on)); } }

  function cancelMixed(token) {
    B.call("words.mixedCancel", { token: token }).catch(function () {});
  }
  function confirmImport(b, r, replaceId) {
    var s = split(r.text || "");
    U.confirm(s[0], s[1], { ok: replaceId ? t("web.replace") : t("wordlists.import").replace(/[.…]+$/, ""), focusCancel: !!replaceId }).then(function (yes) {
      if (!yes) return cancelMixed(r.token);
      busy(b, true);
      B.call("words.importConfirm", { token: r.token }).then(function (a) {
        busy(b, false);
        if (root && !replaceId) root.querySelector("#wg-filter").checked = false;
        shown(a);
      }, function (e) { busy(b, false); failed(e); });
    });
  }
  function importFlow(b, replaceId) {
    busy(b, true);
    B.call("words.import", { replaceId: replaceId || "" }).then(function (r) {
      busy(b, false);
      if (!r || r.cancelled) return;
      if (!document.contains(b)) return cancelMixed(r.token);
      if (r.ask !== "mixed") return confirmImport(b, r, replaceId);
      mixedImport(b, r, replaceId);
    }, function (e) { busy(b, false); failed(e); });
  }

  function pageSize() {
    return Math.min(10, Math.max(3, Number((window.ZhiyiApp.view().values || {})["engine.page_size"]) || 7));
  }
  function positionName(pos) { return pos ? t("wlgroup.slot", pos) : t("wlgroup.natural"); }
  function positionBox(value, requirePosition) {
    var html = '<select class="native-select wg-pos" id="wg-pos">';
    for (var i = requirePosition ? 1 : 0; i <= Math.max(value, pageSize()); i++) {
      html += '<option value="' + i + '"' + (i === value ? " selected" : "") + ">" + esc(positionName(i)) + "</option>";
    }
    return html + "</select>";
  }

  // The native snapshot holds the full list. Only rows needing a decision reach this drawer.
  function mixedImport(b, file, replaceId) {
    var size = 80, offset = 0, pending = false, summary = null;
    var defaultChoice = "word", choices = Object.create(null), positions = Object.create(null);
    var seen = new Map();
    function fixed(row) {
      var line = row.line, pos = positions[line] === undefined ? row.inherited : positions[line];
      seen.set(String(line), row);
      var label = t("mixedimport.line", line) + " · " + t("wlgroup.position");
      return '<select class="native-select mi-select" data-position="' + line + '" aria-label="' + esc(label) + '">' +
        '<option value="0">' + esc(t("mixedimport.skip")) + "</option>" +
        Array.from({ length: Math.max(row.inherited || 0, pageSize()) }, function (_, i) {
          return '<option value="' + (i + 1) + '"' + (pos === i + 1 ? " selected" : "") + ">" + esc(positionName(i + 1)) + "</option>";
        }).join("") + "</select>";
    }
    function selector(line) {
      var bulk = line === "", value = bulk ? defaultChoice : choices[line] || "";
      var label = bulk ? t("mixedimport.bulk") : t("mixedimport.line", line);
      return '<select class="native-select mi-select" data-mi-line="' + esc(line) + '" aria-label="' + esc(label) + '">' +
        (bulk ? "" : '<option value="">' + esc(t("mixedimport.inherit", t("mixedimport." + defaultChoice))) + "</option>") +
        ["skip", "word", "follower"].map(function (kind) {
          return '<option value="' + kind + '"' + (value === kind ? " selected" : "") + ">" + esc(t("mixedimport." + kind)) + "</option>";
        }).join("") + "</select>";
    }
    function sync(panel) {
      var taken = (file.inherited || 0) + (defaultChoice === "skip" ? 0 : file.ambiguous);
      Object.keys(choices).forEach(function (line) {
        taken += Number(choices[line] !== "skip") - Number(defaultChoice !== "skip");
      });
      var slots = new Map(), conflict = "";
      Object.keys(positions).forEach(function (line) {
        var row = seen.get(line), pos = positions[line];
        taken += Number(!!pos) - Number(!!row.inherited);
        if (!pos) return;
        if (slots.has(row.word) && slots.get(row.word) !== pos) conflict = row.word;
        slots.set(row.word, pos);
      });
      panel.querySelector("#mi-check").textContent = conflict ? t("wlgroup.conflict", conflict) : "";
      panel.querySelector("#mi-result").textContent = t("mixedimport.result", file.total, taken);
      panel.querySelector('[data-drawer="ok"]').disabled = pending || (!file.automatic && !taken) || !!conflict;
      panel.querySelector("#mi-prev").disabled = pending || offset === 0;
      panel.querySelector("#mi-next").disabled = pending || offset + size >= file.total;
      panel.querySelectorAll("select,input").forEach(function (control) { control.disabled = pending; });
      panel.querySelector("#mi-rows").setAttribute("aria-busy", String(pending));
    }
    function drawPage(panel, rows) {
      var host = panel.querySelector("#mi-rows");
      host.innerHTML = rows.map(function (r) {
        var kind = r.kind === "self" ? fixed(r) : selector(String(r.line));
        return '<div class="mi-row"><span class="wl-n">' + esc(r.line) + '</span><bdi class="mi-text">' +
          esc(r.kind === "self" ? r.word + " · " + t("mixedimport.self") : r.text) +
          '</bdi><span class="mi-kind">' + kind + "</span></div>";
      }).join("");
      host.scrollTop = 0;
      panel.querySelector("#mi-page").textContent = t("mixedimport.page", offset / size + 1, Math.ceil(file.total / size));
      sync(panel);
    }
    function error(panel, e) {
      if (!document.contains(panel)) return;
      pending = false;
      sync(panel);
      panel.querySelector("#mi-error").textContent = (e && e.text) || t("web.invalid_value");
    }
    function fetch(panel, next) {
      pending = true;
      sync(panel);
      panel.querySelector("#mi-error").textContent = "";
      B.call("words.mixedRows", { token: file.token, offset: next }).then(function (r) {
        if (!document.contains(panel)) return;
        offset = next;
        pending = false;
        drawPage(panel, r.rows);
      }, function (e) { error(panel, e); });
    }
    U.drawer({
      title: replaceId && listOf(replaceId) ? t("wlgroup.replace", listOf(replaceId).name) : t("mixedimport.title"), wide: true,
      body: '<p class="field-hint">' + esc(t("mixedimport.review")) + "</p>" +
        (file.ambiguous ? '<div class="mi-bulk"><strong>' + esc(t("mixedimport.bulk")) + '</strong>' + selector("") + "</div>" : "") +
        '<div id="mi-rows" class="mi-rows" tabindex="0" role="region" aria-label="' + esc(t("mixedimport.title")) + '"></div>' +
        '<div class="mw-pager"' + (file.total <= size ? " hidden" : "") + '><span id="mi-page" class="mw-page" role="status"></span>' +
          '<button type="button" class="btn small" id="mi-prev">' + esc(t("words.previous")) + "</button>" +
          '<button type="button" class="btn small" id="mi-next">' + esc(t("words.next")) + "</button></div>" +
        '<div id="mi-result" class="wl-summary" role="status"></div><div id="mi-check" class="field-hint" role="status"></div>' +
          '<div id="mi-error" class="field-error" role="alert"></div>',
      buttons: [{ id: "ok", text: t("mixedimport.continue"), primary: true }, { id: "cancel", text: t("button.cancel") }],
      onOpen: function (panel) {
        drawPage(panel, file.rows);
        panel.querySelector("#mi-prev").addEventListener("click", function () { fetch(panel, offset - size); });
        panel.querySelector("#mi-next").addEventListener("click", function () { fetch(panel, offset + size); });
        panel.addEventListener("change", function (e) {
          var fixedLine = e.target.dataset.position;
          if (fixedLine !== undefined) {
            if (+e.target.value === seen.get(fixedLine).inherited) delete positions[fixedLine];
            else positions[fixedLine] = +e.target.value;
            panel.querySelector("#mi-error").textContent = "";
            sync(panel);
            return;
          }
          var line = e.target.dataset.miLine, value = e.target.value;
          if (line === undefined) return;
          if (line === "") {
            defaultChoice = value;
            panel.querySelectorAll('#mi-rows option[value=""]').forEach(function (option) {
              option.textContent = t("mixedimport.inherit", t("mixedimport." + value));
            });
          } else if (value) choices[line] = value;
          else delete choices[line];
          panel.querySelector("#mi-error").textContent = "";
          sync(panel);
        });
      },
      onButton: function (id, panel) {
        if (id !== "ok") return true;
        pending = true;
        sync(panel);
        return B.call("words.mixedPreview", { token: file.token, defaultChoice: defaultChoice, choices: choices,
          positions: positions }).then(function (r) {
          if (!document.contains(panel)) { if (r.token !== file.token) cancelMixed(r.token); return false; }
          summary = r;
          return true;
        }, function (e) { error(panel, e); return false; });
      },
    }).then(function (id) {
      // Covers Cancel, Esc, the close button, and clicking outside the drawer.
      if (id !== "ok" || !summary) return cancelMixed(file.token);
      confirmImport(b, summary, replaceId);
    });
  }

  // ---- My words to a file and back (issue #61): Export writes every word in the Add words box's
  // format; Import reads such a file (or any list typed the same way) into My words.
  function exportMine(b) {
    busy(b, true);
    B.call("my.export").then(function (r) {
      busy(b, false);
      if (!r || r.cancelled) return;
      var s = split(r.text || "");
      U.sheet(s[0], s[1], [{ id: "ok", text: t("button.ok"), primary: true }]);
    }, function (e) { busy(b, false); failed(e); });
  }
  function importMine(b) {
    busy(b, true);
    B.call("my.import").then(function (r) {
      busy(b, false);
      if (!r || r.cancelled) return;
      var s = split(r.text || "");
      U.confirm(s[0], s[1], { ok: t("words.import_do") }).then(function (yes) {
        if (!yes) return;
        busy(b, true);
        B.call("my.importConfirm", { token: r.token }).then(function (a) {
          busy(b, false);
          if (a && (a.lists || a.mine)) shown(a); else load();
          if (a && a.text) info(a.text);
        }, function (e) { busy(b, false); failed(e); load(); });
      });
    }, function (e) { busy(b, false); failed(e); });
  }

  // Candidate contents are literal. Do not split on spaces, apply punctuation rules, synthesize
  // text+emoji pairs, or copy followers to the ordinary-word preview.
  function groupFields(group, readOnly) {
    return '<div class="wg-fields">' +
      '<label class="field"><span class="field-label">' + esc(t("wlgroup.values")) + '</span>' +
        '<textarea class="text-input" id="wg-items" rows="3" autocomplete="off" spellcheck="false"' +
        (readOnly ? " readonly" : "") + ' placeholder="' + esc(t("wlgroup.example")) + '">' +
        esc((group.items || []).join("\n")) + "</textarea></label>" +
      '<label class="wg-control"><span class="field-label">' + esc(t("wlgroup.position")) + "</span>" +
        positionBox(group.position || 0, readOnly && !group.count) + "</label>" +
      '<p class="field-hint wg-hint">' + esc(t("wlgroup.order")) + '</p>' +
      '<div id="wg-sample" aria-live="polite"></div></div>';
  }
  function getGroup(panel, word) {
    var seen = new Set([word]);
    var items = panel.querySelector("#wg-items").value.split("\n").filter(function (item) {
      if (!item.trim() || seen.has(item)) return false;
      seen.add(item);
      return true;
    });
    return { word: word, items: items, position: +panel.querySelector("#wg-pos").value };
  }
  function groupProblem(group) {
    // Keep in sync with valid_field in word_followers.cc and group_request in web_api_lists.cc.
    var bytes = new TextEncoder();
    if ([group.word].concat(group.items).some(function (v) {
      return /[\x00-\x1f\x7f]/.test(v) || bytes.encode(v).length >= 256;
    })) return t("wlgroup.bad_field");
    return bytes.encode(JSON.stringify(group.items)).length > 16384 ? t("wlgroup.too_large") : "";
  }
  function showGroup(panel, group) {
    var host = panel.querySelector("#wg-sample");
    if (!group || !group.word) { host.innerHTML = ""; return; }
    // This previews just this source. Neither the word lists nor the user's typing is queried for
    // other candidates. The engine alone knows about occupied slots, page breaks and typed letters.
    var n = pageSize(), start = Math.min(group.position || 1, n) - 1;
    var items = [group.word].concat(group.items);
    var html = '<div class="field-label">' + esc(t("wlgroup.preview")) + "</div>";
    for (var i = 0; i < Math.min(n * 2, start + items.length); i++) {
      if (i % n === 0) html += (i ? "</div>" : "") + '<div class="wg-strip">';
      html += i < start ? '<span class="wg-dash">' + (i + 1) + " ···</span>" :
        '<button type="button" class="btn small" data-wg-item="' + (i - start) + '">' +
        (i % n + 1) + "　<bdi>" + esc(items[i - start]) + "</bdi></button>";
    }
    host.innerHTML = html + '</div><div class="wg-out" role="status"></div>';
    host.querySelectorAll("[data-wg-item]").forEach(function (b) {
      b.onclick = function () { host.querySelector(".wg-out").textContent = t("wlgroup.commit", items[+b.dataset.wgItem]); };
    });
  }

  // Preserve the batch editor. Only a single entry can be associated with a group. In particular,
  // never silently drop private content if the user pastes a second line into the ordinary box.
  function addWords(existingWord) {
    var timer = 0, seq = 0, answer = null, pending = false, payload = null, chosen = "";
    function sync(panel) {
      var ok = panel.querySelector('[data-drawer="ok"]'), box = panel.querySelector("#wl-box");
      var raw = box.value.trim(), single = raw.indexOf("\n") < 0;
      var line = single && answer && answer.rows && answer.rows.length === 1 && answer.rows[0];
      var word = line && line.kind !== "invalid" ? line.text : (single && !/\s/.test(raw) ? raw : "");
      var group = getGroup(panel, word);
      var grouped = !!(panel.querySelector("#wg-items").value.trim() || group.position);
      var check = panel.querySelector("#wg-base");
      var canAdd = line && line.kind === "added";
      if (chosen !== word && answer) {
        check.checked = !!(canAdd && !line.known && !existingWord);
        chosen = word;
      }
      if (!canAdd) check.checked = false;
      check.disabled = !canAdd;
      check.parentNode.hidden = !grouped || !word;
      panel.querySelector("#wg-label").textContent = t("wlgroup.add_base", word);
      panel.querySelector(".wg-fields").hidden = !single && !grouped;
      var problem = grouped && word ? groupProblem(group) : "";
      var message = !single && grouped ? t("wlgroup.single") :
        grouped && !word ? t("wlgroup.need_word") :
        grouped && !group.position && !group.items.length ? t("wlgroup.need_item") :
        problem ? problem :
        grouped && !check.checked && line && !line.known && line.kind !== "known" ? t("wlgroup.missing") : "";
      panel.querySelector("#wl-summary").textContent = !answer ? t("words.preview_empty") :
        grouped && word && !check.checked ? t("wlgroup.just_group") : answer.summary || "";
      panel.querySelector("#wl-preview").hidden = !!(grouped && word && !check.checked);
      panel.querySelector("#wg-warning").textContent = answer ? message : "";
      showGroup(panel, grouped && !problem ? group : null);
      payload = grouped ? { text: check.checked ? raw : "", group: group } : { text: raw };
      ok.disabled = pending || !answer || !!problem || (grouped ? !word || !(group.position || group.items.length) : !(answer.added > 0));
    }
    U.drawer({
      title: t("words.dialog_add"), wide: true,
      body: '<div class="field-hint">' + esc(named(t("words.add_hint"), { max: 100 })) + "</div>" +
        '<textarea class="text-input wl-box" id="wl-box" rows="3" aria-label="' + esc(t("words.col_word")) +
          '" autocomplete="off" spellcheck="false">' + esc(existingWord || "") + '</textarea>' +
        '<div class="field-label wl-preview-label">' + esc(t("words.preview_label")) + "</div>" +
        '<div class="wl-summary" id="wl-summary" role="status">' + esc(t("words.preview_empty")) + "</div>" +
        '<div class="wl-preview" id="wl-preview"></div>' +
        '<label class="wg-check" hidden><input type="checkbox" id="wg-base"><span id="wg-label"></span></label>' +
        '<div id="wg-warning" class="field-hint" role="status"></div>' +
        groupFields({}, false) +
        '<div class="field-hint">' + esc(t("wlgroup.local")) + "</div>",
      buttons: [{ id: "ok", text: t("words.add"), primary: true }, { id: "cancel", text: t("words.cancel") }],
      onOpen: function (panel) {
        var box = panel.querySelector("#wl-box");
        function preview() {
          clearTimeout(timer);
          var mine = ++seq;
          B.call("my.preview", { text: box.value }).then(function (r) {
            if (mine !== seq || !document.contains(panel)) return;
            answer = r;
            panel.querySelector("#wl-preview").innerHTML = (r.rows || []).map(function (l) {
              return '<div class="wl-line ' + esc(l.kind) + '"><span class="wl-n">' + l.line + '.</span><span class="wl-word">' + esc(l.text) +
                '</span><span class="wl-reading">' + esc(l.reading) + '</span><span class="wl-status">' + esc(l.status) + "</span></div>";
            }).join("");
            sync(panel);
          }, function (e) { if (mine === seq && document.contains(panel)) failed(e); });
        }
        box.addEventListener("input", function () {
          ++seq;
          answer = null;
          panel.querySelector("#wl-preview").innerHTML = "";
          panel.querySelector("#wl-summary").textContent = "";
          panel.querySelector('[data-drawer="ok"]').disabled = true;
          panel.querySelector("#wg-sample").innerHTML = "";
          clearTimeout(timer);
          timer = setTimeout(preview, 300);
        });
        ["#wg-items", "#wg-pos", "#wg-base"].forEach(function (selector) {
          panel.querySelector(selector).addEventListener("input", function () { if (answer) sync(panel); });
        });
        sync(panel);
        if (existingWord) preview();
      },
      onButton: function (id, panel) {
        if (id !== "ok") return true;
        pending = true;
        sync(panel);
        return B.call("my.add", payload).then(function (a) {
          shown(a);
          if (a && a.note) info(a.note);
          return true;
        }, function (e) {
          pending = false;
          if (document.contains(panel)) { failed(e); sync(panel); }
          return false;
        });
      },
    }).then(function () { ++seq; clearTimeout(timer); });
  }

  // Imported groups have immutable contents. Only their starting position can change.
  function editGroup(source, group, version, back) {
    var partial = group.partial || group.count > group.items.length;
    var readOnly = !!source || partial;
    function save(panel, remove) {
      var value = getGroup(panel, group.word);
      var args = { id: source ? source.id : "", word: group.word, version: version, position: value.position,
        positionOnly: readOnly && !remove, remove: remove };
      if (!readOnly && !remove) args.items = value.items;
      panel.querySelectorAll("[data-drawer]").forEach(function (b) { busy(b, true); });
      return B.call("words.setGroup", args).then(function (a) { shown(a); return true; }, function (e) {
        panel.querySelectorAll("[data-drawer]").forEach(function (b) { busy(b, false); });
        panel._refresh();
        if (document.contains(panel)) failed(e);
        return false;
      });
    }
    var buttons = [{ id: "save", text: t("phrases.save"), primary: true }, { id: "cancel", text: t("button.cancel") }];
    if (!source) buttons.unshift({ id: "remove", text: t("wlgroup.remove"), danger: true });
    U.drawer({
      title: t("wlgroup.edit_title", group.word), wide: true,
      body: '<div class="field-hint">' + esc(source ? source.name : t("wordlists.mine")) + " · " +
        esc(partial ? t("wlgroup.partial", group.count) : t(readOnly ? "wlgroup.imported" : "wlgroup.local")) + "</div>" +
        groupFields(group, readOnly) + '<div id="wg-problem" class="field-error" role="alert"></div>',
      buttons: buttons,
      onOpen: function (panel) {
        function refresh() {
          var value = getGroup(panel, group.word);
          var problem = readOnly ? "" : groupProblem(value);
          panel.querySelector("#wg-problem").textContent = problem;
          showGroup(panel, !problem && !partial ? value : null);
          panel.querySelector('[data-drawer="save"]').disabled = !!problem || (!readOnly && !value.items.length && !value.position);
        }
        panel._refresh = refresh;
        panel.querySelector("#wg-items").addEventListener("input", refresh);
        panel.querySelector("#wg-pos").addEventListener("input", refresh);
        refresh();
      },
      onButton: function (id, panel) {
        if (id === "remove") {
          return U.confirm(t("wlgroup.remove_title", group.word),
            t("wlgroup.counts", 1, group.count) + "\n" + t("wlgroup.remove_hint"),
            { ok: t("wordlists.remove"), danger: true }).then(function (yes) { return yes && save(panel, true); });
        }
        return id === "save" ? save(panel, false) : true;
      },
    }).then(function () { if (root) back(); });
  }

  function manage(source, groups, query, offset, history) {
    var page = null, timer = 0, picker = null, panelEl = null, seq = 0, loading = false;
    var id = source ? source.id : "";
    query = query || "";
    offset = offset || 0;
    history = history || [];
    function selected() {
      if (!page || !picker) return [];
      return picker.selected().map(function (i) { return page.rows[+i]; }).filter(Boolean);
    }
    function sync() {
      var sel = selected(), one = sel.length === 1, chinese = one && !groups && sel[0].chinese;
      var reading = panelEl.querySelector("#mw-reading");
      if (reading) {
        reading.disabled = loading || !chinese;
        reading.value = chinese ? sel[0].word.syllables : "";
      }
      var active = { reading: chinese, remove: !!sel.length, prev: !!page && offset > 0, next: !!page && page.more,
        edit: one, join: chinese, ordinary: groups, groups: !groups, guessed: true };
      panelEl.querySelectorAll("[data-mw]").forEach(function (b) { b.disabled = loading || !active[b.dataset.mw]; });
    }
    function fetch() {
      var request = ++seq;
      loading = true;
      sync();
      return B.call(groups ? "words.groups" : "my.query", { id: id, query: query, offset: offset }).then(function (r) {
        if (request !== seq || !document.contains(panelEl)) return;
        loading = false;
        page = r;
        offset = r.offset;
        var host = panelEl.querySelector("#mw-list");
        var cols = groups ? [{ title: t("wlgroup.original"), width: "minmax(68px, 1fr)" },
          { title: t("followers.title"), width: "minmax(60px, 2fr)" }, { title: t("wlgroup.start"), width: "minmax(66px, 1fr)" }] :
          [{ title: t("words.col_word"), width: "minmax(90px, 1fr)" }, { title: U.label("words.reading"), width: "2fr" }];
        host.innerHTML = U.list({ id: "mywords", multi: !source && !groups, label: groups ? t("followers.title") : t("words.col_word"),
          empty: t("words.page_empty"), cols: cols,
          rows: r.rows.map(function (w, i) {
            var fields = groups ? [esc(w.word), esc(w.items.join("　") || t("mixedimport.self")), esc(positionName(w.position))] :
              [esc(w.text), '<span class="mw-reading">' + esc(w.reading) + "</span>"];
            return { id: String(i), cells: fields };
          }) });
        picker = U.bindList(host.querySelector(".list"), { onSelect: sync, onActivate: function (i) {
          if (!loading && groups) openGroup(page.rows[+i]);
        } });
        if (groups && r.rows.length) picker.select(["0"]);
        panelEl.querySelector("#mw-page").textContent = !groups ? r.page :
          r.total ? named(t("words.page"), { from: offset + 1, to: r.next || r.total, total: r.total }) : t("words.page_empty");
        sync();
      }, function (e) {
        if (request !== seq || !document.contains(panelEl)) return;
        page = null;
        picker = null;
        loading = false;
        panelEl.querySelector("#mw-list").textContent = (e && e.text) || t("words.error_load");
        panelEl.querySelector("#mw-page").textContent = "";
        sync();
      });
    }
    function openGroup(group) {
      var back = function () { manage(source, true, query, offset, history); };
      if (!group.partial || group.count > 600) return editGroup(source, group, page.version, back);
      // Never turn a partial result into a replacement. Join bounded pages of the same
      // version only. Very large personal groups still support an explicit whole-group deletion.
      var request = ++seq, all = [], version = page.version;
      loading = true;
      sync();
      function read(at) {
        return B.call("words.groups", { id: id, word: group.word, offset: at }).then(function (r) {
          if (request !== seq || !document.contains(panelEl)) return;
          if (r.version !== version || !r.rows.length || r.rows[0].word !== group.word) return fetch();
          var full = r.rows[0];
          all = all.concat(full.items);
          if (r.more && r.next > at && all.length < group.count && all.length > at) return read(r.next);
          if (all.length === full.count && new TextEncoder().encode(JSON.stringify(all)).length <= 16384) {
            full.items = all;
            full.partial = false;
          } else {
            full.partial = true;
          }
          editGroup(source, full, version, back);
        });
      }
      read(0).catch(function (e) {
        if (request === seq && document.contains(panelEl)) { loading = false; sync(); failed(e); }
      });
    }
    U.drawer({
      title: source ? source.name : t("words.dialog_edit"), wide: true,
      body: '<div class="wg-tabs"><button type="button" class="btn small" data-mw="ordinary" aria-pressed="' + !groups + '">' +
        esc(t("mixedimport.word")) + '</button><button type="button" class="btn small" data-mw="groups" aria-pressed="' + groups + '">' +
        esc(t("wlgroup.tab")) + "</button></div>" +
        '<input type="search" class="text-input mw-search" id="mw-search" spellcheck="false" autocomplete="off" value="' + esc(query) +
          '" placeholder="' + esc(groups ? t("wlgroup.search") : U.label("words.search")) +
          '" aria-label="' + esc(groups ? t("wlgroup.search") : U.label("words.search")) + '">' +
        '<div id="mw-list" class="mw-list"></div>' +
        '<div class="mw-pager"><span id="mw-page" class="mw-page"></span><button type="button" class="btn small" data-mw="prev">' + esc(t("words.previous")) +
        '</button><button type="button" class="btn small" data-mw="next">' + esc(t("words.next")) + "</button></div>" +
        (groups ? '<div class="field-hint">' + esc(t("wlgroup.local")) + '</div>' : "") +
        '<div class="mw-edit">' +
        (groups ? '<button type="button" class="btn small" data-mw="edit">' + esc(t("wlgroup.edit")) + "</button>" :
         (!source ? '<label class="field mw-field"><span class="field-label">' + esc(U.label("words.reading")) + '</span><input type="text" class="text-input" id="mw-reading" spellcheck="false" autocomplete="off"></label>' +
          '<button type="button" class="btn small" data-mw="reading">' + esc(t("words.set_reading")) + '</button><button type="button" class="btn small danger" data-mw="remove">' +
          esc(t("words.remove_selected")) + "</button>" : (source.guessed > 0 ? '<button type="button" class="btn small" data-mw="guessed">' +
          esc(t("wordlists.view")) + "</button>" : "")) +
          '<button type="button" class="btn small" data-mw="join">' + esc(t("wlgroup.join")) + "</button>") + "</div>",
      buttons: [{ id: "close", text: t("scheme.close"), primary: true }],
      onOpen: function (panel) {
        panelEl = panel;
        panel.querySelector("#mw-search").addEventListener("input", function (e) {
          clearTimeout(timer);
          ++seq;
          loading = true;
          sync();
          timer = setTimeout(function () { query = e.target.value; offset = 0; history = []; fetch(); }, 250);
        });
        panel.addEventListener("click", function (e) {
          var b = e.target.closest("[data-mw]");
          if (!b || b.disabled) return;
          var act = b.dataset.mw;
          if (act === "groups" || act === "ordinary") { manage(source, act === "groups"); return; }
          if (act === "prev") { offset = history.pop() || 0; fetch(); }
          else if (act === "next") { history.push(offset); offset = groups ? page.next : page.offset + page.rows.length; fetch(); }
          else if (act === "edit") openGroup(selected()[0]);
          else if (act === "join") addWords(selected()[0].text);
          else if (act === "guessed") {
            B.call("words.guessed", { id: id, name: source.name, guessed: source.guessed }).then(function (r) {
              U.sheet(t("wordlists.guessed_title"), r.text || "", [{ id: "ok", text: t("button.ok"), primary: true }]);
            }, failed);
          } else if (act === "reading") {
            var w = selected()[0], pinyin = panel.querySelector("#mw-reading").value.trim();
            if (!w || !pinyin || pinyin === w.word.syllables) return;
            busy(b, true);
            B.call("my.setReading", { word: w.word, pinyin: pinyin }).then(function (a) { shown(a); fetch(); },
              function (e) { busy(b, false); failed(e); });
          } else if (act === "remove") {
            var words = selected();
            if (!words.length) return;
            var s = split(named(t("words.remove_confirm"), { count: words.length }));
            U.confirm(s[0], s[1], { ok: t("wordlists.remove"), danger: true }).then(function (yes) {
              if (yes) B.call("my.remove", { words: words.map(function (w) { return w.word; }) }).then(function (a) { shown(a); fetch(); }, failed);
            });
          }
        });
        var reading = panel.querySelector("#mw-reading");
        if (reading) reading.addEventListener("keydown", function (e) {
          if (e.key === "Enter") { e.preventDefault(); panel.querySelector('[data-mw="reading"]').click(); }
        });
        fetch();
      },
    }).then(function () { ++seq; clearTimeout(timer); });
  }

  function onClick(e) {
    var b = e.target.closest("[data-wl]");
    if (!b || b.disabled) return;
    var act = b.dataset.wl, id = b.dataset.id;
    if (act === "import") importFlow(b, "");
    else if (act === "replace") importFlow(b, id);
    else if (act === "add") addWords();
    else if (act === "edit-mine") manage(null, !!state.mine.groups);
    else if (act === "manage") {
      var l = listOf(id);
      if (l) manage(l, !!l.groups);
    } else if (act === "export-mine") exportMine(b);
    else if (act === "import-mine") importMine(b);
    else if (act === "enable" || act === "enable-mine") {
      var on = b.getAttribute("aria-checked") !== "true";
      b.setAttribute("aria-checked", String(on));  // at once; the answer is the truth
      busy(b, true);
      B.call(act === "enable" ? "words.setEnabled" : "my.setEnabled", act === "enable" ? { id: id, enabled: on } : { enabled: on })
        .then(function (a) { shown(a); }, function (e) { failed(e); load(); });
    } else if (act === "remove" || act === "remove-mine") {
      var text = act === "remove" ? (listOf(id) || {}).removeText : state.mine.removeText;
      var s = split(text || "");
      U.confirm(s[0], s[1], { ok: t("wordlists.remove"), danger: true }).then(function (yes) {
        if (!yes) return;
        B.call(act === "remove" ? "words.remove" : "my.removeAll", act === "remove" ? { id: id } : {}).then(shown, function (e) { failed(e); load(); });
      });
    }
  }
  function mount(el) {
    root = el;
    el.addEventListener("click", onClick);
    el.querySelector("#wg-filter").onchange = draw;
    if (state) draw();
    load();
  }
  function unmount() {
    if (root) root.removeEventListener("click", onClick);
    root = null;
  }

  // Settings search (search.js): one entry per row, `id` = the row's anchor (U.row({anchor})).
  var search = [
    { id: "my-words", title: "wordlists.mine", options: ["wordlists.add_words", "wordlists.edit", "words.export", "words.import"], keywords: "我的词表 自造词 添加词语 用户词库 个人词库 导出 导入 备份 my words user dictionary personal export import backup" },
    { id: "import-wordlist", title: "wordlists.import", desc: "wordlists.hint", options: ["wordlists.format_scel", "wordlists.format_rime", "wordlists.format_pinyin_text", "wordlists.format_english_text", "mixedimport.title"], keywords: "导入词库 细胞词库 混合导入 跟词 跟詞 表情 OpenCC emoji scel rime dict.yaml import dictionary" },
    { id: "wordlists-list", title: "wordlists.card_imported", options: ["wordlists.view", "wordlists.remove", "web.replace", "wlgroup.manage"], keywords: "词表 词库 列表 启用 word lists" },
    { id: "group-filter", title: "followers.title", desc: "followers.hint", options: ["wlgroup.position", "wlgroup.tab"], keywords: "固定词 固定位置 整组 跟词 跟詞 OpenCC 表情 位置 emoji position" },
  ];

  window.ZhiyiPages.register({ id: "wordlists", render: render, mount: mount, unmount: unmount, reveal: reveal, search: search });
})();
