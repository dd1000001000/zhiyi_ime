// The General page (DESIGN §11 step 3): symbols and emoji, the context model, the window and start-up,
// checked again in C++ (config.set, settings_view_model.cc). Since #62 the input methods and their
// settings are on the Languages & input page (pages/input.js). How a page
// module is written: the top of ui.js; its search entries: search.js.
(function () {
  "use strict";
  var U = window.ZhiyiUI;
  var t = U.t, esc = U.esc, label = U.label, row = U.row;

  // The items of a list, from the view the host sent.
  function options(path, view) {
    var list = (view.options && view.options[path]) || [];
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
    if (path === "laya.promote_position") {
      return [{ v: 1, text: t("general.promote_first") }, { v: 2, text: t("general.promote_second") }];
    }
    return [];
  }

  function render(p) {
    var symbols = U.card(
      row({ anchor: "emoji", title: esc(t("general.emoji_candidates")), desc: esc(t("general.emoji_hint")), ctl: U.sw("engine.emoji_candidates") }) +
      row({ anchor: "slash", title: esc(t("general.slash_symbols")), desc: esc(t("general.slash_symbols_hint")), ctl: U.sw("engine.slash_symbols") }) +
      row({ anchor: "auto-pair", title: esc(label("punct.auto_pair")), desc: esc(t("punct.auto_pair_hint")), ctl: U.sw("punctuation.auto_pair") })
    );
    var recommend = U.card(
      // Issue #95: three independent switches, no master (each also holds the plugin chosen for it).
      row({ anchor: "laya", title: esc(t("general.laya_rank")), desc: esc(t("general.laya_rank_hint")), ctl: U.sw("laya.rank") }) +
      // Where the starred word goes (issue #95): first, or second after the engine's own first word.
      row({ anchor: "promote-position", cls: "child", attrs: ' data-on="laya.promote_position"', title: esc(t("general.promote_position")), desc: esc(t("general.promote_position_hint")), ctl: U.sel("laya.promote_position") }) +
      row({ anchor: "laya-compose", title: esc(t("general.laya_compose")), desc: esc(t("general.laya_compose_hint")), ctl: U.sw("laya.compose") }) +
      row({ anchor: "exact-pinyin", cls: "child", attrs: ' data-on="laya.exact_pinyin_first"', title: esc(t("general.exact_pinyin")), desc: esc(t("general.exact_pinyin_hint")), ctl: U.sw("laya.exact_pinyin_first") }) +
      row({ anchor: "next-words", title: esc(t("general.next_words")), desc: esc(t("general.next_words_hint")), ctl: U.sw("laya.next_words") }) +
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
      row({ anchor: "language-notice", title: esc(t("general.language_notice")), desc: esc(t("general.language_notice_hint")), ctl: U.sw("style.language_notice") }) +
      row({ anchor: "autostart", title: esc(t("general.autostart")), desc: esc(t("general.autostart_hint")), ctl: U.sw("startup.autostart") })
    );
    var plugins = U.card(
      row({ anchor: "private-plugins", title: esc(t("general.private_plugins")), desc: esc(t("general.private_plugins_hint")), ctl: U.sw("plugins.in_private_boxes") })
    );
    return U.pageHead(p) +
      U.section(t("general.card_symbols"), symbols) +
      U.section(t("general.card_recommend"), recommend) +
      U.section(t("general.card_interface"), ui) +
      U.section(t("general.card_plugins"), plugins);
  }

  // After each view: the models line.
  function update(view) {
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
  function mount(el) { root = el; el.addEventListener("click", onClick); }
  function unmount() { if (root) root.removeEventListener("click", onClick); root = null; }

  // The settings search (search.js): one entry per row, `id` = the row's anchor.
  var search = [
    { id: "emoji", title: "general.emoji_candidates", desc: "general.emoji_hint", path: "engine.emoji_candidates", keywords: "表情 符号 emoji symbol" },
    { id: "slash", title: "general.slash_symbols", desc: "general.slash_symbols_hint", path: "engine.slash_symbols", keywords: "斜杠 符号输入 表情 slash symbol" },
    { id: "auto-pair", title: "punct.auto_pair", desc: "punct.auto_pair_hint", path: "punctuation.auto_pair", keywords: "成对 括号 引号 书名号 自动补全 配对 光标 pair bracket quote" },
    { id: "laya", title: "general.laya_rank", desc: "general.laya_rank_hint", path: "laya.rank", keywords: "上文 推荐 选词 星标 排序 模型 智能 model context rank star ai" },
    { id: "promote-position", title: "general.promote_position", desc: "general.promote_position_hint", path: "laya.promote_position",
      options: ["general.promote_first", "general.promote_second"], keywords: "星标 推荐 首位 第二位 首选 空格 位置 star pick first second position" },
    { id: "laya-compose", title: "general.laya_compose", desc: "general.laya_compose_hint", path: "laya.compose", keywords: "上文 组句 整句 长句 长拼音 模型 智能 sentence compose long model context ai" },
    { id: "exact-pinyin", title: "general.exact_pinyin", desc: "general.exact_pinyin_hint", path: "laya.exact_pinyin_first", keywords: "首位 拼音 exact" },
    { id: "next-words", title: "general.next_words", desc: "general.next_words_hint", path: "laya.next_words", keywords: "联想 续写 预测 上文 模型 next word prediction" },
    { id: "settings-theme", title: "general.settings_theme", desc: "general.settings_theme_hint", path: "ui.settings_theme",
      options: ["general.follow_system", "general.light", "general.dark"], keywords: "主题 外观 深色 浅色 暗色 夜间 theme dark light appearance" },
    { id: "language", title: "general.language", path: "ui.language", options: ["general.follow_system"], keywords: "语言 界面 English 中文 language interface" },
    { id: "language-notice", title: "general.language_notice", desc: "general.language_notice_hint", path: "style.language_notice", keywords: "切换语言 当前语言 光标 提示 中英 语言状态 language switch caret notice indicator" },
    { id: "autostart", title: "general.autostart", desc: "general.autostart_hint", path: "startup.autostart", keywords: "开机 启动 自启 startup boot" },
    { id: "private-plugins", title: "general.private_plugins", desc: "general.private_plugins_hint", path: "plugins.in_private_boxes", keywords: "插件 外掛 密码框 密碼框 无痕 無痕 隐私 隱私 私密 语音 語音 plugin password private incognito voice" },
  ];

  window.ZhiyiPages.register({ id: "general", render: render, options: options, update: update, mount: mount, unmount: unmount, search: search });
})();
