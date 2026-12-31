// Zhiyi IME settings (WebView2): the shell. Sidebar (collapsible; a rail and an overlay in a narrow
// window), pages, the OK / Cancel / Apply bar, light / dark, the settings search (search.js). Every
// value lives in the settings program (web_api.cc); the page shows its view and asks it to change
// things. The pages are pages/<id>.js, loaded here for every id of U.PAGES (ui.js says how one is
// written); window.ZhiyiApp is for tests (dev/settings_web/cdp.py).
(function () {
  "use strict";
  var U = window.ZhiyiUI;
  var B = window.ZhiyiBridge;
  var t = U.t, esc = U.esc;
  var $ = function (s, r) { return (r || document).querySelector(s); };
  var $$ = function (s, r) { return Array.prototype.slice.call((r || document).querySelectorAll(s)); };

  var params = new URLSearchParams(location.search);
  var selftest = params.get("selftest") === "1";
  var root = document.documentElement;
  var content = $("#content");

  var view = { values: {}, enabled: {}, dirty: [], dirtyAny: false, options: {} };
  var page = U.PAGES[0].id;
  var mounted = null;  // the page module whose mount() ran
  var lang = root.lang || "zh-CN";
  var busy = false;
  var busyMessage = "";
  var systemDark = matchMedia("(prefers-color-scheme: dark)").matches;
  var cspViolations = [];
  document.addEventListener("securitypolicyviolation", function (e) {
    cspViolations.push(e.violatedDirective + " " + (e.blockedURI || ""));
  });

  function pageOf(id) { return U.PAGES.find(function (p) { return p.id === id; }) || U.PAGES[0]; }
  // The page has a module that draws it (every page of U.PAGES; the self-test checks).
  function ported(id) { var d = window.ZhiyiPages.get(id); return !!(d && d.render); }
  function module() {
    var d = window.ZhiyiPages.get(page);
    return {
      def: d,
      render: d.render,
      options: d.options || function () { return []; },
      update: d.update || function () {},
    };
  }

  // ---------------------------------------------------------------- chrome
  function renderChrome() {
    root.lang = lang;
    document.title = t("window.title");
    $("#sidebar").setAttribute("aria-label", t("window.title"));
    $("#search").placeholder = t("web.search");
    $("#search").setAttribute("aria-label", t("web.search"));
    $("#search-results").setAttribute("aria-label", t("web.search"));
    $("#btn-ok").textContent = t("button.ok");
    $("#btn-cancel").textContent = t("button.cancel");
    $("#btn-apply").textContent = t("button.apply");
    // One Tab stop in the list (the page shown); the arrows move between the pages (DESIGN §8).
    $("#nav").innerHTML = U.PAGES.map(function (p) {
      return '<li><button type="button" class="nav-item" data-nav="' + p.id + '"' + (p.id === page ? ' aria-current="page" tabindex="0"' : ' tabindex="-1"') + ">" +
        U.tile(p) + '<span class="nav-label">' + esc(t(p.key)) + "</span></button></li>" +
        (p.sep ? '<li class="sep" role="separator"></li>' : "");
    }).join("");
    applySidebar();
    syncFooter();
  }

  function renderPage(animate) {
    var p = pageOf(page);
    var el = $("#page");
    U.closeMenu(false);
    U.closeDrawer("cancel");
    if (mounted && mounted.unmount) mounted.unmount();
    mounted = null;
    var m = module();
    el.innerHTML = m.render(p);
    if (animate) { el.classList.remove("enter"); void el.offsetWidth; el.classList.add("enter"); }
    $("#topbar").innerHTML = '<div class="topbar-inner"><span class="tb-title">' + esc(t(p.key)) + "</span></div>";
    $$(".nav-item").forEach(function (b) {
      if (b.dataset.nav === page) b.setAttribute("aria-current", "page"); else b.removeAttribute("aria-current");
      b.tabIndex = b.dataset.nav === page ? 0 : -1;
    });
    content.scrollTop = 0;
    content.classList.remove("scrolled");
    if (m.def.mount) { m.def.mount(el); mounted = m.def; }
    sync(true);
  }

  // ---------------------------------------------------------------- values -> controls
  function same(a, b) { return JSON.stringify(a) === JSON.stringify(b); }
  function shown(path) { return !!view.values[path] && view.enabled[path] !== false; }

  function sync(noAnim) {
    var values = view.values || {};
    $$("[data-path]").forEach(function (el) {
      var path = el.dataset.path;
      var value = values[path];
      var off = view.enabled && view.enabled[path] === false;
      if (el.dataset.kind === "switch") el.setAttribute("aria-checked", String(!!value));
      else if (el.dataset.kind === "seg") {
        // A radio group: the chosen one is checked and is the group's Tab stop (the first if none).
        var segs = $$("button", el);
        var any = false;
        segs.forEach(function (b) {
          var on = same(JSON.parse(b.dataset.v), value);
          any = any || on;
          b.setAttribute("aria-checked", String(on));
          b.tabIndex = on ? 0 : -1;
        });
        if (!any && segs[0]) segs[0].tabIndex = 0;
      } else if (el.dataset.kind === "select") {
        var item = module().options(path, view).find(function (o) { return !o.sep && same(o.v, value); });
        $(".val", el).textContent = item ? item.text : "";
      }
      if (off) el.setAttribute("aria-disabled", "true"); else el.removeAttribute("aria-disabled");
    });
    $$("[data-show]").forEach(function (e) { e.classList.toggle("closed", !shown(e.dataset.show)); });
    $$("[data-on]").forEach(function (e) { e.classList.toggle("is-off", view.enabled[e.dataset.on] === false); });
    module().update(view);
    U.labelRows($("#page"));
    U.placeThumbs(noAnim);
    syncFooter();
  }

  function syncFooter() {
    var dirty = !!view.dirtyAny;
    $("#btn-apply").disabled = !dirty || busy;
    $("#btn-ok").disabled = busy;
    $("#btn-cancel").disabled = busy;
    $("#btn-ok").setAttribute("aria-busy", String(busy));
    var note = $("#footer-note");
    if (!note.classList.contains("error")) {
      // A live region: written only when it changes, and empty while there is nothing to say.
      var text = busyMessage || (dirty ? t("web.dirty") : "");
      if (note.dataset.text !== text) {
        note.dataset.text = text;
        note.innerHTML = text ? '<span class="dot"></span>' + esc(text) : "";
      }
      note.classList.toggle("show", !!text);
    }
  }
  function footerError(text) {
    var note = $("#footer-note");
    note.dataset.text = "";
    note.classList.add("error", "show");
    note.textContent = text;
    clearTimeout(footerError.timer);
    footerError.timer = setTimeout(function () { note.classList.remove("error"); syncFooter(); }, 4000);
  }

  function setView(v) {
    if (!v) return;
    view = v;
    applyTheme();
    sync(false);
  }

  // ---------------------------------------------------------------- theme
  function applyTheme() {
    var theme = view.values["ui.settings_theme"] || "system";
    root.classList.toggle("dark", theme === "dark" || (theme === "system" && systemDark));
  }
  matchMedia("(prefers-color-scheme: dark)").addEventListener("change", function (e) { systemDark = e.matches; applyTheme(); });
  function applyPlatform(p) {
    if (!p) return;
    if (typeof p.systemDark === "boolean") systemDark = p.systemDark;
    root.classList.toggle("opaque", !p.backdrop);
    applyTheme();
  }

  // ---------------------------------------------------------------- changes
  function setValue(path, value) {
    if (busy) return;
    if (view.enabled && view.enabled[path] === false) return;
    var before = view.values[path];
    view.values[path] = value;  // at once; the host's answer is the truth
    if (path === "ui.settings_theme") applyTheme();
    sync(false);
    B.call("config.set", { path: path, value: value }).then(function (r) {
      if (r.strings) {
        U.setStrings(r.strings);
        lang = r.lang || lang;
        setView(r.view);
        renderChrome();
        renderPage(false);
        return;
      }
      setView(r.view);
    }).catch(function (e) {
      view.values[path] = before;
      applyTheme();
      sync(false);
      footerError((e && e.text) || t("web.invalid_value"));
    });
  }

  function setBusy(on, message) {
    busy = on;
    busyMessage = on && message || "";
    // During elevation the host cannot accept edits, including controls with their own actions.
    $("#window .body").inert = !!busyMessage;
    if (busyMessage) $("#footer-note").classList.remove("error");
    syncFooter();
  }

  function saveFailed(e) {
    if (!e || e.code === "busy") return;
    U.sheet(t("web.save_failed_title"), (e && e.text) || t("error.save"), [{ id: "ok", text: t("button.ok"), primary: true }]);
  }
  function apply() {
    if (busy || !view.dirtyAny) return Promise.resolve(true);
    setBusy(true);
    return B.call("config.apply").then(function (r) {
      setBusy(false);
      setView(r.view);
      U.toast(t("web.applied"));
      return true;
    }).catch(function (e) { setBusy(false); saveFailed(e); return false; });
  }
  function ok() {
    if (busy) return;
    setBusy(true);
    B.call("config.ok").catch(function (e) { setBusy(false); saveFailed(e); });
  }
  function cancel() {
    if (busy) return;
    B.call("config.cancel").catch(function () {});
  }
  // The scheme sheet (pages/schemes.js); the host tells this page of changes (config.changed).
  // path: the method's scheme setting the button is next to (an import chooses the scheme there).
  function schemeDialog(act, kind, path) {
    if (busy) return;
    if (act === "scheme-import") window.ZhiyiSchemes.import(path); else window.ZhiyiSchemes.manage(kind);
  }

  function navigate(id, animate) {
    id = window.ZhiyiSearch.resolve(id).page;  // an old page id (fuzzy: Languages & input, #62)
    if (!U.PAGES.some(function (p) { return p.id === id; })) id = U.PAGES[0].id;
    closeOverlay(false);
    if (id === page) return;
    page = id;
    renderPage(animate);
  }

  // A search result: the page, then its row in view, flashed (search.js). A page of panels shows the
  // panel the row is in first (its reveal hook, ui.js). An old place goes to where the row is now.
  function goTo(id, anchor) {
    var to = window.ZhiyiSearch.resolve(id, anchor);
    id = to.page;
    anchor = to.anchor;
    navigate(id, true);
    if (!anchor) { content.scrollTop = 0; return; }
    if (module().def.reveal) module().def.reveal(anchor);
    requestAnimationFrame(function () {
      var el = $('#page [data-anchor="' + CSS.escape(anchor) + '"]');
      if (!el) return;  // not ported yet: the page alone
      // A row hidden because another switch includes it shows that switch.
      if (el.hidden && el.dataset.instead) el = $('#page [data-anchor="' + CSS.escape(el.dataset.instead) + '"]');
      // A row folded away (its switch is off) shows its card instead.
      var target = el.closest(".collapsible.closed") ? (el.closest(".card") || el) : el;
      var still = matchMedia("(prefers-reduced-motion: reduce)").matches;
      target.scrollIntoView({ block: "center", behavior: still ? "auto" : "smooth" });
      target.classList.remove("flash");
      void target.offsetWidth;
      target.classList.add("flash");
      clearTimeout(goTo.timer);
      goTo.timer = setTimeout(function () { target.classList.remove("flash"); }, 1800);
      var control = target.querySelector(".row-ctl button, .row-ctl [tabindex], .row-ctl input");
      if (control && control.getAttribute("aria-disabled") !== "true") control.focus({ preventScroll: true });
    });
  }

  // ---------------------------------------------------------------- sidebar
  // Wide window: the button switches between the full sidebar and the icon rail; the host keeps the
  // choice with the window's size (settings-window.json). Narrow (< 760 px): always the rail; the
  // button opens the full sidebar over the content for a moment.
  var narrowMq = matchMedia("(max-width: 759px)");
  var sbCollapsed = root.classList.contains("sb-collapsed");
  var sbOverlay = false;
  function applySidebar() {
    if (!narrowMq.matches) sbOverlay = false;
    var rail = narrowMq.matches ? !sbOverlay : sbCollapsed;
    root.classList.toggle("sb-collapsed", sbCollapsed);
    root.classList.toggle("sb-rail", rail);
    root.classList.toggle("sb-overlay", sbOverlay);
    var b = $("#sb-toggle");
    var text = t(rail ? "web.sidebar_show" : "web.sidebar_hide");
    b.setAttribute("aria-expanded", String(!rail));
    b.setAttribute("aria-label", text);
    b.title = text;
    $$(".nav-item").forEach(function (n) { if (rail) n.title = $(".nav-label", n).textContent; else n.removeAttribute("title"); });
    var s = $("#search");
    if (rail && s.value) { s.value = ""; search.close(); }
  }
  function toggleSidebar() {
    if (narrowMq.matches) sbOverlay = !sbOverlay;
    else {
      sbCollapsed = !sbCollapsed;
      B.call("app.setSidebar", { collapsed: sbCollapsed }).catch(function () {});
    }
    applySidebar();
    setTimeout(function () { U.placeThumbs(true); }, 220);
  }
  function closeOverlay(focusButton) {
    if (!sbOverlay) return false;
    sbOverlay = false;
    applySidebar();
    if (focusButton) $("#sb-toggle").focus();
    return true;
  }
  function focusSearch() {
    if (narrowMq.matches) { if (!sbOverlay) { sbOverlay = true; applySidebar(); } }
    else if (sbCollapsed) toggleSidebar();
    var s = $("#search");
    setTimeout(function () { s.focus(); s.select(); }, 0);
  }
  var search = window.ZhiyiSearch.attach($("#search"), $("#search-results"), goTo);
  $("#sb-toggle").addEventListener("click", toggleSidebar);
  $("#sb-scrim").addEventListener("click", function () { closeOverlay(false); });
  $("#sidebar").addEventListener("focusout", function (e) {
    if (sbOverlay && e.relatedTarget && !$("#sidebar").contains(e.relatedTarget)) closeOverlay(false);
  });
  narrowMq.addEventListener("change", applySidebar);

  // ---------------------------------------------------------------- events
  document.addEventListener("click", function (e) {
    var nav = e.target.closest("[data-nav]");
    if (nav) {
      // The page already open: back to its start (Languages & input: from a sub-page to the list).
      var again = nav.dataset.nav === page;
      navigate(nav.dataset.nav, true);
      if (again && module().def.home) module().def.home();
      return;
    }
    var ctl = e.target.closest("[data-path]");
    if (ctl && ctl.getAttribute("aria-disabled") !== "true") {
      var path = ctl.dataset.path;
      if (ctl.dataset.kind === "switch") { setValue(path, !view.values[path]); return; }
      if (ctl.dataset.kind === "seg") {
        var b = e.target.closest("button");
        if (b && b.dataset.v !== undefined) setValue(path, JSON.parse(b.dataset.v));
        return;
      }
      if (ctl.dataset.kind === "select") {
        if (U.menuOpenFor(ctl)) { U.closeMenu(false); return; }
        U.showMenu(ctl, module().options(path, view), view.values[path], function (v) { setValue(path, v); });
        return;
      }
    }
    var a = e.target.closest("[data-act]");
    if (a) {
      e.preventDefault();
      if (a.dataset.act === "scheme-import" || a.dataset.act === "scheme-manage") schemeDialog(a.dataset.act, a.dataset.scheme, a.dataset.path);
    }
  });
  document.addEventListener("keydown", function (e) {
    if (U.sortableKey(e)) { e.preventDefault(); return; }  // Esc puts a dragged row back
    if (U.sheetKey(e) || U.menuKey(e) || U.drawerKey(e)) { e.preventDefault(); return; }
    // Before the drawers' return: theirs open on ↓ too.
    var sel = e.target.closest && e.target.closest("[data-kind=select]");
    if (sel && e.key === "ArrowDown") { sel.click(); e.preventDefault(); return; }
    if (U.sheetIsOpen() || U.drawerIsOpen()) return;
    if (e.key === "Escape" && closeOverlay(true)) { e.preventDefault(); return; }
    // The page's own keys (Languages & input: Esc / Alt+← leave a sub-page), not from the sidebar.
    if (mounted && mounted.key && !(e.target.closest && e.target.closest("#sidebar")) && mounted.key(e)) { e.preventDefault(); return; }
    if ((e.ctrlKey && !e.altKey && !e.shiftKey && (e.key === "f" || e.key === "F")) || e.key === "F3") { focusSearch(); e.preventDefault(); return; }
    // A radio group: the arrows (both ways, round), Home and End choose (DESIGN §8).
    var segb = e.target.closest && e.target.closest("[data-kind=seg] button");
    var MOVE = { ArrowRight: 1, ArrowDown: 1, ArrowLeft: -1, ArrowUp: -1, Home: "first", End: "last" };
    if (segb && MOVE[e.key] !== undefined) {
      var all = $$("button", segb.parentNode);
      var at = all.indexOf(segb), step = MOVE[e.key];
      var to = step === "first" ? 0 : step === "last" ? all.length - 1 : (at + step + all.length) % all.length;
      if (all[to] && all[to] !== segb && segb.parentNode.getAttribute("aria-disabled") !== "true") { all[to].focus(); all[to].click(); }
      e.preventDefault();
      return;
    }
    // The sidebar's pages: the arrows, Home and End move the focus; Enter or Space opens one.
    var navb = e.target.closest && e.target.closest(".nav-item");
    if (navb && MOVE[e.key] !== undefined && (e.key.indexOf("Arrow") < 0 || e.key === "ArrowUp" || e.key === "ArrowDown")) {
      var items = $$(".nav-item").filter(function (n) { return n.getClientRects().length > 0; });
      var i = items.indexOf(navb), move = MOVE[e.key];
      var next = move === "first" ? 0 : move === "last" ? items.length - 1 : Math.max(0, Math.min(items.length - 1, i + move));
      if (items[next]) {
        items.forEach(function (n) { n.tabIndex = n === items[next] ? 0 : -1; });
        items[next].focus();
      }
      e.preventDefault();
      return;
    }
    // Enter is OK, as in the Win32 window (not on a button, a list, a key field or in a text box,
    // nor a key the page itself took: a row of the models table).
    if (e.defaultPrevented) return;
    if (e.key === "Enter" && !(e.target.closest &&
        e.target.closest("button, input, textarea, select, [role=button], [role=listbox], [contenteditable], [data-keyfield]"))) {
      ok();
      e.preventDefault();
    }
  });
  // The bar at the top shows once the page's title is scrolled away, or at the end of a page that
  // scrolls less than that (else its title stays cut and no bar shows).
  content.addEventListener("scroll", function () {
    U.closeMenu(false);
    var max = content.scrollHeight - content.clientHeight;
    content.classList.toggle("scrolled", content.scrollTop > 0 && content.scrollTop >= Math.min(56, max - 1));
  }, { passive: true });
  window.addEventListener("resize", function () { U.closeMenu(false); U.placeThumbs(true); });
  $("#btn-ok").addEventListener("click", ok);
  $("#btn-cancel").addEventListener("click", cancel);
  $("#btn-apply").addEventListener("click", function () { apply(); });

  B.on("config.changed", function (v) { setView(v); });
  // Another program (the user's AI app) changed the interface language: drawn again, scrolled as it was.
  B.on("app.language", function (r) {
    var top = content.scrollTop;
    window.ZhiyiApp.applyResult(r);
    content.scrollTo({ top: top, behavior: "instant" });
  });
  B.on("app.navigate", function (d) { if (d && d.page) navigate(d.page, false); });
  B.on("app.system", applyPlatform);
  // The window is not the active one (its glass stays: the blur accent ignores activation, the
  // system backdrop is kept by web_host.cc WM_NCACTIVATE).
  B.on("app.active", function (d) { root.classList.toggle("inactive", !!d && d.active === false); });

  // ---------------------------------------------------------------- start
  function ready() {
    B.call("app.ready").catch(function () {});
    // Transitions only after the first paint (no animation on opening).
    setTimeout(function () { root.classList.remove("preload"); }, 120);
  }

  function start(init) {
    U.setStrings(init.strings);
    lang = init.lang || lang;
    page = U.PAGES.some(function (p) { return p.id === init.page; }) ? init.page : U.PAGES[0].id;
    // Opened by an update of this version: the Update page says so (web_api_basic.cc).
    if (init.view && init.view.startPage && U.PAGES.some(function (p) { return p.id === init.view.startPage; })) page = init.view.startPage;
    sbCollapsed = init.sidebar === "collapsed";
    applyPlatform(init.platform);
    view = init.view || view;
    applyTheme();
    renderChrome();
    renderPage(false);
    if (document.fonts && document.fonts.ready) {
      Promise.race([document.fonts.ready, new Promise(function (r) { setTimeout(r, 300); })]).then(function () {
        U.placeThumbs(true);
        ready();
        if (selftest) runSelftest();
      });
    } else {
      ready();
      if (selftest) runSelftest();
    }
  }

  // ---------------------------------------------------------------- self-test (web_host.h)
  // Run only by zhiyi-settings.exe --web-selftest in a window that is never shown; the host never
  // saves there. Checks the page against the host: every General control, the validation, the
  // other pages, texts, CSP.
  function runSelftest() {
    var checks = [];
    function check(name, pass, detail) { checks.push({ name: name, ok: !!pass, detail: detail || "" }); }
    var paths = Object.keys(view.values || {});
    check("view has the General values", paths.length >= 15, String(paths.length));
    var expect = function (promise, code) {
      return promise.then(function () { return "ok"; }, function (e) { return (e && e.code) || "?"; }).then(function (got) { return got === code; });
    };
    var flip = !view.values["engine.emoji_candidates"];
    var inputMethods = view.values["languages.zh_hans.methods"], inputStyle = view.values["engine.input_style"];
    // All languages' texts first (the search matches zh-CN, zh-TW and en-US whatever the language).
    window.ZhiyiSearch.loadStrings().then(function () {
      return B.call("config.set", { path: "engine.emoji_candidates", value: flip });
    }).then(function (r) {
      check("config.set changes the draft", r.view.values["engine.emoji_candidates"] === flip && r.view.dirtyAny === true);
      return B.call("config.set", { path: "engine.emoji_candidates", value: !flip });
    }).then(function (r) {
      check("config.set back is not dirty", r.view.dirtyAny === false);
      return expect(B.call("config.set", { path: "no.such.key", value: 1 }), "unknown_path");
    }).then(function (pass) {
      check("unknown path refused", pass);
      return expect(B.call("config.set", { path: "laya.rank", value: "yes" }), "wrong_type");
    }).then(function (pass) {
      check("wrong type refused", pass);
      return expect(B.call("config.set", { path: "engine.input_style", value: "cangjie" }), "bad_value");
    }).then(function (pass) {
      check("bad value refused", pass);
      return expect(B.call("config.set", { path: "methods.zh_hans.shuangpin.shuangpin_scheme", value: "no-such-scheme" }), "bad_value");
    }).then(function (pass) {
      check("unknown scheme refused", pass);
      return expect(B.call("app.openUrl", { url: "https://not-allowed.invalid/" }), "not_allowed");
    }).then(function (pass) {
      check("foreign URL refused", pass);
      return expect(B.call("no.such.type"), "unknown_type");
    }).then(function (pass) {
      check("unknown message refused", pass);
      // The language list's rules (input_view_model.h): one language stays ticked, an order is the
      // whole list, unticking the method in use moves "in use" to a ticked one.
      return expect(B.call("config.set", { path: "languages.cycle", value: [] }), "bad_value");
    }).then(function (pass) {
      check("empty cycle refused", pass);
      return expect(B.call("config.set", { path: "languages.order", value: ["zh_hans"] }), "bad_value");
    }).then(function (pass) {
      check("order missing a language refused", pass);
      return B.call("config.set", { path: "languages.zh_hans.methods", value: ["full", "wubi"] });
    }).then(function () {
      return B.call("config.set", { path: "engine.input_style", value: "wubi" });
    }).then(function () {
      return B.call("config.set", { path: "languages.zh_hans.methods", value: ["full"] });
    }).then(function (r) {
      check("unticking the method in use moves it", r.view.values["engine.input_style"] === "full" &&
        r.view.values["languages.zh_hans.methods"].join() === "full");
      return B.call("config.set", { path: "languages.zh_hans.methods", value: inputMethods });
    }).then(function () {
      return B.call("config.set", { path: "engine.input_style", value: inputStyle });
    }).then(function () {
      return B.call("config.view");
    }).then(function (v) {
      check("config.view answers", !!(v && v.values));
      // Every page draws, and every setting of the view has a control on some page: a row's
      // [data-path], the [data-on] row around a page's own control (fuzzy pairs), a row's
      // [data-paths] (the settings its own control sets: key boxes, model
      // rows), or the drawn row of the search entry that names the path (punctuation drawer).
      var drawn = {};
      var byPath = window.ZhiyiSearch.entries().filter(function (e) { return e.path && e.anchor; });
      U.PAGES.forEach(function (p) {
        try {
          page = p.id; renderPage(false); check("page " + p.id, $("#page").children.length > 0);
          // A page of panels (Languages & input): each panel in turn.
          var def = window.ZhiyiPages.get(p.id);
          var panels = def && def.panels ? def.panels() : [null];
          panels.forEach(function (panel) {
            if (panel) def.reveal(panel);
            document.querySelectorAll("#page [data-path], #page [data-on]").forEach(function (e) {
              drawn[e.getAttribute("data-path") || e.getAttribute("data-on")] = true;
            });
            document.querySelectorAll("#page [data-paths]").forEach(function (e) {
              e.getAttribute("data-paths").split(" ").forEach(function (q) { drawn[q] = true; });
            });
            byPath.forEach(function (e) {
              if (e.page === p.id && document.querySelector('#page [data-anchor="' + e.anchor + '"]')) drawn[e.path] = true;
            });
          });
        } catch (err) { check("page " + p.id, false, String(err)); }
      });
      paths.forEach(function (p) { check("control for " + p, !!drawn[p]); });
      page = "general";
      renderPage(false);
      // Every search anchor of a ported page is on it (check_settings_web.py --live does the same).
      var entries = window.ZhiyiSearch.entries();
      U.PAGES.forEach(function (p) {
        if (!ported(p.id)) return;
        page = p.id;
        renderPage(false);
        var def = window.ZhiyiPages.get(p.id);
        entries.forEach(function (e) {
          if (e.page !== p.id || !e.anchor) return;
          if (def.reveal) def.reveal(e.anchor);
          check("anchor " + p.id + "#" + e.anchor, !!document.querySelector('#page [data-anchor="' + e.anchor + '"]'));
        });
      });
      page = "general";
      renderPage(false);
      var found = function (q, id, anchor) {
        return window.ZhiyiSearch.query(q).some(function (r) { return r.entry.page === id && r.entry.anchor === anchor; });
      };
      check("search finds 辅助码", found("辅助码", "input", "aux-code"));
      check("search finds fzm", found("fzm", "input", "aux-code"));
      check("search finds fuzhuma", found("fuzhuma", "input", "aux-code"));
      check("search finds a panel's row", found("模糊", "input", "fuzzy-enable"));
      check("search finds the paired symbols", found("成对", "general", "auto-pair"));
      // Every old place (the Fuzzy page, the General and Advanced pages' input rows, #62) leads to a
      // row that is drawn.
      window.ZhiyiSearch.aliases().forEach(function (a) {
        page = a.to.page;
        renderPage(false);
        var def = window.ZhiyiPages.get(a.to.page);
        if (def && def.reveal) def.reveal(a.to.anchor);
        check("old place " + a.from, a.to.page !== a.from.split("#")[0] &&
          !!document.querySelector('#page [data-anchor="' + CSS.escape(a.to.anchor) + '"]'), a.to.page + "#" + a.to.anchor);
      });
      check("old page id fuzzy", window.ZhiyiSearch.resolve("fuzzy").page === "input");
      page = "general";
      renderPage(false);
      // The shared blocks (fuzzy_box.js, sp_keyboard.js) follow the paths they are given.
      var fz = window.ZhiyiFuzzy.create("methods.zh_hans.full", { enable: "a", region: "b", initials: "c", finals: "d" }).html();
      check("fuzzy box on its prefix", fz.indexOf('data-path="methods.zh_hans.full.fuzzy_pinyin"') >= 0 &&
        fz.indexOf('data-on="methods.zh_hans.full.fuzzy_groups"') >= 0 && fz.indexOf("engine.fuzzy_groups") < 0);
      var kb = window.ZhiyiSpKeyboard.create("methods.zh_hans.shuangpin.shuangpin_scheme").html();
      check("shuangpin keyboard on its path", kb.indexOf('data-sp-kbd="methods.zh_hans.shuangpin.shuangpin_scheme"') >= 0);
      check("punctuation drawer loaded", typeof window.ZhiyiPunct.open === "function");
      var missing = U.missingKeys();
      check("all texts found", missing.length === 0, missing.join(" "));
      check("no CSP violations", cspViolations.length === 0, cspViolations.join(" | "));
      return tableSelftest(check, expect);
    }).then(function () {
      return schemeSelftest(check);
    }).then(function () {
      return punctSelftest(check, expect);
    }).then(function () {
      return hantSelftest(check);
    }).then(function () {
      subpageSelftest(check);
    }).then(function () {
      var missing = U.missingKeys();
      check("all texts found (tables)", missing.length === 0, missing.join(" "));
    }).catch(function (err) {
      check("self-test ran to the end", false, String((err && (err.code || err.message)) || err));
    }).then(function () {
      var failed = checks.filter(function (c) { return !c.ok; });
      B.call("app.selftest", { report: { ok: failed.length === 0, failed: failed, checks: checks.length, lang: lang } }).catch(function () {});
    });
  }

  // The shape-code tables (#76, pages/input.js + input_tables.js): the "Import a table…" links
  // follow view.input.tableImport (on since Traditional is; checked again with a copy that has it on),
  // the import drawer draws, Wubi 86's panel has its 12 rows and 造词, a table not imported is refused.
  function tableSelftest(check, expect) {
    var T = window.ZhiyiInputTables;
    var input = window.ZhiyiPages.get("input");
    var real = view;
    var has = function (sel) { return !!document.querySelector("#page " + sel); };
    page = "input";
    renderPage(false);
    check("tables: import link hidden by the flag", !!(view.input && view.input.tableImport) === has('[data-in-import="zh_hans"]'));
    var on = JSON.parse(JSON.stringify(real));
    on.input = on.input || {};
    on.input.tableImport = true;
    setView(on);
    renderPage(false);
    check("tables: import link under Simplified", has('[data-in-import="zh_hans"]') && !has('[data-in-import="en"]'));
    input.reveal("zh_hans/wubi");
    var p = "methods.zh_hans.wubi.";
    ["max_code_len", "sentence_input", "auto_commit_unique", "commit_on_overflow", "commit_before_empty_code", "empty_code", "select_keys", "short_code_first", "words", "code_hint", "pinyin_lookup"].forEach(function (f) {
      check("tables: Wubi 86 row " + f, has('#in-panel-card [data-path="' + p + f + '"]'));
    });
    check("tables: Wubi 86 name, keys, lead key", has('#in-panel-card [data-paths="' + p + 'name"]') &&
      has('#in-panel-card [data-paths="' + p + 'select_keys_custom"] [data-in-tkeys]') && has('#in-panel-card [data-on="' + p + 'pinyin_lookup_key"] [data-in-tlead]'));
    check("tables: Wubi 86 is built in (no delete, no reimport)", !has('[data-act="in-tdelete"]') && !has('[data-act="in-treimport"]') && has('[data-act="in-texport"]'));
    check("tables: 造词 group", has('[data-act="in-tadd"]') && has("[data-in-twords]") && has("[data-in-trule]"));
    check("tables: max code length list", (T.options(p + "max_code_len") || []).length === 5);
    check("tables: select keys default shown in full", ((T.options(p + "select_keys") || [])[0] || {}).text === "1234567890" &&
      has('#in-panel-card [data-in-tkeys][placeholder="1234567890"]'));
    // The drawer: drawn without a file (Import off), then a preview and a refused file.
    T.openImport("zh_hans", { show: function () {}, langName: function () { return "zh_hans"; } });
    var drawer = document.querySelector("#drawer-layer .drawer");
    check("tables: import drawer", !!drawer && !!drawer.querySelector("#ti-name") && drawer.querySelector('[data-drawer="import"]').disabled === true &&
      !!drawer.querySelector('[data-act="ti-pick"]') && !!drawer.querySelector(".in-trights"));
    U.closeDrawer();
    var preview = T.previewHtml({ format: "cin", encoding: "big5", alphabet: "abc", maxCodeLen: 5, entries: 3, selkey: "123", name: "x", hasRule: false,
      headLines: ["a\t日"], scriptGuess: { lang: "zh_hant", percent: 90 }, badLines: { count: 1, first: [{ file: "x.cin", line: 7, reason: "columns" }] },
      unreadableLines: 0, warnings: [{ code: "lowered_codes", count: 1 }] }, "zh_hans");
    check("tables: preview", preview.indexOf("in-twarn") > 0 && preview.indexOf("7") > 0 && preview.indexOf("日") > 0);
    check("tables: preview of a refused file", T.previewHtml({ error: { code: "pinyin", detail: "" } }, "zh_hans").indexOf(t("tables.err_pinyin")) >= 0);
    setView(real);
    page = "general";
    renderPage(false);
    return expect(B.call("config.set", { path: "methods.zh_hans.table:nosuch.max_code_len", value: 4 }), "unknown_path").then(function (pass) {
      check("tables: a table not imported is refused", pass);
      return expect(B.call("tables.info", { lang: "zh_hans", method: "table:nosuch" }), "bad_request");
    }).then(function (pass) {
      check("tables: info of a table not listed is refused", pass);
      return B.call("tables.info", { lang: "zh_hans", method: "wubi" });
    }).then(function (info) {
      check("tables: Wubi 86 info", info && info.builtin === true && info.hasRule === true);
      return B.call("tables.words", { lang: "zh_hans", method: "wubi" });
    }).then(function (r) {
      check("tables: Wubi 86 words", r && Array.isArray(r.words));
    });
  }

  // Everything shown (#62 P20, impl_shape S11): the self-test sees Traditional whatever is installed
  // (web_api_input.cc), with all its methods named, the import links, a built-in table's panel, a
  // method whose files are not installed left out (view.input.hantMissing), and About's data sources.
  function hantSelftest(check) {
    var input = window.ZhiyiPages.get("input");
    var real = view;
    var has = function (sel) { return !!document.querySelector("#page " + sel); };
    var all = ["full", "shuangpin", "zhuyin", "jyutping", "wubi", "table:cangjie5", "table:cangjie3", "table:quick3", "table:array30"];
    check("hant: shown in the self-test", !!(view.input && view.input.hantReady) && (view.input.hantMissing || []).length === 0 &&
      (view.values["languages.order"] || []).indexOf("zh_hant") >= 0);
    check("hant: every built-in method listed", all.every(function (m) { return (view.values["languages.zh_hant.order"] || []).indexOf(m) >= 0; }));
    page = "input";
    renderPage(false);
    check("hant: the import links", has('[data-in-import="zh_hans"]') && has('[data-in-import="zh_hant"]') && !has('[data-in-import="en"]'));
    all.forEach(function (m) {
      var pick = document.querySelector('#page [data-in-pick="zh_hant|' + CSS.escape(m) + '"]');
      check("hant: row " + m, !!pick && pick.textContent.length > 0 && pick.textContent.indexOf("table:") < 0 && pick.textContent !== m.slice(6));
    });
    var name = function (m) { return (document.querySelector('#page [data-in-pick="zh_hant|' + m + '"]') || {}).textContent; };
    check("hant: names", name("wubi") === t("input.m_wubi_hant") && name("table:cangjie5") === t("input.m_cangjie5") &&
      name("zhuyin") === t("input.m_zhuyin") && name("jyutping") === t("input.m_jyutping"));
    input.reveal("zh_hant/table:cangjie5");
    check("hant: a built-in table's panel (no rename, delete or reimport)", has('#in-panel-card [data-path="methods.zh_hant.table:cangjie5.select_keys"]') &&
      !has("#in-panel-card [data-in-tname]") && !has('[data-act="in-tdelete"]') && !has('[data-act="in-treimport"]') && has('[data-act="in-texport"]'));
    input.reveal("zh_hant/zhuyin");
    check("hant: Zhuyin's panel", has('#in-panel-card [data-path="methods.zh_hant.zhuyin.layout"]'));
    input.reveal("zh_hant/jyutping");
    check("hant: Jyutping's panel", has('#in-panel-card [data-path="methods.zh_hant.jyutping.lazy"]'));
    // A method whose files are not installed has no row; a drag keeps it in the order.
    var off = JSON.parse(JSON.stringify(real));
    off.input.hantMissing = ["table:array30", "jyutping"];
    setView(off);
    renderPage(false);
    check("hant: a method not installed has no row", !has('[data-in-pick="zh_hant|table:array30"]') && !has('[data-in-pick="zh_hant|jyutping"]') &&
      has('[data-in-pick="zh_hant|table:quick3"]'));
    check("hant: its panel is not offered", input.panels().indexOf("zh_hant/jyutping") < 0 && input.panels().indexOf("zh_hant/zhuyin") >= 0);
    off.values["languages.zh_hant.methods"] = ["full", "jyutping"];
    setView(off);
    renderPage(false);
    check("hant: the last shown ticked method stays ticked", (document.querySelector('#page [data-in-tick="zh_hant|full"]') || {}).getAttribute &&
      document.querySelector('#page [data-in-tick="zh_hant|full"]').getAttribute("aria-disabled") === "true");
    var found = function (q, anchor) { return window.ZhiyiSearch.query(q).some(function (r) { return r.entry.page === "input" && r.entry.anchor === anchor; }); };
    check("hant: search leaves out a method not installed", !found("懒音", "jp-lazy") && !found("jyutping", "jp-initials") && found("bopomofo", "zy-layout"));
    setView(real);
    // The search finds Traditional's rows and opens the method's panel first.
    check("hant: search finds them", found("懒音", "jp-lazy") && found("ㄅㄆㄇ", "zy-layout") && found("倚天", "zy-layout") &&
      found("cangjie", "hant-tables") && found("字形", "hant-variant") && found("zhuyin tone", "zy-tone"));
    [["zy-tone", "zh_hant/zhuyin"], ["jp-pairs", "zh_hant/jyutping"], ["hant-tables", "zh_hant/table:cangjie5"], ["hant-variant", "zh_hant/"]].forEach(function (c) {
      input.reveal("zh_hans/full");
      input.reveal(c[0]);
      check("hant: search opens " + c[1] + " for " + c[0], has('#in-panel-card [data-anchor="' + c[0] + '"]'));
    });
    // Every entry of the page, from whichever panel is open, lands on a page that has its row.
    ["zh_hans/full", "zh_hans/", "en/", "en/words", "zh_hant/", "zh_hant/full", "zh_hant/zhuyin", "zh_hant/jyutping", "zh_hant/table:cangjie5"].forEach(function (from) {
      var lost = input.search.filter(function (e) {
        input.reveal(from);
        input.reveal(e.id);
        return !has('[data-anchor="' + e.id + '"]');
      }).map(function (e) { return e.id; });
      check("hant: every input entry found from " + from, lost.length === 0, lost.join(" "));
    });
    // Only a separately installed pack can be removed.
    var separate = JSON.parse(JSON.stringify(real));
    separate.input.hantPack = { state: "ready", version: "abc123", installedBytes: 240000000 };
    setView(separate);
    renderPage(false);
    check("hant: installed pack offers uninstall", has('[data-act="in-hant-uninstall"]'));
    check("hant: search finds uninstall", ["卸载", "解除安裝", "uninstall"].every(function (q) { return found(q, "hant-pack"); }));
    separate.input.hantPack.state = "bundled";
    setView(separate);
    renderPage(false);
    check("hant: bundled data has no uninstall", !has('[data-act="in-hant-uninstall"]'));
    // Without Traditional's data none of its entries is offered.
    var none = JSON.parse(JSON.stringify(real));
    none.input.hantReady = false;
    none.input.hantPack = { state: "missing", canInstall: true, busy: false, wanted: true, downloadBytes: 121668043, spaceBytes: 361000000 };
    none.values["languages.order"] = ["zh_hans", "en"];
    none.values["languages.memory_scope"] = "app";
    setView(none);
    renderPage(false);
    check("hant: search leaves Traditional out when it is not installed", !found("bopomofo", "zy-layout") && !found("字形", "hant-variant") &&
      !found("cangjie", "hant-tables") && !found("粤拼", "jp-data") && found("辅助码", "aux-code"));
    check("hant: install page remains available without a switchable Traditional row",
      found("繁体输入包", "hant-pack") && !has('[data-in-tick="zh_hant"]') && has('[data-act="in-hant-preview"]') &&
      has('[data-act="in-hant-online"]') && has('[data-act="in-hant-file"]') && has('[data-act="in-hant-url"]') &&
      document.getElementById("in-langs").textContent.indexOf(t("input.hant_saved")) >= 0);
    check("memory: app mode marks defaults, including English, without a current app",
      has('[data-path="languages.memory_scope"] button:last-child[aria-checked="true"]') && has('[data-act="in-clear-languages"]') &&
      !has(".in-tag.now") && ["zh_hans", "en"].every(function (lang) {
        var dot = document.querySelector('#page [data-lang="' + lang + '"] .in-dot.cur');
        return dot && dot.title === t("input.memory_default");
      }));
    none.input.hantPack.busy = true;
    setView(none);
    renderPage(false);
    check("hant: no duplicate install while busy", has('.in-hant-pack[aria-busy="true"]') &&
      !has('[data-act="in-hant-online"]') && !has('[data-act="in-hant-file"]'));
    none.input.hantPack = { state: "unavailable", canInstall: false, busy: false };
    setView(none);
    renderPage(false);
    check("hant: invalid data has no install or download links", has(".in-hant-pack") &&
      !has('[data-act="in-hant-online"]') && !has('[data-act="in-hant-file"]') && !has('[data-act="in-hant-url"]'));
    setView(real);
    // About: the three sources, each with its link, who made it and its licence's link, and the notices.
    page = "about";
    renderPage(false);
    var links = Array.prototype.map.call(document.querySelectorAll("#page [data-about-link]"), function (b) { return b.getAttribute("data-about-link"); });
    check("hant: About's data sources", ["libchewing_data", "rime_cantonese", "wordshk", "cc_by_4", "lgpl_2_1"].every(function (l) { return links.indexOf(l) >= 0; }) &&
      has('[data-anchor="about-data"]'));
    var text = document.getElementById("page").textContent;
    check("hant: About's attribution", ["about.data_zhuyin_by", "about.data_jyutping_by", "about.data_wordshk_by", "about.data_notices"].every(function (k) {
      return text.indexOf(t(k)) >= 0; }));
    page = "general";
    renderPage(false);
    return B.call("about.copyLink", { link: "cc_by_4" }).then(function (r) {
      check("hant: the licence's address", r && /^https:..creativecommons\.org.licenses.by.4\.0.$/.test(r.url || ""));
    }, function () { check("hant: the licence's address", false); });
  }

  // Languages & input's sub-pages (owner 2026-12-18): each row's › opens its language's or method's
  // own page (‹, breadcrumb, the panel) and the list hides; ‹, Esc and Alt+← come back to the list
  // scrolled where it was; Enter on a handle opens the row; a search result opens the right sub-page;
  // the switch keys only move the list's ● and leave an open sub-page open.
  function subpageSelftest(check) {
    var input = window.ZhiyiPages.get("input");
    var real = view;
    var shown = function (id) { var el = document.getElementById(id); return !!el && !el.hidden; };
    var key = function (el, k, alt) { el.dispatchEvent(new KeyboardEvent("keydown", { key: k, altKey: !!alt, bubbles: true, cancelable: true })); };
    page = "input";
    renderPage(false);
    check("sub: the page opens on its list", shown("in-list") && !shown("in-sub") && input.isOpen() === "" &&
      !has("#in-panel-card [data-path]") && !document.querySelector("#page .in-pfoot .in-grow"));
    function has(sel) { return !!document.querySelector("#page " + sel); }
    var ways = ["click", "escape", "alt-left"];
    var panels = input.panels();
    check("sub: every language and method has a sub-page", panels.length >= 16, String(panels.length));
    panels.forEach(function (id, i) {
      var a = id.split("/");
      var open = document.querySelector('#page [data-in-key="open|' + CSS.escape(a[0] + "|" + a[1]) + '"]');
      content.scrollTop = 120;
      var top = content.scrollTop;
      if (open) open.click();
      var crumbs = (document.getElementById("in-crumbs") || {}).textContent || "";
      var lname = t(a[0] === "en" ? "input.lang_en" : a[0] === "zh_hant" ? "input.lang_zh_hant" : "input.lang_zh_hans");
      check("sub: › opens " + id, !!open && input.isOpen() === id && shown("in-sub") && !shown("in-list") &&
        has("#in-panel-card > *") && crumbs.indexOf(t("nav.input")) === 0 && crumbs.indexOf(lname) > 0 &&
        (a[1] ? crumbs.split("›").length === 3 : crumbs.split("›").length === 2), crumbs);
      var way = ways[i % ways.length];
      var backBtn = document.querySelector("#in-sub .in-back");
      if (way === "click") backBtn.click();
      else key(backBtn, way === "escape" ? "Escape" : "ArrowLeft", way === "alt-left");
      check("sub: " + way + " back from " + id, input.isOpen() === "" && shown("in-list") && !shown("in-sub") &&
        Math.abs(content.scrollTop - top) < 2, content.scrollTop + " vs " + top);
    });
    // Enter on a handle opens its row; Esc in a text box does not leave.
    var grip = document.querySelector('#page [data-grip="M|zh_hans|full"]');
    if (grip) key(grip, "Enter");
    check("sub: Enter on a handle opens the row", input.isOpen() === "zh_hans/full");
    var box = document.querySelector("#in-panel-card input");
    if (box) key(box, "Escape");
    check("sub: Esc in a text box stays", !box || input.isOpen() === "zh_hans/full");
    // The switch keys (config.changed + input.now): the ● moves, the sub-page stays.
    var switched = JSON.parse(JSON.stringify(real));
    switched.input = switched.input || {};
    switched.input.now = { language: "zh_hans", method: "wubi" };
    switched.values["engine.input_style"] = "wubi";
    if ((switched.values["languages.zh_hans.methods"] || []).indexOf("wubi") < 0) switched.values["languages.zh_hans.methods"].push("wubi");
    setView(switched);
    check("sub: a switch key leaves the sub-page open", input.isOpen() === "zh_hans/full" && shown("in-sub"));
    check("sub: a switch key moves the list's ●", has('.in-dot.cur[data-in-now="zh_hans|wubi"]') && !has('.in-dot.cur[data-in-now="zh_hans|full"]'));
    setView(real);
    // The breadcrumb's language opens the language's page; the search opens the right sub-page.
    var crumbLang = document.querySelector('#in-crumbs [data-in-pick="zh_hans|"]');
    if (crumbLang) crumbLang.click();
    check("sub: the breadcrumb's language opens its page", input.isOpen() === "zh_hans/");
    var navInput = document.querySelector('#sidebar [data-nav="input"]');
    if (navInput) navInput.click();
    check("sub: the sidebar's own page goes back to the list", !!navInput && input.isOpen() === "" && shown("in-list"));
    input.reveal("zh_hans/");
    [["fuzzy-enable", /^zh_hans\/(full|shuangpin)$|^zh_hant\/(full|shuangpin)$/], ["zy-tone", /^zh_hant\/zhuyin$/], ["auto-space", /^en\/words$/],
     ["punctuation-en", /^en\/$/], ["wubi-overflow", /\/(wubi|table:)/], ["wubi-sentence", /^zh_hans\/wubi$/],
     ["switch-lang", /^$/], ["languages", /^$/]].forEach(function (c) {
      goTo("input", c[0]);
      var at = document.querySelector('#page [data-anchor="' + c[0] + '"]');
      check("sub: search jumps to " + c[0], c[1].test(input.isOpen()) && !!at && !at.closest("[hidden]"), input.isOpen());
    });
    page = "general";
    renderPage(false);
  }

  // A chosen scheme's own block (scheme_block.js, DESIGN §3.8): every scheme in a dropdown has one
  // (schemes.info answers it); an imported one has its 5 manage buttons, a built-in one view + export.
  function schemeSelftest(check) {
    var S = window.ZhiyiSchemeBlock;
    var buttons = function (html) { return (html.match(/data-scheme-op="/g) || []).length; };
    var imported = S.rowsHtml({ kind: "shuangpin", ref: "custom:x", builtin: false, state: "ok", source: "x", zeroInitials: [["ai", ["ai", "ad"]]],
      v: ["v"], ve: ["t"], aliases: "standard", example: { text: "你好", keys: "nihc" } }, "foot");
    check("schemes: an imported scheme's 5 manage buttons", buttons(imported) === 5 &&
      ["recheck", "reimport", "export", "folder", "delete"].every(function (op) { return imported.indexOf('data-scheme-op="' + op + '"') >= 0; }));
    check("schemes: the block shows zero initials, ü and the example", imported.indexOf("ad") > 0 && imported.indexOf("nihc") > 0 && imported.indexOf("ü") >= 0);
    var builtin = S.rowsHtml({ kind: "aux", ref: "components", builtin: true, canExport: true, maxCodeLen: 2, alphabet: "a-z" }, "foot");
    check("schemes: a built-in scheme's view and export", buttons(builtin) === 2 && builtin.indexOf('data-scheme-op="view"') >= 0);
    check("schemes: 我的码表 alone has no block", S.rowsHtml({ kind: "aux", ref: "user", builtin: true, user: true }, "foot") === "" &&
      S.rowsHtml({ kind: "aux", ref: "user", builtin: true, user: true }, "head") === "");
    var chain = Promise.resolve();
    var lists = { shuangpin: "methods.zh_hans.shuangpin.shuangpin_scheme", aux: "methods.zh_hans.full.aux_code_scheme" };
    Object.keys(lists).forEach(function (kind) {
      ((view.options && view.options[lists[kind]]) || []).forEach(function (o) {
        chain = chain.then(function () { return B.call("schemes.info", { kind: kind, ref: o.v }); }).then(function (info) {
          var shown = S.rowsHtml(info, "head") + S.rowsHtml(info, "foot");
          check("schemes: block of " + o.v, info.ref === o.v && (o.v === "user" ? info.user === true : shown.indexOf("data-scheme-op") > 0));
        }, function (e) { check("schemes: block of " + o.v, false, String((e && e.code) || e)); });
      });
    });
    return chain;
  }

  // The punctuation tables (#62, punct_drawer.js + web_api_basic.cc): one per language, each over
  // its own defaults (English: every key itself; Traditional: 「」『』); the drawer opens the
  // language's table, "Copy from…" fills it with another's and OK sets that language's path;
  // Traditional's two presets. Leaves the draft as it found it.
  function punctSelftest(check, expect) {
    // The draft as the host has it now (the checks before call config.set without showing the answers).
    return B.call("config.view").then(function (v) {
      setView(v);
      return punctChecks(check, expect);
    });
  }
  function punctChecks(check, expect) {
    var P = window.ZhiyiPunct;
    var hant = !!(view.input && view.input.hantReady);
    var saved = { zh_hans: view.values["punctuation.keys"], en: view.values["punctuation.en.keys"], zh_hant: view.values["punctuation.zh_hant.keys"] };
    var wasDirty = !!view.dirtyAny;
    var cellOf = function (r, key, col) {
      var row = (r.table.rows || []).filter(function (x) { return x.key === key; })[0];
      return row ? row[col] : undefined;
    };
    // Polls until `test` gives something truthy (the drawer's answers come back on their own).
    var waitFor = function (test) {
      return new Promise(function (resolve) {
        var n = 0;
        (function poll() {
          var got = test();
          if (got || ++n > 100) resolve(got);
          else setTimeout(poll, 30);
        })();
      });
    };
    var langs = ["zh_hans", "en"].concat(hant ? ["zh_hant"] : []);
    check("punct: a path per language", P.path("zh_hans") === "punctuation.keys" && P.path("en") === "punctuation.en.keys" &&
      P.path("zh_hant") === "punctuation.zh_hant.keys");
    check("punct: the view has each shown language's table", Array.isArray(saved.zh_hans) && Array.isArray(saved.en) &&
      (hant ? Array.isArray(saved.zh_hant) && typeof view.values["punctuation.zh_hant.preset"] === "string"
            : !("punctuation.zh_hant.keys" in view.values) && !("punctuation.zh_hant.preset" in view.values)));
    // Each language's panel opens the drawer on its own table.
    var input = window.ZhiyiPages.get("input");
    page = "input";
    renderPage(false);
    langs.forEach(function (l) {
      input.reveal(l + "/");
      check("punct: " + l + " panel's Edit…", !!document.querySelector('#page [data-act="in-punct"][data-lang="' + l + '"]') &&
        !!document.querySelector('#page [data-paths="' + P.path(l) + '"]'));
    });
    // Traditional's panel: drawn from the real view when its data is installed, else from a copy of
    // the view that has it (as tableSelftest does for the import link).
    var real = view;
    if (!hant) {
      var on = JSON.parse(JSON.stringify(real));
      on.input = on.input || {};
      on.input.hantReady = true;
      on.values["languages.order"] = (on.values["languages.order"] || ["zh_hans", "en"]).concat(["zh_hant"]);
      on.values["languages.zh_hant.order"] = ["full"];
      on.values["languages.zh_hant.methods"] = ["full"];
      on.values["languages.zh_hant.input_style"] = "full";
      on.values["languages.zh_hant.variant"] = "generic";
      on.values["punctuation.zh_hant.keys"] = [];
      on.values["punctuation.zh_hant.preset"] = "curly";
      setView(on);
      renderPage(false);
    }
    input.reveal("zh_hant/");
    check("punct: Traditional's panel: two presets and Edit…", document.querySelectorAll('#page [data-path="punctuation.zh_hant.preset"] [data-v]').length === 2 &&
      !!document.querySelector('#page [data-act="in-punct"][data-lang="zh_hant"]') && !document.querySelector('#page [data-path="languages.zh_hant.punct"]'));
    if (!hant) {
      check("punct: the preset lit", (document.querySelector('#page [data-path="punctuation.zh_hant.preset"] [aria-checked="true"]') || {}).getAttribute &&
        document.querySelector('#page [data-path="punctuation.zh_hant.preset"] [aria-checked="true"]').getAttribute("data-v") === JSON.stringify("curly"));
      setView(real);
    }
    page = "general";
    renderPage(false);
    var hans = null;
    return B.call("punct.table", { lang: "en", keys: [] }).then(function (r) {
      check("punct: English's defaults are the keys themselves", r.table.rows.length > 20 && r.table.count === 0 &&
        r.table.rows.every(function (x) { return x.half === x.key; }));
      return B.call("punct.table", { lang: "zh_hans", keys: [] });
    }).then(function (r) {
      hans = r;
      check("punct: Simplified's defaults are Chinese", cellOf(r, ",", "half") !== "," && cellOf(r, "[", "half") !== "[");
      return hant ? B.call("punct.table", { lang: "zh_hant", keys: [] }) : expect(B.call("punct.table", { lang: "zh_hant" }), "bad_request");
    }).then(function (r) {
      if (hant) {
        check("punct: Traditional's defaults 「」『』", cellOf(r, "[", "half") === "「" && cellOf(r, "{", "half") === "『" &&
          cellOf(r, ",", "half") === cellOf(hans, ",", "half"));
      } else {
        check("punct: Traditional's table refused without its data", r);
      }
      return B.call("punct.edit", { lang: "en", keys: [], key: ",", column: "half", text: "，" });
    }).then(function (r) {
      check("punct: an English key changed", r.table.count === 1 && cellOf(r, ",", "half") === "，" && r.keys[0].key === ",");
      return expect(B.call("punct.table", { lang: "xx" }), "bad_request");
    }).then(function (pass) {
      check("punct: an unknown language refused", pass);
      return expect(B.call("punct.copy", { lang: "en", from: "en" }), "bad_request");
    }).then(function (pass) {
      check("punct: copy from itself refused", pass);
      return expect(B.call("punct.copy", { lang: "en" }), "bad_request");
    }).then(function (pass) {
      check("punct: copy without a source refused", pass);
      return B.call("config.set", { path: "punctuation.en.keys", value: [] });
    }).then(function () {
      return B.call("config.set", { path: "punctuation.keys", value: [] });
    }).then(function () {
      return B.call("punct.copy", { lang: "en", from: "zh_hans" });
    }).then(function (r) {
      check("punct: copy Simplified into English", r.table.count > 5 && cellOf(r, ",", "half") === cellOf(hans, ",", "half") &&
        cellOf(r, "[", "full") === cellOf(hans, "[", "full"));
      return B.call("config.set", { path: "punctuation.en.keys", value: r.keys });
    }).then(function (r) {
      check("punct: English's table set", r.view.values["punctuation.en.keys"].length > 5 && r.view.values["punctuation.keys"].length === 0);
      return B.call("punct.copy", { lang: "zh_hans", from: "en" });
    }).then(function (r) {
      check("punct: copy back is no change", r.table.count === 0);
      return B.call("config.set", { path: "punctuation.en.keys", value: saved.en });
    }).then(function () {
      return B.call("config.set", { path: "punctuation.keys", value: saved.zh_hans });
    }).then(function () {
      if (!hant) return null;
      return B.call("config.set", { path: "punctuation.zh_hant.preset", value: "curly" }).then(function (r) {
        var keys = r.view.values["punctuation.zh_hant.keys"];
        check("punct: the curly preset", r.view.values["punctuation.zh_hant.preset"] === "curly" &&
          keys.some(function (k) { return k.key === "["; }));
        return B.call("config.set", { path: "punctuation.zh_hant.preset", value: "corner" });
      }).then(function (r) {
        check("punct: the corner preset", r.view.values["punctuation.zh_hant.preset"] === "corner" &&
          !r.view.values["punctuation.zh_hant.keys"].some(function (k) { return k.key === "[" && k.half; }));
        return expect(B.call("config.set", { path: "punctuation.zh_hant.preset", value: "custom" }), "bad_value");
      }).then(function (pass) {
        check("punct: no preset 'custom' to apply", pass);
        return B.call("config.set", { path: "punctuation.zh_hant.keys", value: [{ key: "[", half: "〔" }] });
      }).then(function (r) {
        check("punct: neither preset when changed", r.view.values["punctuation.zh_hant.preset"] === "custom");
        return B.call("config.set", { path: "punctuation.zh_hant.keys", value: saved.zh_hant });
      });
    }).then(function () {
      return B.call("config.view");
    }).then(function (v) {
      setView(v);
      return B.call("punct.table", { lang: "zh_hans" });  // the draft's Simplified table, as "Copy from…" takes it
    }).then(function (r) {
      hans = r;
      // The drawer itself: English's table, "Copy from…" Simplified, OK sets English's path.
      P.open("en");
      return waitFor(function () { return document.querySelector('#drawer-layer .pt-wrap[data-pt-lang="en"] .pt-cell'); });
    }).then(function (cell) {
      var drawer = document.querySelector("#drawer-layer .drawer");
      check("punct: the drawer opens English's table", !!cell && drawer.querySelector("#drawer-title").textContent.indexOf(t("input.lang_en")) >= 0 &&
        drawer.querySelector("thead").textContent.indexOf(t("punct.col_half_plain")) >= 0 && !!drawer.querySelector('[data-drawer="copy"]'));
      drawer.querySelector('[data-drawer="copy"]').click();
      var items = Array.prototype.slice.call(document.querySelectorAll("#menu-layer .menu-item"));
      check("punct: copy from the other languages", items.length === langs.length - 1 &&
        items.every(function (x) { return x.textContent !== t("input.lang_en"); }));
      var from = items.filter(function (x) { return x.textContent === t("input.lang_zh_hans"); })[0];
      if (from) from.click();
      var want = cellOf(hans, ",", "half");
      return waitFor(function () {
        var c = document.querySelector('#drawer-layer [data-pt-key=","][data-pt-col="half"]');
        return c && c.textContent === want;
      });
    }).then(function (copied) {
      check("punct: the drawer shows the copy", !!copied);
      document.querySelector('#drawer-layer [data-drawer="ok"]').click();
      return waitFor(function () {
        var keys = view.values["punctuation.en.keys"] || [];
        return !U.drawerIsOpen() && JSON.stringify(keys) !== JSON.stringify(saved.en) && !busy;
      });
    }).then(function (set) {
      check("punct: OK sets English's table", !!set);
      return B.call("config.set", { path: "punctuation.en.keys", value: saved.en });
    }).then(function (r) {
      setView(r.view);
      check("punct: the draft is back", !!r.view.dirtyAny === wasDirty, wasDirty + " " + r.view.dirtyAny + " " + (r.view.dirty || []).join(" "));
      U.closeDrawer();
    });
  }

  // ---------------------------------------------------------------- for tests (cdp.py)
  window.ZhiyiApp = {
    state: function () {
      return {
        page: page,
        ported: ported(page),
        dirty: !!view.dirtyAny,
        dirtyPaths: (view.dirty || []).slice(),
        busy: busy,
        sheet: U.sheetIsOpen(),
        drawer: U.drawerIsOpen(),
        menu: !!document.querySelector("#menu-layer .menu"),
        search: !$("#search-results").hidden,
        footerNote: $("#footer-note").classList.contains("show") ? $("#footer-note").textContent : "",
        lang: lang,
      };
    },
    view: function () { return view; },
    navigate: function (id) { navigate(id, false); return page; },
    goTo: goTo,
    // Values -> controls again (a page that drew new rows of its own: pages/input.js).
    sync: function () { sync(false); },
    // For the pages' own controls (pages/*.js): a value through config.set as the rows do, a view
    // from the host's answer, an error under the page.
    setValue: setValue,
    setBusy: setBusy,
    setView: setView,
    footerError: footerError,
    // Apply the edits (config.apply) -> Promise<bool>; a host answer with {view, strings, lang}
    // (an imported backup: maybe another language) shown as config.set's is (pages/dictionary.js).
    apply: apply,
    applyResult: function (r) {
      if (!r) return;
      if (r.strings) {
        U.setStrings(r.strings);
        lang = r.lang || lang;
        setView(r.view);
        renderChrome();
        renderPage(false);
        return;
      }
      setView(r.view);
    },
  };

  // Every page's module, then the host's data (a page without a file is simply not ported).
  function loadPages() {
    return Promise.all(U.PAGES.map(function (p) {
      return new Promise(function (resolve) {
        var s = document.createElement("script");
        s.src = "pages/" + p.id + ".js";
        s.async = false;  // in the list's order
        s.onload = s.onerror = function () { resolve(); };
        document.body.appendChild(s);
      });
    }));
  }

  if (!B.available) {
    // Opened outside the settings program (a browser): nothing to show.
    document.body.textContent = "";
    return;
  }
  loadPages().then(function () { return B.call("app.init"); }).then(start).catch(function () { document.body.textContent = ""; });
})();
