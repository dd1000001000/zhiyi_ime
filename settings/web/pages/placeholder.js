// Pages not in the WebView2 window yet (DESIGN §11): a card that opens the Win32 window there.
(function () {
  "use strict";
  var U = window.ZhiyiUI;
  var t = U.t, esc = U.esc;

  function render(p) {
    return U.pageHead(p) + U.card('<div class="empty">' + U.tile(p) + "<h3>" + esc(t("web.legacy_title")) + "</h3>" +
      '<div class="empty-text">' + esc(t("web.legacy_text")) + "</div>" +
      '<button type="button" class="btn btn-primary" data-act="legacy" data-page="' + p.id + '">' + esc(t("web.legacy_open")) + "</button></div>");
  }

  window.ZhiyiPlaceholder = { render: render };
})();
