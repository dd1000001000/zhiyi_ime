// The Advanced page (INVENTORY §3.10): U and V modes, same config keys as the Win32 page
// (editor_advanced_panel.cc). Since #62 the aux-code options and the punctuation table are on the
// Languages & input page (each pinyin method's panel, the Chinese language's panel) and the paired
// symbols on the General page. How a page module is written: the top of ui.js.
(function () {
  "use strict";
  var U = window.ZhiyiUI;
  var t = U.t, esc = U.esc, label = U.label, row = U.row;

  function render(p) {
    var modes = U.card(
      row({ anchor: "u-mode", title: esc(label("advanced.u_mode")), desc: esc(t("advanced.u_mode_hint")), ctl: U.sw("advanced.u_mode") }) +
      row({ anchor: "v-mode", title: esc(label("advanced.v_mode")), desc: esc(t("advanced.v_mode_hint")), ctl: U.sw("advanced.v_mode") }));
    return U.pageHead(p) + U.section(t("advanced.card"), modes);
  }

  // Settings search (search.js): one entry per row, `id` = the row's anchor (U.row({anchor})).
  var search = [
    { id: "u-mode", title: "advanced.u_mode", desc: "advanced.u_mode_hint", path: "advanced.u_mode", keywords: "U模式 笔画 拆字 生僻字 不认识的字 stroke" },
    { id: "v-mode", title: "advanced.v_mode", desc: "advanced.v_mode_hint", path: "advanced.v_mode", keywords: "V模式 数字 日期 计算器 大写金额 calculator" },
  ];

  window.ZhiyiPages.register({ id: "advanced", render: render, search: search });
})();
