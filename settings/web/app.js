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
  var page = "general";
  var mounted = null;  // the page module whose mount() ran
  var lang = root.lang || "zh-CN";
  var busy = false;  // a save or a native dialog is running
  var systemDark = matchMedia("(prefers-color-scheme: dark)").matches;
  var cspViolations = [];
  document.addEventListener("securitypolicyviolation", function (e) {
    cspViolations.push(e.violatedDirective + " " + (e.blockedURI || ""));
  });

  function pageOf(id) { return U.PAGES.find(function (p) { return p.id === id; }) || U.PAGES[0]; }
  // The page's module; one without render() is not ported yet: the "open in the old window" card.
  function ported(id) { var d = window.ZhiyiPages.get(id); return !!(d && d.render); }
  function module() {
    var d = ported(page) ? window.ZhiyiPages.get(page) : window.ZhiyiPlaceholder;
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
      var text = dirty ? t("web.dirty") : "";
      if (note.dataset.text !== text) {
        note.dataset.text = text;
        note.innerHTML = text ? '<span class="dot"></span>' + esc(text) : "";
      }
      note.classList.toggle("show", dirty);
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

  function setBusy(on) { busy = on; syncFooter(); }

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
  function schemeDialog(act, kind) {
    if (busy) return;
    // The in-page sheet (pages/schemes.js); the host tells this page of changes (config.changed).
    if (window.ZhiyiSchemes) {
      if (act === "scheme-import") window.ZhiyiSchemes.import(kind); else window.ZhiyiSchemes.manage(kind);
      return;
    }
    setBusy(true);
    B.call(act === "scheme-import" ? "scheme.import" : "scheme.manage", { kind: kind }).then(function (r) {
      setBusy(false);
      setView(r.view);
    }).catch(function () { setBusy(false); });
  }
  // The old window on a page not here yet; this one closes (unapplied changes: ask first).
  function openLegacy(id) {
    if (busy) return;
    var go = function () {
      B.call("app.openLegacy", { page: id }).catch(function (e) { footerError((e && e.text) || t("web.legacy_failed")); });
    };
    if (!view.dirtyAny) { go(); return; }
    U.sheet(t("web.dirty"), t("web.legacy_dirty"), [
      { id: "apply", text: t("web.apply_and_open"), primary: true },
      { id: "discard", text: t("web.discard_and_open") },
      { id: "cancel", text: t("button.cancel") },
    ]).then(function (choice) {
      if (choice === "apply") apply().then(function (done) { if (done) go(); });
      else if (choice === "discard") go();
    });
  }

  function navigate(id, animate) {
    if (!U.PAGES.some(function (p) { return p.id === id; })) id = "general";
    closeOverlay(false);
    if (id === page) return;
    page = id;
    renderPage(animate);
  }

  // A search result: the page, then its row in view, flashed (search.js).
  function goTo(id, anchor) {
    navigate(id, true);
    if (!anchor) { content.scrollTop = 0; return; }
    requestAnimationFrame(function () {
      var el = $('#page [data-anchor="' + CSS.escape(anchor) + '"]');
      if (!el) return;  // not ported yet: the page alone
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
    if (nav) { navigate(nav.dataset.nav, true); return; }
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
      if (a.dataset.act === "legacy") openLegacy(a.dataset.page);
      else if (a.dataset.act === "scheme-import" || a.dataset.act === "scheme-manage") schemeDialog(a.dataset.act, a.dataset.scheme);
    }
  });
  document.addEventListener("keydown", function (e) {
    if (U.sheetKey(e) || U.menuKey(e) || U.drawerKey(e)) { e.preventDefault(); return; }
    if (U.sheetIsOpen() || U.drawerIsOpen()) return;
    if (e.key === "Escape" && closeOverlay(true)) { e.preventDefault(); return; }
    if ((e.ctrlKey && !e.altKey && !e.shiftKey && (e.key === "f" || e.key === "F")) || e.key === "F3") { focusSearch(); e.preventDefault(); return; }
    var sel = e.target.closest && e.target.closest("[data-kind=select]");
    if (sel && e.key === "ArrowDown") { sel.click(); e.preventDefault(); return; }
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
    page = U.PAGES.some(function (p) { return p.id === init.page; }) ? init.page : "general";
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
    // Both languages' texts first (the search matches zh-CN and en-US whatever the language).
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
      return expect(B.call("config.set", { path: "laya.enable", value: "yes" }), "wrong_type");
    }).then(function (pass) {
      check("wrong type refused", pass);
      return expect(B.call("config.set", { path: "engine.input_style", value: "cangjie" }), "bad_value");
    }).then(function (pass) {
      check("bad value refused", pass);
      return expect(B.call("config.set", { path: "engine.shuangpin_scheme", value: "no-such-scheme" }), "bad_value");
    }).then(function (pass) {
      check("unknown scheme refused", pass);
      return expect(B.call("app.openUrl", { url: "https://not-allowed.invalid/" }), "not_allowed");
    }).then(function (pass) {
      check("foreign URL refused", pass);
      return expect(B.call("no.such.type"), "unknown_type");
    }).then(function (pass) {
      check("unknown message refused", pass);
      return B.call("config.view");
    }).then(function (v) {
      check("config.view answers", !!(v && v.values));
      // Every page draws, and every setting of the view has a control on some page: a row's
      // [data-path], the [data-on] row around a page's own control (fuzzy pairs), a context box
      // ([data-ctx]), a row's [data-paths] (the settings its own control sets: key boxes, model
      // rows), or the drawn row of the search entry that names the path (punctuation drawer).
      var drawn = {};
      var byPath = window.ZhiyiSearch.entries().filter(function (e) { return e.path && e.anchor; });
      U.PAGES.forEach(function (p) {
        try {
          page = p.id; renderPage(false); check("page " + p.id, $("#page").children.length > 0);
          document.querySelectorAll("#page [data-path], #page [data-on], #page [data-ctx]").forEach(function (e) {
            drawn[e.getAttribute("data-path") || e.getAttribute("data-on") || e.getAttribute("data-ctx")] = true;
          });
          document.querySelectorAll("#page [data-paths]").forEach(function (e) {
            e.getAttribute("data-paths").split(" ").forEach(function (q) { drawn[q] = true; });
          });
          byPath.forEach(function (e) {
            if (e.page === p.id && document.querySelector('#page [data-anchor="' + e.anchor + '"]')) drawn[e.path] = true;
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
        entries.forEach(function (e) {
          if (e.page === p.id && e.anchor) check("anchor " + p.id + "#" + e.anchor, !!document.querySelector('#page [data-anchor="' + e.anchor + '"]'));
        });
      });
      page = "general";
      renderPage(false);
      var found = function (q, id, anchor) {
        return window.ZhiyiSearch.query(q).some(function (r) { return r.entry.page === id && r.entry.anchor === anchor; });
      };
      check("search finds 辅助码", found("辅助码", "general", "aux-code"));
      check("search finds fzm", found("fzm", "general", "aux-code"));
      check("search finds fuzhuma", found("fuzhuma", "general", "aux-code"));
      check("search finds an unported page's row", found("模糊", "fuzzy", "fuzzy-enable"));
      var missing = U.missingKeys();
      check("all texts found", missing.length === 0, missing.join(" "));
      check("no CSP violations", cspViolations.length === 0, cspViolations.join(" | "));
    }).catch(function (err) {
      check("self-test ran to the end", false, String((err && (err.code || err.message)) || err));
    }).then(function () {
      var failed = checks.filter(function (c) { return !c.ok; });
      B.call("app.selftest", { report: { ok: failed.length === 0, failed: failed, checks: checks.length, lang: lang } }).catch(function () {});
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
    // For the pages' own controls (pages/*.js): a value through config.set as the rows do, a view
    // from the host's answer, an error under the page.
    setValue: setValue,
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
