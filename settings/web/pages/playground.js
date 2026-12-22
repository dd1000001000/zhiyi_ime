// The Playground page: experiments, one card each (settings/web/playground/<name>.js). This file has the
// card they share: the head (icon, name, one line, main switch) always shows, the rest opens under it.
// A new experiment: its file, a line in `cards` and its search entries here. How a page module is
// written: the top of ui.js.
//
// A card: {id, icon, title, desc, path, anchor, html(), mount(el), unmount(), update(view), reveal(anchor)}
//   path: its main switch; anchor: the search place of the whole card. html() is drawn once, also while the
//   card is closed.
(function () {
  "use strict";
  var U = window.ZhiyiUI;
  var t = U.t, esc = U.esc;

  var cards = [
    window.ZhiyiMcp.create({ card: "mcp-enable", server: "mcp-server", methods: "mcp-methods", changes: "mcp-changes" }),
  ];
  var open = {};  // card id -> open; kept while the window is open
  var root = null;

  function card(c) {
    var id = "exp-" + c.id;
    return '<section class="card exp" data-exp="' + c.id + '" data-anchor="' + c.anchor + '"><div class="exp-head"><h2 class="exp-title">' +
      '<button type="button" class="exp-toggle" aria-controls="' + id + '"><span class="tile t-' + c.id + '">' + U.svg(c.icon) + "</span>" +
      '<span class="exp-text"><span class="row-title" id="' + id + '-t">' + esc(t(c.title)) + '</span><span class="row-desc" id="' + id + '-d">' + esc(t(c.desc)) + "</span></span>" +
      U.svg('<path d="M3 4.5 6 7.5 9 4.5"/>', "0 0 12 12") + "</button></h2>" + U.sw(c.path) + "</div>" +
      '<div class="exp-body" id="' + id + '">' + c.html() + "</div></section>";
  }
  function render(p) { return U.pageHead(p) + cards.map(card).join(""); }

  function show(c, on) {
    open[c.id] = on;
    var el = root.querySelector('[data-exp="' + c.id + '"]');
    el.classList.toggle("open", on);
    el.querySelector(".exp-toggle").setAttribute("aria-expanded", String(on));
    el.querySelector(".exp-body").hidden = !on;
    U.placeThumbs(true);
  }

  function onClick(e) {
    var el = e.target.closest("[data-exp]");
    if (!el) return;
    var c = cards.find(function (x) { return x.id === el.dataset.exp; });
    if (e.target.closest(".exp-toggle")) show(c, !open[c.id]);
    // Switched on (app.js sets the value after this): what it does is worth seeing.
    var sw = e.target.closest(".exp-head > .switch");
    if (sw && sw.getAttribute("aria-checked") === "false") show(c, true);
  }

  function mount(el) {
    root = el;
    cards.forEach(function (c) {
      var section = el.querySelector('[data-exp="' + c.id + '"]');
      var sw = section.querySelector(".exp-head > .switch");
      sw.setAttribute("aria-labelledby", "exp-" + c.id + "-t");
      sw.setAttribute("aria-describedby", "exp-" + c.id + "-d");
      show(c, !!open[c.id]);
      c.mount(section);
    });
    el.addEventListener("click", onClick);
  }
  function unmount() {
    root.removeEventListener("click", onClick);
    cards.forEach(function (c) { c.unmount(); });
    root = null;
  }
  function update(view) { cards.forEach(function (c) { c.update(view); }); }
  // A search result inside a card: the card opens first.
  function reveal(anchor) {
    cards.forEach(function (c) {
      if (anchor !== c.anchor && c.reveal(anchor)) show(c, true);
    });
  }

  // Settings search (search.js); each id is an anchor given to its card above.
  var search = [
    { id: "mcp-enable", title: "playground.mcp.title", desc: "playground.mcp.desc", path: "playground.mcp.enable", keywords: "人工智能 助手 智能体 代理 大模型 实验 agent assistant claude chatgpt experiment" },
    { id: "mcp-server", title: "playground.mcp.server", desc: "playground.mcp.server_desc", options: ["playground.mcp.copy_command", "playground.mcp.copy_json"], keywords: "连接 路径 命令 配置 stdio zhiyi-mcp.exe connect path command config" },
    { id: "mcp-methods", title: "playground.mcp.tab_methods", desc: "playground.mcp.reconnect", options: ["playground.mcp.list_settings", "playground.mcp.list_skins", "playground.mcp.list_changes", "playground.mcp.change_appearance", "playground.mcp.use_skin", "playground.mcp.change_typing",
      "playground.mcp.change_keys", "playground.mcp.change_languages", "playground.mcp.change_voice", "playground.mcp.change_translation", "playground.mcp.change_models", "playground.mcp.change_privacy", "playground.mcp.change_system"], keywords: "权限 工具 MCP AI permission tools" },
    { id: "mcp-changes", title: "playground.mcp.tab_changes", keywords: "AI 改过什么 记录 历史 MCP history log" },
  ];

  window.ZhiyiPages.register({ id: "playground", render: render, update: update, mount: mount, unmount: unmount, reveal: reveal, search: search });
})();
