// A page made of cards: the Playground page, and the MCP card on the Advanced page. This file has what the
// cards share: the head (icon, name, one line, main switch) always shows, the rest opens under it, or
// (`page`) on a sub-page of its own, as a language's on the Languages & input page (input.js, input.css .in-*).
// How a page module is written: the top of ui.js.
//
// ZhiyiCards.register({id, cards, search, first}): registers the page; first(): html above the cards.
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

  function register(def) {
    var cards = def.cards;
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
        '<span aria-hidden="true">‹</span></button><nav class="in-crumbs" aria-label="' + esc(t("input.crumbs")) + '"><button type="button" class="link in-crumb" data-exp-home>' + esc(t("nav." + def.id)) + "</button>" + separator +
        (c.parent ? '<button type="button" class="link in-crumb" data-exp-back>' + esc(t(c.parent.title)) + "</button>" + separator : "") +
        '<span class="in-crumb" aria-current="page">' + esc(t(c.title)) + "</span></nav></div>" +
        '<h1 class="in-panel-title">' + esc(t(c.title)) + "</h1>" + c.html() + "</div>";
    }
    function render(p) {
      sub = null;  // a page opens on its list
      return '<div id="exp-list">' + U.pageHead(p) + (def.first ? def.first() : "") + cards.map(card).join("") + "</div>" + pages.map(page).join("");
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

    window.ZhiyiPages.register({ id: def.id, render: render, update: update, mount: mount, unmount: unmount, options: options, key: key,
      home: function () { home(false); }, panels: panels, reveal: reveal, search: def.search });
  }

  window.ZhiyiCards = { register: register };
})();
