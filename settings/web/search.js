// Settings search (user 2026-12-09: searching 辅助码 found nothing, the box matched page names only).
// Every row of every page is an entry, declared next to the page in its module:
//
//   ZhiyiPages.register({id: "general", ..., search: [
//     { id: "aux-code",               // the row's anchor: U.row({anchor: "aux-code"}) -> data-anchor
//       title: "general.aux_code",    // ui.*.json key: the result shows "<page> › <title>"
//       desc: "general.autostart_hint",         // optional key
//       options: ["advanced.aux_code_scheme_wubi", ...],  // optional keys: choices, buttons of the row
//       path: "advanced.aux_code",              // optional config key (matched as typed)
//       keywords: "形码 选字 aux code",        // optional words of our own, Chinese and English
//       need: "zhuyin" },                       // optional: hidden unless Traditional (and this method) is installed
//   ]})
//
// Every page is an entry too (its nav.<id> name). test/settings/check_settings_web.py checks that every
// key is in both ui.*.json, and with --live that every anchor of a page is on the page when it is drawn.
//
// Matching: case-insensitive substrings of the zh-CN, zh-TW and en-US texts (all three, whatever the
// interface language: app.searchStrings) of title, options, keywords, description and path, and the
// pinyin of the Chinese title, full or initials ("fuzhuma", "fzm" -> 辅助码 / 輔助碼; pinyin.js,
// generated; under a Chinese interface the title shown, else the zh-CN one). Several
// words: each must match. Results: up to 12, ranked title > pinyin > keywords > options >
// description > path; ↑ ↓ Enter Esc; choosing one opens the page, scrolls the row into view and
// flashes it (app.js goTo; no motion under prefers-reduced-motion). The line under a result shows
// what matched, in the interface's language only: never a config path, of the keywords only the
// word that matched, no Chinese text under the English interface.
//
// Old places (issue #62): the Fuzzy page and the input rows of the General and Advanced pages moved
// to the Languages & input page. In 1.9.6 the MCP card moved from the Playground to the Advanced page.
// resolve(page, anchor) gives the new place of an old page id or "page#anchor" (ALIASES below); app.js uses it for every page it is asked to open (the IME, tests,
// links) and every goTo.
(function () {
  "use strict";
  var U = window.ZhiyiUI;
  var B = window.ZhiyiBridge;
  var PINYIN = window.ZhiyiPinyin || {};
  var MAX_RESULTS = 12;

  // Old page ids, and old "page#anchor" places whose row moved (an old anchor not listed keeps its
  // name on the new page: fuzzy#fuzzy-region -> input#fuzzy-region).
  var PAGE_ALIASES = { fuzzy: "input" };
  var ALIASES = {
    "general#input-style": "input#languages",
    "general#english-input": "input#languages",
    "general#shuangpin-scheme": "input#shuangpin-scheme",
    "general#aux-code": "input#aux-code",
    "general#aux-scheme": "input#aux-scheme",
    "general#english-correction": "input#english-correction",
    "general#auto-space": "input#auto-space",
    "general#english-mixed": "input#english-mixed",
    "advanced#aux-key": "input#aux-key",
    "advanced#aux-match": "input#aux-match",
    "advanced#aux-show": "input#aux-show",
    "advanced#aux-user": "input#aux-user",
    "advanced#punctuation": "input#punctuation",
    "advanced#auto-pair": "general#auto-pair",
    "playground#mcp-enable": "advanced#mcp-enable",
    "playground#mcp-server": "advanced#mcp-server",
    "playground#mcp-methods": "advanced#mcp-methods",
    "playground#mcp-changes": "advanced#mcp-changes",
  };
  function resolve(page, anchor) {
    var to = anchor ? ALIASES[page + "#" + anchor] : null;
    if (to) return { page: to.split("#")[0], anchor: to.split("#")[1] };
    return { page: PAGE_ALIASES[page] || page, anchor: anchor || "" };
  }
  // Every old place, for the self-test (app.js): [{from: "page#anchor", page, anchor}].
  function aliases() {
    var out = Object.keys(ALIASES).map(function (k) { var a = k.split("#"); return { from: k, to: resolve(a[0], a[1]) }; });
    ["fuzzy-enable", "fuzzy-region", "fuzzy-initials", "fuzzy-finals"].forEach(function (a) {
      out.push({ from: "fuzzy#" + a, to: resolve("fuzzy", a) });
    });
    return out;
  }

  var tables = null;    // {"zh-CN": {...}, "zh-TW": {...}, "en-US": {...}} from the host
  var loading = null;
  var index = null;     // built on first use; dropped when the language or the tables change
  var indexKey = "";

  function loadStrings() {
    if (!loading && B.available) {
      loading = B.call("app.searchStrings").then(function (r) { tables = r || null; index = null; }).catch(function () {});
    }
    return loading || Promise.resolve();
  }

  function clean(s) {
    return String(s || "").replace(/\s*[:：]\s*$/, "").replace(/[…]+/g, "").replace(/\s+/g, " ").trim();
  }
  function textIn(lang, key) {
    var table = tables && tables[lang];
    var s = table && table[key];
    return typeof s === "string" ? clean(s) : "";
  }
  // The text of `key` in the interface language, then zh-CN, zh-TW and en-US (no repeats).
  function variants(key) {
    var out = [];
    [clean(U.label(key)), textIn("zh-CN", key), textIn("zh-TW", key), textIn("en-US", key)].forEach(function (s) {
      if (s && out.indexOf(s) < 0) out.push(s);
    });
    return out;
  }
  // The Chinese title the pinyin is read from: the shown one under a Chinese interface (so the
  // characters marked are the shown ones, Simplified or Traditional), else the zh-CN one.
  function chineseTitle(key) {
    var shown = clean(U.label(key));
    if ((document.documentElement.lang || "").indexOf("zh") === 0) return shown;
    return textIn("zh-CN", key) || shown;
  }

  // The pinyin spellings of a Chinese text: up to 8 combinations of the characters' readings, each
  // with the character every letter came from (for highlighting).
  function han(c) { return /[㐀-鿿豈-﫿]/.test(c); }
  function pinyinOf(text) {
    var combos = [{ full: "", fullMap: [], ini: "", iniMap: [] }];
    var chars = Array.from(text);
    chars.forEach(function (c, i) {
      var readings = han(c) && PINYIN[c] ? PINYIN[c].split(",") : null;
      if (!readings) {
        var lower = c.toLowerCase();
        if (/[a-z0-9]/.test(lower)) {
          combos.forEach(function (k) { k.full += lower; k.fullMap.push(i); k.ini += lower; k.iniMap.push(i); });
        }
        return;
      }
      var next = [];
      combos.forEach(function (k) {
        readings.forEach(function (r, ri) {
          if (ri > 0 && next.length >= 8) return;
          var n = { full: k.full + r, fullMap: k.fullMap.slice(), ini: k.ini + r[0], iniMap: k.iniMap.concat([i]) };
          for (var j = 0; j < r.length; j++) n.fullMap.push(i);
          next.push(n);
        });
      });
      combos = next.slice(0, 8);
    });
    return combos.filter(function (k) { return k.full; });
  }

  function build() {
    var key = (document.documentElement.lang || "") + (tables ? "+" : "-");
    if (index && indexKey === key) return index;
    var out = [];
    var pages = window.ZhiyiPages ? window.ZhiyiPages.all() : {};
    U.PAGES.forEach(function (p) {
      var pageName = clean(U.t(p.key));
      out.push({ page: p.id, anchor: "", pageName: pageName, isPage: true, title: pageName,
        titles: variants(p.key), pinyin: pinyinOf(chineseTitle(p.key)), others: [] });
      var def = pages[p.id];
      (def && def.search || []).forEach(function (e) {
        var others = [];
        (e.options || []).forEach(function (k) { variants(k).forEach(function (s) { others.push({ kind: "options", text: s }); }); });
        if (e.keywords) others.push({ kind: "keywords", text: e.keywords });
        if (e.desc) variants(e.desc).forEach(function (s) { others.push({ kind: "desc", text: s }); });
        if (e.path) others.push({ kind: "path", text: e.path });
        out.push({ page: p.id, anchor: e.id, path: e.path || "", need: e.need, pageName: pageName, isPage: false, title: clean(U.label(e.title)),
          titles: variants(e.title), pinyin: pinyinOf(chineseTitle(e.title)), others: others });
      });
    });
    index = out;
    indexKey = key;
    return out;
  }

  // An entry with `need` (a Traditional method: "zhuyin", "jyutping"; "" = Traditional itself) is left
  // out while Traditional, or that method, is not installed (view.input.hantReady / hantMissing).
  function shown(entry) {
    if (entry.need === undefined) return true;
    var v = window.ZhiyiApp ? window.ZhiyiApp.view() : null;
    var input = (v && v.input) || {};
    return !!input.hantReady && (input.hantMissing || []).indexOf(entry.need) < 0;
  }

  var KIND_SCORE = { keywords: 50, options: 45, desc: 30, path: 25 };
  var HAN = /[㐀-鿿豈-﫿]/;
  // The line shown under a result for a match at [start, end) of `text`, or null (not shown).
  function snippetOf(kind, text, start, end) {
    if (kind === "path") return null;  // the config key: matched, never shown
    if (kind === "keywords") {
      // Only the keyword that matched.
      var from = text.lastIndexOf(" ", start - 1) + 1;
      var to = text.indexOf(" ", end);
      if (to < 0) to = text.length;
      if (end > to) return null;  // the words were typed across two keywords
      text = text.slice(from, to);
      start -= from;
      end -= from;
    }
    var english = (document.documentElement.lang || "").indexOf("en") === 0;
    if (english && HAN.test(text)) return null;
    return { text: text, start: start, end: end };
  }
  // How well one word matches an entry: {score, title: [start, end] in the shown title | null,
  // pinyinChars: [first, last] | null, snippet: {text, start, end} | null}; null when it does not.
  function matchTerm(entry, term) {
    var best = null;
    function take(m) { if (!best || m.score > best.score) best = m; }
    entry.titles.forEach(function (s, i) {
      var at = s.toLowerCase().indexOf(term);
      if (at < 0) return;
      var shown = i === 0;
      take({ score: (shown ? 100 : 80) + (at === 0 ? 20 : 0) + (entry.isPage ? 15 : 0),
        title: shown ? [at, at + term.length] : null, snippet: shown ? null : snippetOf("title", s, at, at + term.length) });
    });
    var letters = term.replace(/['\s]/g, "");
    if (/^[a-z]+$/.test(letters) && letters.length >= 2) {
      entry.pinyin.forEach(function (k) {
        var at = k.full.indexOf(letters);
        if (at >= 0) take({ score: 70 + (at === 0 ? 10 : 0) + (entry.isPage ? 15 : 0), pinyinChars: [k.fullMap[at], k.fullMap[at + letters.length - 1]] });
        at = k.ini.indexOf(letters);
        if (at >= 0) take({ score: 60 + (at === 0 ? 10 : 0) + (entry.isPage ? 15 : 0), pinyinChars: [k.iniMap[at], k.iniMap[at + letters.length - 1]] });
      });
    }
    entry.others.forEach(function (o) {
      if (o.kind === "path" && term.length < 3) return;
      var at = o.text.toLowerCase().indexOf(term);
      if (at >= 0) take({ score: KIND_SCORE[o.kind], snippet: snippetOf(o.kind, o.text, at, at + term.length) });
    });
    return best;
  }

  function query(q) {
    var terms = String(q || "").toLowerCase().trim().split(/\s+/).filter(Boolean);
    if (!terms.length) return [];
    var results = [];
    build().forEach(function (entry, order) {
      if (!shown(entry)) return;
      var total = 0, marks = [], snippet = null, pinyinChars = null;
      for (var i = 0; i < terms.length; i++) {
        var m = matchTerm(entry, terms[i]);
        if (!m) return;
        total += m.score;
        if (m.title) marks.push(m.title);
        if (m.pinyinChars) pinyinChars = m.pinyinChars;
        if (m.snippet && !snippet) snippet = m.snippet;
      }
      results.push({ entry: entry, score: total, marks: marks, pinyinChars: pinyinChars, snippet: snippet, order: order });
    });
    results.sort(function (a, b) { return b.score - a.score || a.order - b.order; });
    return results.slice(0, MAX_RESULTS);
  }

  // The title with <mark>s: the matched part, or the characters the pinyin matched.
  function markTitle(r) {
    var title = Array.from(r.entry.title);
    var on = title.map(function () { return false; });
    r.marks.forEach(function (m) {
      // m counts UTF-16 units; titles here are BMP text, so units = characters.
      for (var i = m[0]; i < m[1] && i < on.length; i++) on[i] = true;
    });
    if (r.pinyinChars && r.entry.titles[0] === r.entry.title) {
      for (var j = r.pinyinChars[0]; j <= r.pinyinChars[1] && j < on.length; j++) on[j] = true;
    }
    var html = "", open = false;
    title.forEach(function (c, i) {
      if (on[i] && !open) { html += "<mark>"; open = true; }
      if (!on[i] && open) { html += "</mark>"; open = false; }
      html += U.esc(c);
    });
    return html + (open ? "</mark>" : "");
  }
  function markSnippet(s) {
    var start = Math.max(0, s.start - 18);
    var end = Math.min(s.text.length, s.end + 30);
    return (start > 0 ? "…" : "") + U.esc(s.text.slice(start, s.start)) + "<mark>" + U.esc(s.text.slice(s.start, s.end)) + "</mark>" +
      U.esc(s.text.slice(s.end, end)) + (end < s.text.length ? "…" : "");
  }

  // ---- the box and its list
  function attach(input, list, go) {
    var results = [];
    var active = -1;
    input.setAttribute("role", "combobox");
    input.setAttribute("aria-autocomplete", "list");
    input.setAttribute("aria-controls", list.id);
    input.setAttribute("aria-expanded", "false");
    list.setAttribute("role", "listbox");

    function place() {
      var box = (input.closest(".search") || input).getBoundingClientRect();
      var width = Math.min(Math.max(box.width, 360), window.innerWidth - 16);
      list.style.left = Math.max(8, Math.min(box.left, window.innerWidth - width - 8)) + "px";
      list.style.top = box.bottom + 6 + "px";
      list.style.width = width + "px";
      list.style.maxHeight = Math.max(160, window.innerHeight - box.bottom - 24) + "px";
    }
    function close() {
      list.hidden = true;
      list.innerHTML = "";
      active = -1;
      input.setAttribute("aria-expanded", "false");
      input.removeAttribute("aria-activedescendant");
    }
    function setActive(i) {
      var items = list.querySelectorAll(".sr-item");
      if (!items.length) return;
      active = (i + items.length) % items.length;
      items.forEach(function (x, j) { x.setAttribute("aria-selected", String(j === active)); });
      input.setAttribute("aria-activedescendant", items[active].id);
      items[active].scrollIntoView({ block: "nearest" });
    }
    function render() {
      var q = input.value;
      if (!q.trim()) { close(); return; }
      results = query(q);
      if (!results.length) {
        list.innerHTML = '<div class="sr-none" role="option" aria-disabled="true">' + U.esc(U.t("web.search_none")) + "</div>";
      } else {
        list.innerHTML = results.map(function (r, i) {
          var e = r.entry;
          var p = U.PAGES.find(function (x) { return x.id === e.page; });
          var head = e.isPage ? '<span class="sr-title">' + markTitle(r) + "</span>"
            : '<span class="sr-page">' + U.esc(e.pageName) + '</span><span class="sr-sep" aria-hidden="true">›</span><span class="sr-title">' + markTitle(r) + "</span>";
          var sub = !r.marks.length && !r.pinyinChars && r.snippet ? '<span class="sr-snippet">' + markSnippet(r.snippet) + "</span>" : "";
          return '<div class="sr-item" role="option" id="sr-' + i + '" data-i="' + i + '" aria-selected="false">' + U.tile(p) +
            '<span class="sr-text"><span class="sr-line">' + head + "</span>" + sub + "</span></div>";
        }).join("");
      }
      list.hidden = false;
      input.setAttribute("aria-expanded", "true");
      place();
      if (results.length) setActive(0); else active = -1;
    }
    function choose(i) {
      var r = results[i];
      if (!r) return;
      close();
      go(r.entry.page, r.entry.anchor);
    }

    input.addEventListener("focus", function () { loadStrings().then(function () { if (document.activeElement === input) render(); }); });
    input.addEventListener("input", function () { render(); loadStrings().then(function () { if (!list.hidden) render(); }); });
    input.addEventListener("keydown", function (e) {
      if (e.key === "ArrowDown" || e.key === "ArrowUp") {
        if (list.hidden) render(); else setActive(active + (e.key === "ArrowDown" ? 1 : -1));
      } else if (e.key === "Enter") {
        if (!list.hidden && results.length) choose(active >= 0 ? active : 0);
      } else if (e.key === "Escape") {
        if (!list.hidden) close();
        else if (input.value) input.value = "";
        else return;  // the app's Escape (closes the narrow-window sidebar)
      } else {
        if (e.key === "Tab") close();
        return;
      }
      e.preventDefault();
      e.stopPropagation();
    });
    input.addEventListener("blur", function () { setTimeout(function () { if (document.activeElement !== input) close(); }, 0); });
    list.addEventListener("mousedown", function (e) { e.preventDefault(); });  // keep the focus in the box
    list.addEventListener("click", function (e) {
      var item = e.target.closest(".sr-item");
      if (item) choose(+item.dataset.i);
    });
    list.addEventListener("mousemove", function (e) {
      var item = e.target.closest(".sr-item");
      if (item && +item.dataset.i !== active) setActive(+item.dataset.i);
    });
    window.addEventListener("resize", function () { if (!list.hidden) place(); });
    return { close: close, render: render };
  }

  window.ZhiyiSearch = {
    attach: attach,
    query: query,          // for tests: [{entry: {page, anchor, title, ...}, score, ...}]
    loadStrings: loadStrings,
    // Every entry as {page, anchor, title, path} (the --live check of check_settings_web.py, the
    // self-test of app.js).
    entries: function () {
      return build().filter(shown).map(function (e) { return { page: e.page, anchor: e.anchor, title: e.title, isPage: e.isPage, path: e.path || "" }; });
    },
    pinyinOf: pinyinOf,
    resolve: resolve,      // {page, anchor} of an old page id / place (ALIASES above)
    aliases: aliases,
  };
})();
