// The Advanced page (INVENTORY §3.10): U and V modes, same config keys as the Win32 page
// (editor_advanced_panel.cc), and the MCP card (../playground/mcp.js, ../cards.js).
// Since #62 the aux-code options and the punctuation table are on the Languages & input page (each pinyin
// method's panel, the Chinese language's panel) and the paired symbols on the General page. How a page module is written: the top of ui.js.
(function () {
  "use strict";
  var U = window.ZhiyiUI;
  var t = U.t, esc = U.esc, label = U.label, row = U.row;

  function modes() {
    return U.section(t("advanced.card"), U.card(
      row({ anchor: "u-mode", title: esc(label("advanced.u_mode")), desc: esc(t("advanced.u_mode_hint")), ctl: U.sw("advanced.u_mode") }) +
      row({ anchor: "v-mode", title: esc(label("advanced.v_mode")), desc: esc(t("advanced.v_mode_hint")), ctl: U.sw("advanced.v_mode") })));
  }

  // Settings search (search.js): one entry per row, `id` = the row's anchor (U.row({anchor})), the card's below.
  var search = [
    { id: "u-mode", title: "advanced.u_mode", desc: "advanced.u_mode_hint", path: "advanced.u_mode", keywords: "U模式 笔画 拆字 生僻字 不认识的字 stroke" },
    { id: "v-mode", title: "advanced.v_mode", desc: "advanced.v_mode_hint", path: "advanced.v_mode", keywords: "V模式 数字 日期 计算器 大写金额 calculator" },
    { id: "mcp-enable", title: "playground.mcp.title", desc: "playground.mcp.desc", path: "playground.mcp.enable", keywords: "人工智能 助手 智能体 代理 大模型 agent assistant claude chatgpt" },
    { id: "mcp-server", title: "playground.mcp.server", desc: "playground.mcp.server_desc", options: ["playground.mcp.copy_command", "playground.mcp.copy_json"], keywords: "连接 路径 命令 配置 stdio zhiyi-mcp.exe connect path command config" },
    { id: "mcp-methods", title: "playground.mcp.tab_methods", desc: "playground.mcp.reconnect", options: ["playground.mcp.list_settings", "playground.mcp.list_skins", "playground.mcp.list_changes", "playground.mcp.change_appearance", "playground.mcp.use_skin", "playground.mcp.change_typing",
      "playground.mcp.change_keys", "playground.mcp.change_languages", "playground.mcp.change_voice", "playground.mcp.change_translation", "playground.mcp.change_models", "playground.mcp.change_system"], keywords: "权限 工具 MCP AI permission tools" },
    { id: "mcp-changes", title: "playground.mcp.tab_changes", keywords: "AI 改过什么 记录 历史 MCP history log" },
  ];

  window.ZhiyiCards.register({ id: "advanced", first: modes, cards: [
    window.ZhiyiMcp.create({ card: "mcp-enable", server: "mcp-server", methods: "mcp-methods", changes: "mcp-changes" }),
  ], search: search });
})();
