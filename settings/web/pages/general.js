// The General page (DESIGN §11 step 3): every control of the Win32 page (editor_general_panel.cc),
// same config keys, checked again in C++ (config.set, settings_view_model.cc). How a page module
// is written: the top of ui.js; its search entries: search.js.
(function () {
  "use strict";
  var U = window.ZhiyiUI;
  var B = window.ZhiyiBridge;
  var t = U.t, esc = U.esc, label = U.label, row = U.row;

  function schemeText(item, kind) {
    if (item.key) return t(item.key);
    if (item.missing) {
      // What the IME uses meanwhile: Xiaohe for shuangpin, no aux codes (as label_of()).
      return t("scheme.missing_row", item.name || item.v, t(kind === "shuangpin" ? "general.shuangpin_xiaohe" : "scheme.no_aux"));
    }
    return t("scheme.imported_row", item.name || item.v);
  }

  // The items of a list, from the view the host sent.
  function options(path, view) {
    var list = (view.options && view.options[path]) || [];
    if (path === "engine.shuangpin_scheme" || path === "advanced.aux_code_scheme") {
      var kind = path === "engine.shuangpin_scheme" ? "shuangpin" : "aux";
      return list.map(function (item) { return { v: item.v, text: schemeText(item, kind) }; });
    }
    if (path === "ui.language") {
      var out = [];
      list.forEach(function (item, i) {
        if (item.v === "auto") out.push({ v: "auto", text: t("general.follow_system") });
        else {
          if (i > 0 && out.length === 1) out.push({ sep: true });
          out.push({ v: item.v, text: item.name || item.v });
        }
      });
      return out;
    }
    return [];
  }

  function schemeButtons(kind) {
    return U.btn(t("scheme.import"), "scheme-import", ' data-scheme="' + kind + '"') +
      U.btn(t("scheme.manage"), "scheme-manage", ' data-scheme="' + kind + '"');
  }

  // The shuangpin keyboard under the scheme (2026-12-11): a MacBook's main block without the
  // function row and the arrows. A key is its character, or [legend, width in keys] for one that
  // types no character (the legends are the keycaps', as printed on Chinese Macs too). Letter keys
  // (and ; when the scheme uses it) show what the scheme types with them, from the host
  // (schemes.keys: the compiled scheme, any scheme, imported ones too).
  var KEY_ROWS = [
    "`1234567890-=".split("").concat([["delete", 1.5]]),
    [["tab", 1.5]].concat("qwertyuiop[]\\".split("")),
    [["caps lock", 1.75]].concat("asdfghjkl;'".split(""), [["return", 1.75]]),
    [["shift", 2.25]].concat("zxcvbnm,./".split(""), [["shift", 2.25]]),
    [["fn", 1], ["control", 1.25], ["option", 1.25], ["command", 1.5], ["", 5.5], ["command", 1.5], ["option", 1.25], ["control", 1.25]],
  ];

  function keyboardHtml(map) {
    var keys = map.keys || {};
    return KEY_ROWS.map(function (keyRow) {
      return '<div class="kb-row">' + keyRow.map(function (k, i) {
        if (typeof k !== "string") {
          var side = i > keyRow.length / 2 ? " kb-right" : "";
          return '<div class="kb-key kb-mod kb-w' + String(k[1]).replace(".", "_") + side + '" aria-hidden="true"><span class="kb-cap">' + esc(k[0]) + "</span></div>";
        }
        var m = keys[k] || { initials: [], finals: [] };
        var sub = m.initials.map(function (s) { return '<span class="kb-ini">' + esc(s) + "</span>"; }).join("") +
          m.finals.map(function (s) { return '<span class="kb-fin">' + esc(s) + "</span>"; }).join("") +
          (map.zeroKey === k ? '<span class="kb-zero">' + esc(t("general.shuangpin_zero_key")) + "</span>" : "");
        return '<div class="kb-key' + (sub ? " kb-used" : "") + '" data-key="' + esc(k) + '"><span class="kb-cap">' + esc(k.toUpperCase()) + "</span>" +
          (sub ? '<span class="kb-map">' + sub + "</span>" : "") + "</div>";
      }).join("") + "</div>";
    }).join("");
  }

  // Shown while the input style is shuangpin; the keys' legends are asked for again when the scheme
  // changes (until they come, or if they cannot, the previous ones or plain keys).
  var kbRef = null;
  function updateKeyboard(view) {
    var wrap = document.getElementById("sp-kbd-wrap");
    if (!wrap) return;
    var on = view.values["engine.input_style"] === "shuangpin";
    var ref = view.values["engine.shuangpin_scheme"];
    wrap.classList.toggle("closed", !on);
    if (!on || ref === kbRef) return;
    kbRef = ref;
    var draw = function (map) {
      var el = document.getElementById("sp-kbd");
      if (el && kbRef === ref) el.innerHTML = keyboardHtml(map);
    };
    B.call("schemes.keys", { ref: ref }).then(draw, function () { draw({}); });
  }

  function render(p) {
    var chinese = U.card(
      row({ anchor: "input-style", title: esc(label("general.chinese_input")), desc: esc(t("general.input_style_hint")),
        ctl: U.seg("engine.input_style", [["full", "general.full_pinyin"], ["initials", "general.initials"], ["wubi", "general.wubi"], ["shuangpin", "general.shuangpin"], ["shape", "general.shape"]]) }) +
      row({ anchor: "shuangpin-scheme", title: esc(label("general.shuangpin_scheme")), ctl: U.sel("engine.shuangpin_scheme", "wide") + schemeButtons("shuangpin") }) +
      '<div class="collapsible closed sp-kbd-wrap" id="sp-kbd-wrap"><div class="inner"><div class="sp-kbd" id="sp-kbd" role="group" aria-label="' +
        esc(t("general.shuangpin_keyboard")) + '">' + keyboardHtml({}) + "</div></div></div>" +
      row({ anchor: "aux-code", title: esc(label("general.aux_code")), desc: esc(t("general.aux_code_hint")), ctl: U.sw("advanced.aux_code") }) +
      U.collapsible("advanced.aux_code",
        row({ anchor: "aux-scheme", cls: "child", title: esc(t("advanced.aux_code_scheme")), desc: "", descCls: "status-line", descAttrs: ' id="aux-status"',
          ctl: U.sel("advanced.aux_code_scheme", "wide") + schemeButtons("aux") }))
    );
    var english = U.card(
      row({ anchor: "english-input", title: esc(label("general.english_input")), desc: esc(t("general.english_input_hint")),
        ctl: U.seg("english.word_mode", [[true, "general.english_words"], [false, "general.english_letters"]]) }) +
      row({ anchor: "english-correction", title: esc(t("general.english_correction")), desc: esc(t("general.english_correction_hint")), ctl: U.sw("english.correction") }) +
      row({ anchor: "auto-space", title: esc(t("general.auto_space")), desc: esc(t("general.auto_space_hint")), ctl: U.sw("engine.auto_space") }) +
      row({ anchor: "english-mixed", title: esc(t("general.english_mixed")), desc: esc(t("general.english_mixed_hint")), ctl: U.sw("english.mixed_in_sentence") }) +
      row({ anchor: "emoji", title: esc(t("general.emoji_candidates")), desc: esc(t("general.emoji_hint")), ctl: U.sw("engine.emoji_candidates") }) +
      row({ anchor: "slash", title: esc(t("general.slash_symbols")), desc: esc(t("general.slash_symbols_hint")), ctl: U.sw("engine.slash_symbols") })
    );
    var recommend = U.card(
      row({ anchor: "laya", title: esc(t("general.laya_enable")), desc: esc(t("general.laya_hint")), ctl: U.sw("laya.enable") }) +
      row({ anchor: "exact-pinyin", cls: "child", attrs: ' data-on="laya.exact_pinyin_first"', title: esc(t("general.exact_pinyin")), desc: esc(t("general.exact_pinyin_hint")), ctl: U.sw("laya.exact_pinyin_first") }) +
      row({ anchor: "next-words", cls: "child", attrs: ' data-on="laya.next_words"', title: esc(t("general.next_words")), desc: esc(t("general.next_words_hint")), ctl: U.sw("laya.next_words") }) +
      // 2026-12-10 (dev/settings_models_pages/DESIGN.md 2.1): which model serves each, from the first view
      // (view.models; no models.state here: this is the start page).
      '<div class="card-foot gp-using" data-anchor="laya-using"><div class="mc-using"><span class="mc-using-text" id="gp-using"></span>' +
      U.btn(t("models.change_model"), "change-model") + '</div><div class="gp-plugin-note" id="gp-plugin-note" hidden></div></div>'
    );
    var ui = U.card(
      // User 2026-12-09: follow the system (the default), light or dark.
      row({ anchor: "settings-theme", title: esc(label("general.settings_theme")), desc: esc(t("general.settings_theme_hint")),
        ctl: U.seg("ui.settings_theme", [["system", "general.follow_system"], ["light", "general.light"], ["dark", "general.dark"]]) }) +
      row({ anchor: "language", title: esc(label("general.language")), ctl: U.sel("ui.language") }) +
      row({ anchor: "autostart", title: esc(t("general.autostart")), desc: esc(t("general.autostart_hint")), ctl: U.sw("startup.autostart") })
    );
    return U.pageHead(p) +
      U.section(t("general.card_input"), chinese + english) +
      U.section(t("general.card_recommend"), recommend) +
      U.section(t("general.card_interface"), ui);
  }

  // After each view: the shuangpin keyboard; the aux scheme's data line; the models line.
  function update(view) {
    updateKeyboard(view);
    var el = document.getElementById("aux-status");
    if (el) el.textContent = view.auxStatus ? U.msg(view.auxStatus) : "";
    var m = view.models;
    var line = document.getElementById("gp-using");
    if (!m || !m.using || !line) return;
    var text = t("models.now_using_laya", m.using.rank, m.using.compose, m.using.next);
    if (line.textContent !== text) line.textContent = text;
    // A plugin that ranks or composes: the switch above only covers Zhiyi's own model (plain words).
    var names = [];
    ["rank", "compose"].forEach(function (r) {
      if (m.rows && m.rows[r] && m.rows[r].plugin && names.indexOf(m.using[r]) < 0) names.push(m.using[r]);
    });
    var note = document.getElementById("gp-plugin-note");
    if (note) {
      var said = names.length ? t("models.plugin_owns_laya", names.join(t("models.name_sep"))) : "";
      if (note.textContent !== said) note.textContent = said;
      note.hidden = !said;
    }
  }

  var root = null;
  function onClick(e) {
    var a = e.target.closest('[data-act="change-model"]');
    if (a) window.ZhiyiApp.goTo("models", "model-rank");
  }
  function mount(el) { root = el; kbRef = null; el.addEventListener("click", onClick); }
  function unmount() { if (root) root.removeEventListener("click", onClick); root = null; kbRef = null; }

  // The settings search (search.js): one entry per row, `id` = the row's anchor.
  var search = [
    { id: "input-style", title: "general.chinese_input", desc: "general.input_style_hint", path: "engine.input_style",
        options: ["general.full_pinyin", "general.initials", "general.wubi", "general.shuangpin", "general.shape"], keywords: "拼音 简拼 输入方式 形码 小鹤音形 pinyin input method shape" },
    { id: "shuangpin-scheme", title: "general.shuangpin_scheme", path: "engine.shuangpin_scheme",
      options: ["general.shuangpin_microsoft", "general.shuangpin_xiaohe", "general.shuangpin_ziranma", "general.shuangpin_sogou", "general.shuangpin_abc", "scheme.import", "scheme.manage"],
      keywords: "方案 导入 管理 键盘 键位 键位图 double pinyin scheme layout keyboard key map" },
    { id: "aux-code", title: "general.aux_code", desc: "general.aux_code_hint", path: "advanced.aux_code", keywords: "形码 选字 aux code shape code auxiliary code" },
    { id: "aux-scheme", title: "advanced.aux_code_scheme", path: "advanced.aux_code_scheme",
      options: ["advanced.aux_code_scheme_components", "advanced.aux_code_scheme_wubi", "advanced.aux_code_scheme_strokes", "advanced.aux_code_scheme_user"],
      keywords: "辅助码方案 部件 笔画 五笔 aux scheme auxiliary code" },
    { id: "english-input", title: "general.english_input", desc: "general.english_input_hint", path: "english.word_mode",
      options: ["general.english_words", "general.english_letters"], keywords: "英文模式 english mode" },
    { id: "english-correction", title: "general.english_correction", desc: "general.english_correction_hint", path: "english.correction", keywords: "拼写 纠错 spelling spell check" },
    { id: "auto-space", title: "general.auto_space", desc: "general.auto_space_hint", path: "engine.auto_space", keywords: "空格 space" },
    { id: "english-mixed", title: "general.english_mixed", desc: "general.english_mixed_hint", path: "english.mixed_in_sentence", keywords: "中英混输 混合 mixed english chinese" },
    { id: "emoji", title: "general.emoji_candidates", desc: "general.emoji_hint", path: "engine.emoji_candidates", keywords: "表情 符号 emoji symbol" },
    { id: "slash", title: "general.slash_symbols", desc: "general.slash_symbols_hint", path: "engine.slash_symbols", keywords: "斜杠 符号输入 表情 slash symbol" },
    { id: "laya", title: "general.laya_enable", desc: "general.laya_hint", path: "laya.enable", keywords: "上文 推荐 模型 组句 整句 智能 model context ai" },
    { id: "exact-pinyin", title: "general.exact_pinyin", desc: "general.exact_pinyin_hint", path: "laya.exact_pinyin_first", keywords: "首位 拼音 exact" },
    { id: "next-words", title: "general.next_words", desc: "general.next_words_hint", path: "laya.next_words", keywords: "联想 续写 预测 next word prediction" },
    { id: "settings-theme", title: "general.settings_theme", desc: "general.settings_theme_hint", path: "ui.settings_theme",
      options: ["general.follow_system", "general.light", "general.dark"], keywords: "主题 外观 深色 浅色 暗色 夜间 theme dark light appearance" },
    { id: "language", title: "general.language", path: "ui.language", options: ["general.follow_system"], keywords: "语言 界面 English 中文 language interface" },
    { id: "autostart", title: "general.autostart", desc: "general.autostart_hint", path: "startup.autostart", keywords: "开机 启动 自启 startup boot" },
  ];

  window.ZhiyiPages.register({ id: "general", render: render, options: options, update: update, mount: mount, unmount: unmount, search: search });
})();
