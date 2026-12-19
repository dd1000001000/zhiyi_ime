// A chosen scheme's own block (settings/DESIGN.zh-CN.md §3.8, user 2026-12-17): under a shuangpin or
// aux-code scheme list of a pinyin method's panel, what the chosen scheme carries (only shown: the
// scheme format has nothing to set) and its own manage buttons. The data is schemes.info
// (web_api_lists.cc, lists::scheme_info_json); the buttons use the scheme manager's messages
// (schemes.view / recheck / export / openFolder / delete; re-import = schemes.import, the same id
// replaces). The shuangpin keyboard stays sp_keyboard.js's (schemes.keys).
//
//   var b = ZhiyiSchemeBlock.create(kindName, schemePath)   kindName "shuangpin" | "aux"
//   b.head() -> the part right under the scheme row (aux: code length, description, split hints)
//   b.foot() -> the part after the method's own rows (zero initials, ü, example; "my table";
//               source, check, manage; "All schemes…")
//   b.update(view, shown)   after each view: asks again when the scheme changes; hidden while !shown
//   b.reset()               on mount / unmount: the next update asks again
//   ZhiyiSchemeBlock.onClick(e) -> true when a block's button was clicked (pages/input.js)
//   ZhiyiSchemeBlock.rowsHtml(info, part) -> the rows of an answer (the self-test draws one)
(function () {
  "use strict";
  var U = window.ZhiyiUI;
  var B = window.ZhiyiBridge;
  var t = U.t, esc = U.esc, row = U.row;

  var blocks = {};  // schemePath -> block (its last answer, for the buttons)

  function btn(op, text, cls) {
    return '<button type="button" class="btn small' + (cls ? " " + cls : "") + '" data-scheme-op="' + op + '">' + esc(text) + "</button>";
  }
  function joined(list) { return list.filter(function (s) { return !!s; }).join(" · "); }
  function keysText(keys) { return (keys || []).map(function (k) { return k.toUpperCase(); }).join(t("input.scheme_or")); }

  // The source line, the check and the manage buttons (DESIGN §3.8: built in = view + export;
  // imported = recheck, re-import, export, open folder, delete).
  function sourceRows(info) {
    var shuangpin = info.kind === "shuangpin";
    if (info.builtin) {
      return row({ title: esc(t("input.scheme_source")), desc: esc(joined([t("scheme.source_builtin"), info.license])),
        ctl: btn("view", t(shuangpin ? "input.scheme_view_all" : "scheme.view_table")) + (info.canExport ? btn("export", t("scheme.export")) : "") }) +
        (info.stateKind === "error" || info.stateKind === "warn" ? row({ title: esc(t("input.scheme_check")), desc: esc(info.state), descCls: "status-line" }) : "");
    }
    var line = joined([info.source, info.file, info.version ? t("input.scheme_version", info.version) : "", info.author, info.license]);
    return row({ title: esc(t("input.scheme_source")), desc: esc(line) + (info.sourceUrl ? '<br><span class="in-scheme-url">' + esc(info.sourceUrl) + "</span>" : "") }) +
      row({ title: esc(t("input.scheme_check")), desc: esc(info.state), descCls: "status-line", ctl: btn("recheck", t("scheme.recheck")) }) +
      row({ title: esc(t("input.scheme_manage")), desc: esc(t("input.scheme_manage_hint")),
        ctl: btn("reimport", t("input.scheme_reimport")) + btn("export", t("scheme.export")) + btn("folder", t("scheme.open_folder")) +
          btn("delete", t("input.scheme_delete"), "danger") });
  }

  function shuangpinRows(info) {
    var h = "";
    var zero = info.zeroInitials || [];
    if (zero.length) {
      h += row({ title: esc(t("input.scheme_zero")), desc: '<span class="in-scheme-zero">' + zero.map(function (z) {
        return "<span>" + esc(z[0]) + " = <b>" + esc(z[1].join(" / ")) + "</b></span>";
      }).join("") + "</span>" });
    }
    if (info.v && info.v.length) {
      h += row({ title: "ü", desc: esc(t("input.scheme_v_line", keysText(info.v), keysText(info.ve)) +
        t(info.aliases === "own" ? "input.scheme_alias_own" : "input.scheme_alias_standard")) });
    }
    if (info.example && info.example.text) {
      h += row({ title: esc(t("input.scheme_example")), desc: esc(info.example.text) + " = <b>" + esc(info.example.keys) + "</b>" });
    }
    return h;
  }

  // part "head" (aux only: what the table is) or "foot".
  function rowsHtml(info, part) {
    if (!info) return "";
    if (info.kind === "aux") {
      if (part === "head") {
        if (info.user) return "";
        var h = "";
        if (info.maxCodeLen) h += row({ title: esc(t("input.scheme_code_len")), desc: esc(t("input.scheme_code_len_line", info.maxCodeLen, info.alphabet)) });
        var about = joined([info.description, info.example ? t("input.scheme_example_line", info.example) : ""]);
        if (about) h += row({ title: esc(t("input.scheme_about")), desc: esc(about) });
        if (info.hintColumn) h += row({ title: esc(t("input.scheme_hint_column")), desc: esc(t("input.scheme_hint_column_line")) });
        return h;
      }
      if (info.user) return "";
      return sourceRows(info) + allLink(info);
    }
    if (part === "head") return "";
    return shuangpinRows(info) + sourceRows(info) +
      '<div class="in-note">' + esc(t("input.scheme_readonly_note")) + "</div>" + allLink(info);
  }
  function allLink(info) {
    return '<div class="in-note"><button type="button" class="link" data-act="scheme-manage" data-scheme="' + esc(info.kind) + '">' +
      esc(t("input.scheme_all")) + "</button></div>";
  }

  function create(kindName, schemePath) {
    var scope = '[data-scheme-block="' + CSS.escape(schemePath) + '"]';
    var askedFor = null, wanted = null;  // the ref last asked about; the one the panel shows now
    var block = { kind: kindName, path: schemePath, info: null };
    blocks[schemePath] = block;

    function part(name) { return '<div class="in-scheme-block" data-scheme-block="' + esc(schemePath) + '" data-part="' + name + '"></div>'; }
    function draw() {
      document.querySelectorAll(scope).forEach(function (el) { el.innerHTML = rowsHtml(block.info, el.getAttribute("data-part")); });
      // The "看哪个字" hint and the "my table" row of an aux scheme (their rows are the method's).
      var prefix = schemePath.slice(0, schemePath.lastIndexOf("."));
      var suggest = document.querySelector('[data-scheme-suggest="' + CSS.escape(prefix) + '"]');
      var info = block.info || {};
      if (suggest) {
        suggest.textContent = info.suggestedMatch ? t("input.scheme_suggest",
          U.label(info.suggestedMatch === "last" ? "advanced.aux_code_match_last" : "advanced.aux_code_match_any")) : "";
      }
      var file = document.querySelector('[data-scheme-userfile="' + CSS.escape(prefix) + '"]');
      if (file) file.textContent = info.userFile ? t("input.scheme_user_file", info.userFile) : "";
      var shared = document.querySelector('[data-scheme-usershared="' + CSS.escape(prefix) + '"]');
      if (shared) shared.hidden = !!info.userFile;
    }
    function ask(ref) {
      askedFor = ref;
      B.call("schemes.info", { kind: kindName, ref: ref }).then(function (info) {
        if (askedFor !== ref) return;
        block.info = info;
        draw();
      }, function () {
        if (askedFor !== ref) return;
        block.info = null;
        draw();
      });
    }
    function update(view, shown) {
      document.querySelectorAll(scope).forEach(function (el) { el.hidden = !shown; });
      var ref = view.values[schemePath];
      wanted = ref || null;
      if (!shown || !ref) return;
      if (ref !== askedFor) { ask(ref); return; }
      if (block.info && !document.querySelector(scope + " .row") && rowsHtml(block.info, "foot")) draw();  // the panel was drawn again
    }
    // After a button: ask about the scheme the panel shows now (a deleted one in use fell back, and
    // that view may have come before the button's answer).
    block.again = function () { if (wanted || askedFor) ask(wanted || askedFor); };
    return { head: function () { return part("head"); }, foot: function () { return part("foot"); }, update: update,
      reset: function () { askedFor = null; wanted = null; block.info = null; } };
  }

  function failed(e) {
    if (!e || e.code === "busy") return;
    U.sheet(t("window.title"), e.text || t("web.invalid_value"), [{ id: "ok", text: t("button.ok"), primary: true }]);
  }
  function said(a) { if (a && a.text) U.toast(a.text); }

  function onClick(e) {
    var b = e.target.closest && e.target.closest("[data-scheme-op]");
    if (!b) return false;
    var holder = b.closest("[data-scheme-block]");
    var block = holder && blocks[holder.getAttribute("data-scheme-block")];
    var info = block && block.info;
    if (!info) return true;
    var args = { kind: block.kind, ref: info.ref };
    var op = b.getAttribute("data-scheme-op");
    if (op === "view") {
      B.call("schemes.view", args).then(function (a) {
        U.sheet(info.name, a.text || "", [{ id: "ok", text: t("button.ok"), primary: true }]);
      }, failed);
    } else if (op === "export") {
      B.call("schemes.export", args).then(function (a) { if (a && !a.cancelled) said(a); }, failed);
    } else if (op === "folder") {
      B.call("schemes.openFolder", args).then(function (a) { if (a && a.testMode) U.toast(t("web.test_mode_note")); }, failed);
    } else if (op === "recheck") {
      B.call("schemes.recheck", args).then(function (a) {
        if (a && a.text) U.sheet(info.name, a.text, [{ id: "ok", text: t("button.ok"), primary: true }]);
        block.again();
      }, failed);
    } else if (op === "reimport") {
      // The same id replaces it (the methods using it keep it); another id is a new scheme.
      window.ZhiyiSchemes.import(block.path, info.id || String(info.ref).replace(/^custom:/, "")).then(block.again);
    } else if (op === "delete") {
      U.confirm(t("scheme.delete"), info.deleteText, { ok: t("scheme.delete"), danger: true }).then(function (yes) {
        if (!yes) return;
        B.call("schemes.delete", args).then(function (a) { said(a); block.again(); }, failed);
      });
    }
    return true;
  }

  window.ZhiyiSchemeBlock = { create: create, onClick: onClick, rowsHtml: rowsHtml };
})();
