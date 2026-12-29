// The Playground page: experiments, one card each (settings/web/playground/<name>.js). This file has the
// card they share: the head (icon, name, one line, main switch) always shows, the rest opens under it, or
// (`page`) on a sub-page of its own, as a language's on the Languages & input page (input.js, input.css .in-*).
// A new experiment: its file, a line in `cards` and its search entries here. How a page module is
// written: the top of ui.js.
//
// A card: {id, icon, title, desc, path, anchor, html(), mount(el), unmount(), update(view), reveal(anchor)}
//   path: its main switch; anchor: the search place of the whole card. html() is drawn once, also while the
//   card is closed.
//   With a sub-page also {page: true, back (‹'s text), opened()}; mount() gets the sub-page. options(path, view):
//   its list boxes' items (ui.js). pages: sub-pages one level further, {id, title, back, anchor, html(),
//   reveal(anchor)}; a [data-exp-open="<id>"] button on the card's sub-page opens one.
(function () {
  "use strict";
  var U = window.ZhiyiUI;
  var t = U.t, esc = U.esc;

  var cards = [
    window.ZhiyiMcp.create({ card: "mcp-enable", server: "mcp-server", methods: "mcp-methods", changes: "mcp-changes" }),
    window.ZhiyiAdvanced.create({ enable: "uni-enable", model: "uni-model", files: "uni-files", offline: "uni-offline", device: "uni-device",
      mixed: "uni-mixed", hans: "uni-mixed-hans", en: "uni-mixed-en", hant: "uni-mixed-hant", space: "uni-mixed-space", expand: "uni-mixed-expand",
      correct: "uni-correct", shortcut: "uni-correct-key", memory: "uni-memory", auto: "uni-memory-auto", list: "uni-memory-list",
      choice: "uni-choice", predict: "uni-predict" }),
  ];
  var pages = [];  // the sub-pages; `parent`: the one it is opened from (none: the list)
  cards.forEach(function (c) {
    if (c.page) pages.push(c);
    (c.pages || []).forEach(function (p) { p.parent = c; pages.push(p); });
  });
  var open = {};  // card id -> open; kept while the window is open
  var root = null;
  var sub = null;     // the sub-page open (one of `pages`)
  var listTop = 0;    // where the list was scrolled to

  function card(c) {
    var id = "exp-" + c.id;
    return '<section class="card exp' + (c.page ? " exp-goes" : "") + '" data-exp="' + c.id + '"' + (c.page ? "" : ' data-anchor="' + c.anchor + '"') + '><div class="exp-head"><h2 class="exp-title">' +
      '<button type="button" class="exp-toggle"' + (c.page ? "" : ' aria-controls="' + id + '"') + '><span class="tile t-' + c.id + '">' + U.svg(c.icon) + "</span>" +
      '<span class="exp-text"><span class="row-title" id="' + id + '-t">' + esc(t(c.title)) + '</span><span class="row-desc" id="' + id + '-d">' + esc(t(c.desc)) + "</span></span>" +
      U.svg('<path d="M3 4.5 6 7.5 9 4.5"/>', "0 0 12 12") + "</button></h2>" + U.sw(c.path) + "</div>" +
      (c.page ? "" : '<div class="exp-body" id="' + id + '">' + c.html() + "</div>") + "</section>";
  }
  function page(c) {
    var separator = '<span class="in-crumb-sep" aria-hidden="true">›</span>';
    return '<div data-exp-page="' + c.id + '" hidden><div class="in-subhead"><button type="button" class="in-back" data-exp-back aria-label="' + esc(t(c.back)) + '" title="' + esc(t(c.back)) + '">' +
      '<span aria-hidden="true">‹</span></button><nav class="in-crumbs" aria-label="' + esc(t("input.crumbs")) + '"><button type="button" class="link in-crumb" data-exp-home>' + esc(t("nav.playground")) + "</button>" + separator +
      (c.parent ? '<button type="button" class="link in-crumb" data-exp-back>' + esc(t(c.parent.title)) + "</button>" + separator : "") +
      '<span class="in-crumb" aria-current="page">' + esc(t(c.title)) + "</span></nav></div>" +
      '<h1 class="in-panel-title">' + esc(t(c.title)) + "</h1>" + c.html() + "</div>";
  }
  function render(p) {
    sub = null;  // a page opens on its list
    return '<div id="exp-list">' + U.pageHead(p) + cards.map(card).join("") + "</div>" + pages.map(page).join("");
  }

  function show(c, on) {
    open[c.id] = on;
    var el = root.querySelector('[data-exp="' + c.id + '"]');
    el.classList.toggle("open", on);
    el.querySelector(".exp-toggle").setAttribute("aria-expanded", String(on));
    el.querySelector(".exp-body").hidden = !on;
    U.placeThumbs(true);
  }

  function content() { return document.getElementById("content"); }
  function place() {
    root.querySelector("#exp-list").hidden = !!sub;
    root.querySelectorAll("[data-exp-page]").forEach(function (el) { el.hidden = !sub || el.dataset.expPage !== sub.id; });
  }
  // `focus`: the keyboard lands on ‹.
  function enter(c, focus) {
    if (sub === c) return;
    if (!sub) listTop = content().scrollTop;
    sub = c;
    place();
    content().scrollTop = 0;
    if (focus) root.querySelector('[data-exp-page="' + c.id + '"] .in-back').focus({ preventScroll: true });
    U.placeThumbs(true);
    if (c.opened) c.opened();
  }
  // One level up. The list is scrolled where it was; `focus`: on what opened the sub-page.
  function back(focus) {
    if (!sub) return false;
    var c = sub;
    if (c.parent) {
      enter(c.parent);
      if (focus) root.querySelector('[data-exp-open="' + c.id + '"]').focus();
      return true;
    }
    sub = null;
    place();
    content().scrollTop = listTop;
    if (focus) root.querySelector('[data-exp="' + c.id + '"] .exp-toggle').focus({ preventScroll: true });
    return true;
  }
  function home(focus) { while (back(focus)) { /* up to the list */ } }
  // app.js asks first: Esc (not in a text box) or Alt+← leave a sub-page.
  function key(e) {
    if (!sub || e.defaultPrevented || e.ctrlKey || e.shiftKey) return false;
    var typing = e.target.closest && e.target.closest("input, textarea, [contenteditable]");
    return (e.key === "Escape" && !e.altKey && !typing) || (e.key === "ArrowLeft" && e.altKey) ? back(true) : false;
  }

  function onClick(e) {
    if (e.target.closest("[data-exp-back]")) { back(true); return; }
    if (e.target.closest("[data-exp-home]")) { home(true); return; }
    var opens = e.target.closest("[data-exp-open]");
    if (opens) { enter(pages.find(function (x) { return x.id === opens.dataset.expOpen; }), true); return; }
    var el = e.target.closest("[data-exp]");
    if (!el) return;
    var c = cards.find(function (x) { return x.id === el.dataset.exp; });
    if (e.target.closest(".exp-toggle")) { if (c.page) enter(c, true); else show(c, !open[c.id]); }
    // Switched on (app.js sets the value after this): what it does is worth seeing.
    var sw = e.target.closest(".exp-head > .switch");
    if (sw && sw.getAttribute("aria-checked") === "false") { if (c.page) enter(c, true); else show(c, true); }
  }

  function mount(el) {
    root = el;
    cards.forEach(function (c) {
      var section = el.querySelector('[data-exp="' + c.id + '"]');
      var sw = section.querySelector(".exp-head > .switch");
      sw.setAttribute("aria-labelledby", "exp-" + c.id + "-t");
      sw.setAttribute("aria-describedby", "exp-" + c.id + "-d");
      if (!c.page) show(c, !!open[c.id]);
      c.mount(c.page ? el.querySelector('[data-exp-page="' + c.id + '"]') : section);
    });
    el.addEventListener("click", onClick);
  }
  function unmount() {
    root.removeEventListener("click", onClick);
    cards.forEach(function (c) { c.unmount(); });
    root = null;
  }
  function update(view) { cards.forEach(function (c) { c.update(view); }); }
  function options(path, view) {
    return cards.reduce(function (list, c) { return list || (c.options && c.options(path, view)); }, null) || [];
  }
  // A search result inside a card: the card or its sub-page opens first.
  function reveal(anchor) {
    var c = pages.concat(cards).find(function (x) { return x.anchor === anchor || x.reveal(anchor); });
    if (!c) return;
    if (pages.indexOf(c) >= 0) { enter(c); return; }
    home(false);
    if (anchor !== c.anchor) show(c, true);
  }
  // The list, then each sub-page by its first place (the self-test).
  function panels() { return [null].concat(pages.map(function (c) { return c.anchor; })); }

  // Settings search (search.js); each id is an anchor given to its card above.
  var search = [
    { id: "mcp-enable", title: "playground.mcp.title", desc: "playground.mcp.desc", path: "playground.mcp.enable", keywords: "人工智能 助手 智能体 代理 大模型 实验 agent assistant claude chatgpt experiment" },
    { id: "mcp-server", title: "playground.mcp.server", desc: "playground.mcp.server_desc", options: ["playground.mcp.copy_command", "playground.mcp.copy_json"], keywords: "连接 路径 命令 配置 stdio zhiyi-mcp.exe connect path command config" },
    { id: "mcp-methods", title: "playground.mcp.tab_methods", desc: "playground.mcp.reconnect", options: ["playground.mcp.list_settings", "playground.mcp.list_skins", "playground.mcp.list_changes", "playground.mcp.change_appearance", "playground.mcp.use_skin", "playground.mcp.change_typing",
      "playground.mcp.change_keys", "playground.mcp.change_languages", "playground.mcp.change_voice", "playground.mcp.change_translation", "playground.mcp.change_models", "playground.mcp.change_system"], keywords: "权限 工具 MCP AI permission tools" },
    { id: "mcp-changes", title: "playground.mcp.tab_changes", keywords: "AI 改过什么 记录 历史 MCP history log" },
    { id: "uni-enable", title: "playground.uni.title", desc: "playground.uni.desc", path: "playground.uni.enable", keywords: "大模型 本地模型 本机 人工智能 实验 local model llm ai experiment" },
    { id: "uni-model", title: "playground.uni.model", path: "playground.uni.model", keywords: "高级模型 0.5B 1.7B 切换 大小 advanced model switch size" },
    { id: "uni-files", title: "playground.uni.files", options: ["learning.download", "learning.check", "learning.remove"], keywords: "高级模型 下载 更新 卸载 advanced model download update remove" },
    { id: "uni-offline", title: "offline.link", options: ["offline.import"], keywords: "高级模型 离线包 离线 导入 下载 魔搭 offline package import modelscope" },
    { id: "uni-device", title: "learning.translator_device", path: "playground.uni.device", keywords: "高级模型 显卡 GPU CPU 设备 速度 device speed" },
    { id: "uni-mixed", title: "playground.uni.mixed", desc: "playground.uni.mixed_desc", path: "playground.uni.mixed", keywords: "高级模型 拼音 英文 数字 整句 混合 中英混输 advanced model mixed pinyin english tab 自己的模型 插件 plugin own model" },
    { id: "uni-mixed-hans", title: "mcp.short_zh_hans", path: "methods.mixed.hans", options: ["input.m_full", "input.m_shuangpin"], keywords: "混输 简体 mixed typing simplified" },
    { id: "uni-mixed-en", title: "mcp.short_en", path: "methods.mixed.en", keywords: "混输 混輸 英文 代码 公式 mixed typing english code" },
    { id: "uni-mixed-hant", need: "", title: "mcp.short_zh_hant", path: "methods.mixed.hant", options: ["input.m_pinyin", "input.m_zhuyin", "input.m_jyutping"], keywords: "混输 繁體 混輸 mixed typing traditional" },
    { id: "uni-mixed-space", title: "playground.uni.mixed_space", path: "methods.mixed.space", keywords: "混输 空格 中英 mixed typing space between" },
    { id: "uni-mixed-expand", title: "playground.uni.mixed_expand", path: "methods.mixed.expand_on_down", keywords: "混输 混輸 展开 展開 下箭头 方向键 横排 mixed typing expand down arrow horizontal" },
    { id: "uni-correct", title: "playground.uni.correct", desc: "playground.uni.correct_desc", path: "playground.uni.correct.enable", keywords: "高级模型 改错 错字 错别字 润色 校对 整理 語病 correct proofread typo polish 自己的模型 插件 plugin own model" },
    { id: "uni-correct-key", title: "playground.uni.correct_key", path: "shortcuts.correct", keywords: "高级模型 改错 快捷键 按键 correct key hotkey shortcut" },
    { id: "uni-memory", title: "playground.uni.memory", desc: "playground.uni.memory_desc", path: "playground.uni.memory.enable", keywords: "高级模型 记忆 记住 个人信息 名字 advanced model memory notes" },
    { id: "uni-memory-auto", title: "playground.uni.memory_auto", desc: "playground.uni.memory_auto_desc", path: "playground.uni.memory.model_access", options: ["playground.uni.memory_can_read", "playground.uni.memory_can_add", "playground.uni.memory_can_edit"], keywords: "高级模型 记忆 记住 自动 权限 memory notes automatic permission 自己的模型 插件 plugin own model" },
    { id: "uni-memory-list", title: "playground.uni.memory_global", options: ["playground.uni.memory_add", "playground.uni.memory_others", "playground.uni.memory_changes", "playground.uni.memory_clear"], keywords: "高级模型 记忆 记住 个人信息 名字 memory notes" },
    { id: "uni-choice", title: "playground.uni.choice", desc: "playground.uni.choice_desc", path: "playground.uni.choice.enable", keywords: "高级模型 选词 候选 排序 advanced model word choice ranking 自己的模型 插件 plugin own model" },
    { id: "uni-predict", title: "playground.uni.predict", desc: "playground.uni.predict_desc", path: "playground.uni.predict.enable", keywords: "高级模型 联想 下一个词 advanced model next words 自己的模型 插件 plugin own model" },
  ];

  window.ZhiyiPages.register({ id: "playground", render: render, update: update, mount: mount, unmount: unmount, options: options, key: key,
    home: function () { home(false); }, panels: panels, reveal: reveal, search: search });
})();
