// The About page (INVENTORY §3.13): name, version and licence, tagline, the official website and the
// three links of the Win32 page (editor_about_panel.cc). The links' addresses stay in the program
// (web_api_basic.cc about.openLink; DESIGN §4.4); right click copies one. Once Traditional's data is
// installed (view.input.hantReady) a card names its third-party sources (ZHUYIN_JYUTPING_DESIGN §7, §10):
// each with its source, its authors, its licence (a link: CC BY 4.0 asks for one) and what was changed,
// and where the full notices are (THIRD_PARTY_NOTICES.txt and licenses\ of the install folder).
// How a page module is written: the top of ui.js.
(function () {
  "use strict";
  var U = window.ZhiyiUI;
  var B = window.ZhiyiBridge;
  var t = U.t, esc = U.esc, label = U.label, row = U.row;

  // The link's name in the program, its text, what it shows.
  var LINKS = [
    { link: "website", key: "about.website", shown: "dd1000001000.github.io/zhiyi" },
    { link: "project", key: "about.project", shown: "github.com/dd1000001000/zhiyi_ime" },
    { link: "upstream", key: "about.based_on", shown: "github.com/deanxyuan/cxx-ime" },
    { link: "glossary", key: "about.glossary", shown: "github.com/dd1000001000/zhiyi-glossary" },
  ];
  // Traditional's data sources (the Zhuyin and Jyutping panels show the same lines): `desc` who made it
  // and what was changed, `license` the licence's link (none: public domain).
  var DATA_LINKS = [
    { link: "libchewing_data", key: "about.data_zhuyin", desc: "about.data_zhuyin_by", shown: "github.com/chewing/libchewing-data",
      license: { link: "lgpl_2_1", shown: "LGPL-2.1+" } },
    { link: "rime_cantonese", key: "about.data_jyutping", desc: "about.data_jyutping_by", shown: "github.com/rime/rime-cantonese",
      license: { link: "cc_by_4", shown: "CC BY 4.0" } },
    { link: "wordshk", key: "about.data_wordshk", desc: "about.data_wordshk_by", shown: "words" + ".hk" },  // (split: the static check reads "a.b" as a text key)
  ];
  var version = "";

  function linkButton(link, shown) {
    return '<button type="button" class="link about-link" data-about-link="' + link + '">' + esc(shown) +
      U.svg('<path d="M4.5 2.5h5v5M9.5 2.5 3 9"/>', "0 0 12 12") + "</button>";
  }
  function linkRow(l, o) {
    return row({ anchor: o.anchor, title: esc(label(l.key)), desc: l.desc ? esc(t(l.desc)) : "",
      ctl: linkButton(l.link, l.shown) + (l.license ? linkButton(l.license.link, l.license.shown) : "") });
  }
  // The user group: its number, which a click copies.
  function groupRow() {
    return row({ title: esc(label("about.qq_group")), ctl: '<button type="button" class="link" data-about-copy="qq_group" title="' +
      esc(t("about.copy_number")) + '">477643111</button>' });
  }
  function dataCard() {
    var rows = DATA_LINKS.map(function (l, i) { return linkRow(l, i ? {} : { anchor: "about-data" }); }).join("");
    return U.section(t("about.card_data"), U.card(rows + row({ title: esc(t("about.data_notices")) })));
  }

  function render(p) {
    var hero = row({ anchor: "about-version", cls: "about-hero",
      // The app's own mark (the page head already shows the About icon).
      title: '<span class="app-mark about-mark" aria-hidden="true">知</span><span class="about-name">' + esc(t("app.name")) + "</span>",
      desc: '<span class="about-version" id="about-version"></span><span class="about-tagline">' + esc(t("about.tagline")) + "</span>" });
    var links = LINKS.map(function (l, i) { return linkRow(l, i ? {} : { anchor: "about-links" }); }).join("");
    var v = window.ZhiyiApp.view();
    var hant = !!(v && v.input && v.input.hantReady);
    var data = hant ? dataCard() : "";
    return U.pageHead(p) + U.section("", U.card(hero)) +
      U.section(t("about.card_links"), U.card(links + groupRow())) + data;
  }

  function paintVersion() {
    var el = document.getElementById("about-version");
    if (el) el.textContent = label("about.version") + " " + version + " · GPL-3.0";
  }

  var root = null;
  function copyNumber(name) {
    B.call("about.copyLink", { link: name }).then(function () { U.toast(t("about.number_copied")); },
      function (err) { U.toast((err && err.text) || t("about.copy_failed"), "error"); });
  }
  function onClick(e) {
    var number = e.target.closest("[data-about-copy]");
    if (number) return copyNumber(number.dataset.aboutCopy);
    var a = e.target.closest("[data-about-link]");
    if (!a) return;
    B.call("about.openLink", { link: a.dataset.aboutLink }).catch(function (err) { U.toast((err && err.text) || t("about.open_failed"), "error"); });
  }
  function onContextMenu(e) {
    var a = e.target.closest("[data-about-link]");
    if (!a) return;
    e.preventDefault();
    U.showMenu(a, [{ v: "copy", text: t("about.copy_link") }], null, function () {
      B.call("about.copyLink", { link: a.dataset.aboutLink }).then(function () { U.toast(t("about.copy_link")); },
        function (err) { U.toast((err && err.text) || t("about.copy_failed"), "error"); });
    });
  }
  function mount(el) {
    root = el;
    el.addEventListener("click", onClick);
    el.addEventListener("contextmenu", onContextMenu);
    var v = window.ZhiyiApp.view();
    version = (v && v.update && v.update.current) || version;
    paintVersion();
  }
  function unmount() {
    if (root) { root.removeEventListener("click", onClick); root.removeEventListener("contextmenu", onContextMenu); }
    root = null;
  }
  function update(view) {
    if (view && view.update && view.update.current) { version = view.update.current; paintVersion(); }
  }

  // Settings search (search.js): one entry per row, `id` = the row's anchor (U.row({anchor})).
  var search = [
    { id: "about-version", title: "about.version", options: ["about.tagline"], keywords: "版本 关于 许可 GPL license version" },
    { id: "about-links", title: "about.card_links", options: ["about.website", "about.project", "about.based_on", "about.glossary", "about.qq_group"], keywords: "QQ 交流群 群号 官网 website GitHub 项目主页 CxxIME 链接 homepage" },
    { id: "about-data", title: "about.card_data", options: ["about.data_zhuyin", "about.data_jyutping", "about.data_wordshk"],
      keywords: "数据来源 署名 许可 第三方 注音 粤拼 粵拼 rime-cantonese libchewing wordshk CC BY LGPL attribution license third-party" },
  ];

  window.ZhiyiPages.register({ id: "about", render: render, update: update, mount: mount, unmount: unmount, search: search });
})();
