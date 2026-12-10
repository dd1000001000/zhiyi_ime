// The Fuzzy page (INVENTORY §3.3): every control of the Win32 page (editor_fuzzy_panel.cc), same
// config keys, checked again in C++ (config.set engine.fuzzy_pinyin / engine.fuzzy_groups,
// basic_view_model.cc). How a page module is written: the top of ui.js; its search entries: search.js.
(function () {
  "use strict";
  var U = window.ZhiyiUI;
  var t = U.t, esc = U.esc, row = U.row;

  // The ten pairs: bit = FuzzyGroup's bit (config.h); in two columns as the Win32 page.
  var INITIALS = [[0, "z = zh"], [1, "c = ch"], [2, "s = sh"], [3, "n = l"], [7, "l = r"], [8, "f = h"]];
  var FINALS = [[4, "an = ang"], [5, "en = eng"], [6, "in = ing"], [9, "wang = huang"]];

  function boxes(pairs) {
    return '<div class="fz-grid">' + pairs.map(function (p) {
      return '<button type="button" class="fz-box" role="checkbox" aria-checked="false" data-fz-bit="' + p[0] + '">' +
        '<span class="fz-check" aria-hidden="true">' + U.svg('<path d="M3 8.5 6.5 12 13 4.5"/>', "0 0 16 16") + "</span>" +
        '<span class="fz-text">' + esc(p[1]) + "</span></button>";
    }).join("") + "</div>";
  }

  function render(p) {
    return U.pageHead(p) + '<section class="section">' +
      U.card(row({ anchor: "fuzzy-enable", title: esc(t("fuzzy.enable")), desc: esc(t("fuzzy.hint")), ctl: U.sw("engine.fuzzy_pinyin") })) +
      U.card(
        row({ anchor: "fuzzy-initials", cls: "fz-row", attrs: ' data-on="engine.fuzzy_groups"', title: esc(t("fuzzy.initials")), ctl: boxes(INITIALS) }) +
        row({ anchor: "fuzzy-finals", cls: "fz-row", attrs: ' data-on="engine.fuzzy_groups"', title: esc(t("fuzzy.finals")), ctl: boxes(FINALS) })) +
      "</section>";
  }

  function update(view) {
    var mask = (view.values && view.values["engine.fuzzy_groups"]) || 0;
    var off = view.enabled && view.enabled["engine.fuzzy_groups"] === false;
    document.querySelectorAll("#page [data-fz-bit]").forEach(function (b) {
      b.setAttribute("aria-checked", String(!!(mask & (1 << Number(b.dataset.fzBit)))));
      if (off) b.setAttribute("aria-disabled", "true"); else b.removeAttribute("aria-disabled");
      b.tabIndex = off ? -1 : 0;
    });
  }

  var root = null;
  function onClick(e) {
    var b = e.target.closest("[data-fz-bit]");
    if (!b || b.getAttribute("aria-disabled") === "true") return;
    var view = window.ZhiyiApp.view();
    var mask = (view.values && view.values["engine.fuzzy_groups"]) || 0;
    window.ZhiyiApp.setValue("engine.fuzzy_groups", mask ^ (1 << Number(b.dataset.fzBit)));
  }
  function mount(el) { root = el; el.addEventListener("click", onClick); }
  function unmount() { if (root) root.removeEventListener("click", onClick); root = null; }

  // Settings search (search.js): one entry per row, `id` = the row's anchor (U.row({anchor})).
  var search = [
    { id: "fuzzy-enable", title: "fuzzy.enable", desc: "fuzzy.hint", path: "engine.fuzzy_pinyin", keywords: "模糊 前后鼻音 平翘舌 fuzzy" },
    { id: "fuzzy-initials", title: "fuzzy.initials", path: "engine.fuzzy_groups", keywords: "z=zh c=ch s=sh n=l l=r f=h 平舌 翘舌" },
    { id: "fuzzy-finals", title: "fuzzy.finals", path: "engine.fuzzy_groups", keywords: "an=ang en=eng in=ing wang=huang 前鼻音 后鼻音" },
  ];

  window.ZhiyiPages.register({ id: "fuzzy", render: render, update: update, mount: mount, unmount: unmount, search: search });
})();
