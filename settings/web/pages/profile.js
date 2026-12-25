// The Profile page (个人主页, issue #78; dev/design/issue-78-profile-plan.zh-CN.md): what zhiyi-server counted
// per day (profile_stats.json, read by web_api_profile.cc profile.get): the account and the day of use, the
// totals of the period chosen at the top right, a year of typing, one card for the built-in word
// model (all its versions together), a card per other model and plugin in a group that folds, and a few insights. Every number is worked out here from the days. The charts are SVG drawn here: sizes as
// attributes, colours by class (profile.css), a <title> per mark for its tooltip. Its switch and the
// button that clears it are on the Privacy page. How a page module is written: the top of ui.js.
(function () {
  "use strict";
  var U = window.ZhiyiUI;
  var B = window.ZhiyiBridge;
  var t = U.t, esc = U.esc;

  var DAY = 86400000;
  var RANGES = ["today", "yesterday", "7", "30", "month", "last_month", "custom"];
  var RANGE_KEYS = {
    today: "profile.range_today", yesterday: "profile.range_yesterday", "7": "profile.range_7", "30": "profile.range_30",
    month: "profile.range_month", last_month: "profile.range_last_month", custom: "profile.range_custom",
  };
  var SCENES = [["word", "profile.scene_word"], ["sentence", "profile.scene_sentence"], ["next", "profile.scene_next"],
    ["translate", "profile.scene_translate"], ["voice", "profile.scene_voice"]];
  var HEAT_VIEWS = [["daily", "profile.view_daily"], ["weekly", "profile.view_weekly"], ["total", "profile.view_total"]];
  var METHOD_KEYS = {
    full: "profile.m_full", shuangpin: "profile.m_shuangpin", zhuyin: "profile.m_zhuyin", jyutping: "profile.m_jyutping",
    wubi: "profile.m_wubi", english: "profile.m_english", mixed: "profile.m_mixed", voice: "profile.m_voice",
  };
  var LANG_KEYS = { hans: "profile.lang_hans", hant: "profile.lang_hant", en: "profile.lang_en" };

  // What the page shows (kept while the window is open).
  var state = { range: "30", from: 0, to: 0, heat: "daily", scenes: {}, others: false };  // others: unfolded
  var data = null;  // {name, stats}
  var root = null;

  // ---- days: numbers of days since 1970-01-01, local calendar
  function dayNum(y, m, d) { return Math.round(Date.UTC(y, m - 1, d) / DAY); }
  function parseDay(s) {
    var m = /^(\d{4})-(\d{2})-(\d{2})$/.exec(s || "");
    return m ? dayNum(+m[1], +m[2], +m[3]) : NaN;
  }
  function dayDate(n) { return new Date(n * DAY); }  // read with the UTC getters
  function dayText(n) { return dayDate(n).toISOString().slice(0, 10); }
  function todayNum() { var d = new Date(); return dayNum(d.getFullYear(), d.getMonth() + 1, d.getDate()); }

  function lang() { return (window.ZhiyiApp.state().lang) || "zh-CN"; }
  function fmt(n) { return Math.round(n).toLocaleString(lang()); }
  function compact(n) {
    if (n < 10000) return fmt(n);
    return new Intl.NumberFormat(lang(), { notation: "compact", maximumFractionDigits: 1 }).format(n);
  }
  function pct(a, b) { return b > 0 ? (Math.round(a / b * 1000) / 10) + "%" : "—"; }
  function shortDate(n) {
    return new Intl.DateTimeFormat(lang(), { month: "short", day: "numeric", timeZone: "UTC" }).format(dayDate(n));
  }
  function monthName(n) { return new Intl.DateTimeFormat(lang(), { month: "short", timeZone: "UTC" }).format(dayDate(n)); }

  // The built-in word model changes its name with every version: its counts under the older names are added to the
  // newest one's, day by day (the file keeps them apart). Translation and voice are other models.
  // test/settings/profile_merge_test.py runs it.
  function mergeBuiltinVersions(days) {
    var newest = "", isWordModel = function (p, scenes) {
      return p.indexOf("builtin:") === 0 && ["word", "sentence", "next"].some(function (s) { return scenes && scenes[s]; });
    };
    Object.keys(days).sort().forEach(function (k) {
      var models = days[k].models || {};
      var names = Object.keys(models).filter(function (p) { return isWordModel(p, models[p]); }).sort();
      // On the day of an update both are there: the one not seen before is the new one.
      var fresh = names.filter(function (p) { return p !== newest; });
      if (fresh.length) newest = fresh[fresh.length - 1];
    });
    Object.keys(days).forEach(function (k) {
      var models = days[k].models || {}, sum = null;
      Object.keys(models).forEach(function (p) {
        if (!isWordModel(p, models[p])) return;
        var scenes = models[p];
        delete models[p];
        if (!sum) { sum = scenes; return; }
        Object.keys(scenes).forEach(function (s) {
          var to = sum[s] = sum[s] || {};
          Object.keys(scenes[s]).forEach(function (field) {
            var v = scenes[s][field];
            if (!Array.isArray(v)) { to[field] = (to[field] || 0) + v; return; }
            to[field] = v.map(function (n, i) { return n + ((to[field] || [])[i] || 0); });
          });
        });
      });
      if (sum) models[newest] = sum;
    });
  }

  // ---- the counts
  function days() { return (data && data.stats && data.stats.days) || {}; }
  function day(n) { return days()[dayText(n)]; }
  function num(v) { return typeof v === "number" && isFinite(v) ? v : 0; }
  // Characters and words typed on day n (all languages and methods).
  function typedOn(n) {
    var d = day(n), sum = 0;
    if (!d || !d.typing) return 0;
    Object.keys(d.typing).forEach(function (l) {
      Object.keys(d.typing[l] || {}).forEach(function (m) { var c = d.typing[l][m] || {}; sum += num(c.han) + num(c.latin); });
    });
    return sum;
  }
  function active(n) { return typedOn(n) > 0; }
  // Sum of one field of one provider's scene over days from..to; provider "" = every provider.
  function modelSum(from, to, provider, scene, field) {
    var sum = 0;
    for (var n = from; n <= to; n++) {
      var d = day(n);
      if (!d || !d.models) continue;
      Object.keys(d.models).forEach(function (p) {
        if (provider && p !== provider) return;
        var s = d.models[p] && d.models[p][scene];
        if (s) sum += num(s[field]);
      });
    }
    return sum;
  }
  // Latency buckets of a provider's scene over the range, added up.
  function latencies(from, to, provider, scene) {
    var sum = [];
    for (var n = from; n <= to; n++) {
      var d = day(n), s = d && d.models && d.models[provider] && d.models[provider][scene];
      if (!s || !Array.isArray(s.lat)) continue;
      s.lat.forEach(function (v, i) { sum[i] = (sum[i] || 0) + num(v); });
    }
    return sum;
  }
  // The time (ms, as text) under which `q` of the calls were: bucket i holds [bounds[i-1], bounds[i]) (the first
  // from 0), read as spread evenly over it; in the last one, past the last bound, it is "<last bound>+".
  // null without calls. test/settings/profile_quantile_test.py runs it.
  function quantile(buckets, bounds, q) {
    var total = buckets.reduce(function (a, b) { return a + b; }, 0);
    if (!total || buckets.length !== bounds.length + 1) return null;
    var want = q * total, seen = 0;
    for (var i = 0; i < buckets.length; i++) {
      if (!buckets[i] || seen + buckets[i] < want) { seen += buckets[i]; continue; }
      if (i === bounds.length) return bounds[i - 1] + "+";
      var low = i ? bounds[i - 1] : 0;
      return String(Math.round(low + (bounds[i] - low) * (want - seen) / buckets[i]));
    }
    return null;
  }

  // ---- the period
  function period() {
    var today = todayNum(), d = dayDate(today), y = d.getUTCFullYear(), m = d.getUTCMonth() + 1;
    switch (state.range) {
      case "today": return [today, today];
      case "yesterday": return [today - 1, today - 1];
      case "7": return [today - 6, today];
      case "month": return [dayNum(y, m, 1), today];
      case "last_month": return [m === 1 ? dayNum(y - 1, 12, 1) : dayNum(y, m - 1, 1), dayNum(y, m, 1) - 1];
      case "custom": return [state.from, state.to];
      default: return [today - 29, today];
    }
  }
  function rangeText() {
    if (state.range !== "custom") return t(RANGE_KEYS[state.range]);
    return state.from === state.to ? shortDate(state.from) : shortDate(state.from) + " – " + shortDate(state.to);
  }

  // ---- providers: every one that has a count, in the order built-in first
  function providers() {
    var seen = {};
    Object.keys(days()).forEach(function (k) {
      var models = days()[k].models || {};
      Object.keys(models).forEach(function (p) {
        Object.keys(models[p] || {}).forEach(function (s) {
          var c = models[p][s] || {};
          if (num(c.use) || num(c.shown) || num(c.taken)) (seen[p] = seen[p] || {})[s] = true;
        });
      });
    });
    // The word models first, then translation, then voice; by name within each.
    var order = SCENES.map(function (s) { return s[0]; });
    return Object.keys(seen).sort().map(function (p) {
      return { key: p, plugin: p.indexOf("plugin:") === 0, scenes: order.filter(function (s) { return seen[p][s]; }),
        main: p.indexOf("builtin:") === 0 && ["word", "sentence", "next"].some(function (s) { return seen[p][s]; }) };
    }).sort(function (a, b) { return order.indexOf(a.scenes[0]) - order.indexOf(b.scenes[0]); });
  }
  function providerName(key) {
    var names = (data.stats && data.stats.names) || {};
    var id = key.slice(key.indexOf(":") + 1);
    if (key.indexOf("plugin:") === 0) return names[key] || id;
    if (id === "translator") return t("profile.model_translator");
    if (id === "sensevoice") return "SenseVoice-Small";
    if (/^qwen/.test(id)) return "Qwen3-ASR-0.6B";
    return id.replace(/_/g, "-");
  }

  // ---- charts
  function seg(attr, options, current, labelText) {
    return '<div class="seg profile-seg" role="group" aria-label="' + esc(labelText) + '"><span class="seg-thumb"></span>' +
      options.map(function (o) {
        return '<button type="button" ' + attr + '="' + esc(o[0]) + '" aria-pressed="' + (o[0] === current) + '">' + esc(t(o[1])) + "</button>";
      }).join("") + "</div>";
  }
  // Days from..to in groups of at most `bars` (a long period: several days a bar): [{from, to}].
  function groups(from, to, bars) {
    var size = Math.max(1, Math.ceil((to - from + 1) / bars)), out = [];
    for (var n = from; n <= to; n += size) out.push({ from: n, to: Math.min(to, n + size - 1) });
    return out;
  }
  function groupText(g) { return g.from === g.to ? shortDate(g.from) : shortDate(g.from) + " – " + shortDate(g.to); }

  var W1 = 400, H = 140, TOP = 14, BASE = 128;
  // Bars of value(g) per group.
  // `wide`: a chart across the whole card (twice the width, the same height).
  function barChart(gs, value, unit, wide) {
    var W = wide ? 2 * W1 : W1;
    var values = gs.map(value), max = Math.max.apply(null, values.concat([1]));
    var step = W / gs.length, width = Math.max(1, Math.min(14, step * 0.7));
    var out = '<svg class="profile-chart" viewBox="0 0 ' + W + " " + H + '" width="100%" role="img" aria-hidden="true">' +
      '<line class="axis" x1="0" y1="' + BASE + '" x2="' + W + '" y2="' + BASE + '"/>';
    gs.forEach(function (g, i) {
      var h = values[i] / max * (BASE - TOP);
      var x = i * step + (step - width) / 2;
      out += '<rect class="bar" x="' + x.toFixed(1) + '" y="' + (BASE - h).toFixed(1) + '" width="' + width.toFixed(1) +
        '" height="' + Math.max(h, values[i] ? 1 : 0).toFixed(1) + '" rx="2"><title>' + esc(groupText(g) + " · " + unit(values[i])) + "</title></rect>";
      // the whole column answers the hover, not only a short bar
      out += '<rect class="hit" x="' + (i * step).toFixed(1) + '" y="0" width="' + step.toFixed(1) + '" height="' + BASE +
        '"><title>' + esc(groupText(g) + " · " + unit(values[i])) + "</title></rect>";
    });
    return out + "</svg>";
  }
  // A rate per group (part / whole), as a line over a filled area; groups without a whole are left out.
  function rateChart(gs, part, whole) {
    var W = W1;
    var points = [];
    gs.forEach(function (g, i) {
      var w = whole(g);
      if (w > 0) points.push({ i: i, g: g, r: part(g) / w });
    });
    var low = points.length ? Math.min.apply(null, points.map(function (p) { return p.r; })) : 0;
    var floor = Math.max(0, Math.floor((low * 100 - 5) / 10) * 10) / 100;
    var step = W / Math.max(1, gs.length);
    function x(p) { return (gs.length === 1 ? W / 2 : p.i * W / (gs.length - 1)); }
    function y(p) { return BASE - (p.r - floor) / Math.max(0.01, 1 - floor) * (BASE - TOP); }
    var out = '<svg class="profile-chart" viewBox="0 0 ' + W + " " + H + '" width="100%" role="img" aria-hidden="true">' +
      '<line class="axis" x1="0" y1="' + BASE + '" x2="' + W + '" y2="' + BASE + '"/>' +
      '<text class="tick" x="0" y="10">100%</text><text class="tick" x="0" y="' + (BASE - 3) + '">' + Math.round(floor * 100) + "%</text>";
    if (points.length > 1) {
      var line = points.map(function (p, k) { return (k ? "L" : "M") + x(p).toFixed(1) + " " + y(p).toFixed(1); }).join(" ");
      out += '<path class="area" d="' + line + " L" + x(points[points.length - 1]).toFixed(1) + " " + BASE + " L" +
        x(points[0]).toFixed(1) + " " + BASE + 'Z"/><path class="line" d="' + line + '"/>';
    }
    points.forEach(function (p) {
      var tip = groupText(p.g) + " · " + pct(p.r, 1);
      out += '<circle class="' + (points.length > 1 ? "dot" : "dot one") + '" cx="' + x(p).toFixed(1) + '" cy="' + y(p).toFixed(1) +
        '" r="' + (points.length > 1 ? 2 : 4) + '"><title>' + esc(tip) + "</title></circle>" +
        '<rect class="hit" x="' + (x(p) - step / 2).toFixed(1) + '" y="0" width="' + step.toFixed(1) + '" height="' + BASE + '"><title>' + esc(tip) + "</title></rect>";
    });
    return out + "</svg>";
  }

  // A year of typing: 53 weeks (Monday first) up to today, coloured in five steps.
  function heatmap() {
    var today = todayNum();
    var weekday = (dayDate(today).getUTCDay() + 6) % 7;
    var start = today - weekday - 52 * 7;
    var cells = [], running = 0, weekTotals = [];
    for (var n = start; n <= today; n++) {
      var v = typedOn(n), col = Math.floor((n - start) / 7);
      running += v;
      weekTotals[col] = (weekTotals[col] || 0) + v;
      cells.push({ n: n, col: col, row: (n - start) % 7, day: v, total: running });
    }
    var value = function (c) { return state.heat === "weekly" ? weekTotals[c.col] : state.heat === "total" ? c.total : c.day; };
    var nonzero = cells.map(value).filter(function (v) { return v > 0; }).sort(function (a, b) { return a - b; });
    var q = [0.25, 0.5, 0.75].map(function (f) { return nonzero.length ? nonzero[Math.floor(f * (nonzero.length - 1))] : 0; });
    var level = function (v) { return !v ? 0 : v <= q[0] ? 1 : v <= q[1] ? 2 : v <= q[2] ? 3 : 4; };
    var S = 14, C = 11, TOPH = 16;
    var out = '<svg class="profile-heat" viewBox="0 0 ' + (53 * S) + " " + (TOPH + 7 * S) + '" width="100%" role="img" aria-hidden="true">';
    var lastMonth = -1;
    for (var col = 0; col < 53; col++) {
      var first = start + col * 7, month = dayDate(first).getUTCMonth();
      if (month !== lastMonth && col < 51) out += '<text class="tick" x="' + (col * S) + '" y="10">' + esc(monthName(first)) + "</text>";
      lastMonth = month;
    }
    cells.forEach(function (c) {
      var v = value(c);
      var when = state.heat === "weekly" ? shortDate(start + c.col * 7) + " – " + shortDate(Math.min(today, start + c.col * 7 + 6)) : shortDate(c.n);
      out += '<rect class="hm' + level(v) + '" x="' + (c.col * S) + '" y="' + (TOPH + c.row * S) + '" width="' + C + '" height="' + C +
        '" rx="2.5"><title>' + esc(when + " · " + t("profile.chars", fmt(v))) + "</title></rect>";
    });
    return out + "</svg>";
  }

  // ---- the parts of the page
  function initials(name) {
    var words = String(name || "").trim().split(/\s+/).filter(Boolean);
    if (!words.length) return "";
    if (words.length === 1) return Array.from(words[0])[0].toUpperCase();
    return (Array.from(words[0])[0] + Array.from(words[1])[0]).toUpperCase();
  }
  function paintHead() {
    var name = (data && data.name) || "";
    var first = parseDay(data && data.stats && data.stats.first_day);
    var av = root.querySelector("#profile-avatar");
    av.textContent = initials(name);
    var hash = 0;
    Array.from(name).forEach(function (c) { hash = (hash * 31 + c.codePointAt(0)) % 997; });
    av.className = "profile-avatar av" + (hash % 5);
    root.querySelector("#profile-name").textContent = name || t("nav.profile");
    root.querySelector("#profile-since").textContent = isNaN(first) ? "" : t("profile.day_n", fmt(todayNum() - first + 1));
    root.querySelector("#profile-range-val").textContent = rangeText();
  }

  function stat(value, key) {
    return '<div class="profile-stat"><div class="profile-stat-value">' + esc(value) + '</div><div class="profile-stat-label">' + esc(t(key)) + "</div></div>";
  }
  function paintTotals(from, to) {
    var total = 0, peak = 0;
    for (var n = from; n <= to; n++) {
      var v = typedOn(n);
      total += v;
      peak = Math.max(peak, v);
    }
    // Streaks are over every day kept, not the period; today without typing yet does not break the current one.
    var today = todayNum(), longest = 0, run = 0;
    var kept = Object.keys(days()).map(parseDay).filter(function (d) { return !isNaN(d); });
    var start = kept.length ? Math.min.apply(null, kept) : today;
    for (var d = start; d <= today; d++) {
      run = active(d) ? run + 1 : 0;
      longest = Math.max(longest, run);
    }
    var end = active(today) ? today : today - 1, current = 0;
    while (end >= start && active(end)) { current++; end--; }
    var helped = modelSum(from, to, "", "word", "helped") + modelSum(from, to, "", "sentence", "helped");
    root.querySelector("#profile-totals").innerHTML = stat(compact(total), "profile.typed") + stat(fmt(peak), "profile.peak") +
      stat(fmt(helped), "profile.helped") + stat(t("profile.days", fmt(longest)), "profile.longest") +
      stat(t("profile.days", fmt(current)), "profile.current");
  }

  function paintActivity() {
    root.querySelector("#profile-heat-seg").innerHTML = seg("data-heat", HEAT_VIEWS, state.heat, t("profile.activity"));
    root.querySelector("#profile-heat").innerHTML = heatmap();
  }

  // One provider's card for the scene chosen on it.
  function modelCard(p, from, to) {
    var scene = state.scenes[p.key];
    if (p.scenes.indexOf(scene) < 0) scene = state.scenes[p.key] = p.scenes[0];
    var gs = groups(from, to, 60);
    var sum = function (field) { return modelSum(from, to, p.key, scene, field); };
    var per = function (field) { return function (g) { return modelSum(g.from, g.to, p.key, scene, field); }; };
    var times = function (v) { return t("profile.times", fmt(v)); };
    var chars = function (v) { return t("profile.line_chars", fmt(v)); };
    var head = '<div class="profile-card-head"><span class="profile-card-title">' + esc(providerName(p.key)) +
      (p.plugin ? "" : '<span class="profile-tag">' + esc(t("profile.builtin")) + "</span>") + "</span>" +
      (p.scenes.length > 1 ? seg("data-scene", SCENES.filter(function (s) { return p.scenes.indexOf(s[0]) >= 0; }), scene, providerName(p.key)) : "") + "</div>";
    function box(title, value, chart) {
      return '<div class="profile-box"><div class="profile-box-head">' + esc(t(title)) + "<b>" + esc(value) + "</b></div>" + chart + "</div>";
    }
    var body, line = [];
    if (scene === "word" || scene === "sentence") {
      body = '<div class="profile-two">' + box("profile.rate_top", pct(sum("top"), sum("use")), rateChart(gs, per("top"), per("use"))) +
        box("profile.bars_helped", times(sum("helped")) + " · " + pct(sum("helped"), sum("use")), barChart(gs, per("helped"), times)) + "</div>";
      line = [t("profile.line_use", fmt(sum("use"))), t("profile.line_top", fmt(sum("top"))), t("profile.line_helped", fmt(sum("helped")))];
    } else if (scene === "next") {
      body = '<div class="profile-two">' + box("profile.rate_taken", pct(sum("taken"), sum("shown")), rateChart(gs, per("taken"), per("shown"))) +
        box("profile.bars_taken", times(sum("taken")), barChart(gs, per("taken"), times)) + "</div>";
      line = [t("profile.line_shown", fmt(sum("shown"))), t("profile.line_taken", fmt(sum("taken"))), t("profile.line_first", fmt(sum("first")))];
    } else if (scene === "translate") {
      body = '<div class="profile-one">' + box("profile.bars_use", times(sum("use")), barChart(gs, per("use"), times, true)) + "</div>";
    } else {
      body = '<div class="profile-one">' + box("profile.bars_chars", chars(sum("han")), barChart(gs, per("han"), chars, true)) + "</div>";
      line = [t("profile.line_use", fmt(sum("use")))];
    }
    var bounds = (data.stats && data.stats.latency_bounds_ms) || [];
    var lat = latencies(from, to, p.key, scene), p50 = quantile(lat, bounds, 0.5), p95 = quantile(lat, bounds, 0.95);
    if (p50 !== null) line.push(t("profile.line_speed", p50, p95));
    if (sum("timeout")) line.push(t("profile.line_timeout", fmt(sum("timeout"))));
    return '<div class="card profile-card" data-provider="' + esc(p.key) + '">' + head + body +
      (line.length ? '<div class="profile-line">' + esc(line.join(" · ")) + "</div>" : "") + "</div>";
  }
  function paintModels(from, to) {
    var all = providers();
    root.querySelector("#profile-models").innerHTML = all.filter(function (p) { return p.main; })
      .map(function (p) { return modelCard(p, from, to); }).join("");
    var others = all.filter(function (p) { return !p.main; });
    root.querySelector("#profile-others-list").innerHTML = others.map(function (p) { return modelCard(p, from, to); }).join("") +
      (others.some(function (p) { return p.plugin; }) ? "" : U.card('<div class="profile-empty">' + esc(t("profile.no_plugins")) + ' · <button type="button" class="link" data-act="profile-browse">' +
        esc(t("profile.browse")) + "</button></div>"));
    paintOthersFold();
  }
  function paintOthersFold() {
    root.querySelector("#profile-others-head").setAttribute("aria-expanded", String(state.others));
    root.querySelector("#profile-others-fold").classList.toggle("closed", !state.others);
  }

  function paintInsights(from, to) {
    var methods = {}, langs = {}, total = 0, busiest = null;
    for (var n = from; n <= to; n++) {
      var d = day(n);
      if (!d || !d.typing) continue;
      Object.keys(d.typing).forEach(function (l) {
        Object.keys(d.typing[l] || {}).forEach(function (m) {
          var c = d.typing[l][m] || {}, v = num(c.han) + num(c.latin);
          langs[l] = (langs[l] || 0) + v;
          total += v;
          if (m !== "next" && m !== "translate") methods[m] = (methods[m] || 0) + v;
        });
      });
      var v = typedOn(n);
      if (v > 0 && (!busiest || v > busiest.v)) busiest = { n: n, v: v };
    }
    var methodTotal = 0, top = null;
    Object.keys(methods).forEach(function (m) { methodTotal += methods[m]; if (!top || methods[m] > methods[top]) top = m; });
    var methodName = function (m) {
      if (m.indexOf("table:") === 0) return t("profile.m_table") + " " + m.slice(6);
      return METHOD_KEYS[m] ? t(METHOD_KEYS[m]) : m;
    };
    var languages = ["hans", "hant", "en"].filter(function (l) { return langs[l] > 0; })
      .map(function (l) { return t(LANG_KEYS[l]) + " " + pct(langs[l], total); }).join(" · ");
    var voice = 0;
    for (var k = from; k <= to; k++) {
      var dv = day(k);
      Object.keys((dv && dv.typing) || {}).forEach(function (l) { var c = dv.typing[l].voice; if (c) voice += num(c.han) + num(c.latin); });
    }
    var rows = [
      ["profile.top_method", top && methods[top] > 0 ? methodName(top) + " · " + pct(methods[top], methodTotal) : "—"],
      ["profile.languages", languages || "—"],
      ["profile.next_rate", pct(modelSum(from, to, "", "next", "taken"), modelSum(from, to, "", "next", "shown"))],
      ["profile.sentence_rate", pct(modelSum(from, to, "", "sentence", "top"), modelSum(from, to, "", "sentence", "use"))],
      ["profile.voice_typed", voice ? t("profile.chars", fmt(voice)) : "—"],
      ["profile.best_day", busiest ? shortDate(busiest.n) + " · " + t("profile.chars", fmt(busiest.v)) : "—"],
    ];
    root.querySelector("#profile-insights").innerHTML = U.card(rows.map(function (r) {
      return '<div class="profile-kv"><span>' + esc(t(r[0])) + "</span><span>" + esc(r[1]) + "</span></div>";
    }).join(""));
  }

  function paint() {
    if (!root || !data) return;
    var p = period();
    paintHead();
    paintTotals(p[0], p[1]);
    paintActivity();
    paintModels(p[0], p[1]);
    paintInsights(p[0], p[1]);
    U.placeThumbs(true);
  }

  function render() {
    var head = '<div class="page-head profile-head"><span class="profile-avatar av0" id="profile-avatar" aria-hidden="true"></span>' +
      '<div class="profile-who"><h1 class="page-title" id="profile-name">' + esc(t("nav.profile")) + '</h1><div class="profile-since" id="profile-since"></div></div>' +
      '<button type="button" class="select profile-range" data-act="profile-range" aria-haspopup="listbox" aria-expanded="false">' +
      '<span class="profile-range-label">' + esc(t("profile.range")) + '</span><span class="val" id="profile-range-val">' + esc(rangeText()) + "</span>" +
      U.svg('<path d="M3 4.5 6 7.5 9 4.5"/>', "0 0 12 12") + "</button></div>";
    var activity = U.card('<div class="profile-card-head"><span class="profile-card-title">' + esc(t("profile.activity")) +
      '</span><span id="profile-heat-seg"></span></div><div id="profile-heat"></div>');
    return head +
      U.section("", U.block({ anchor: "profile-totals", id: "profile-totals", cls: "card profile-totals" })) +
      U.section("", U.block({ anchor: "profile-activity", cls: "profile-activity" }, activity)) +
      U.section("", U.block({ anchor: "profile-models", id: "profile-models", cls: "profile-cards" })) +
      U.section("", U.block({ anchor: "profile-plugins" },
        '<button type="button" class="profile-fold" id="profile-others-head" data-act="profile-others" aria-expanded="false" aria-controls="profile-others-fold">' +
        U.svg('<path d="M4.5 3 7.5 6 4.5 9"/>', "0 0 12 12") + "<span>" + esc(t("profile.others")) + "</span></button>" +
        '<div class="collapsible closed" id="profile-others-fold"><div class="inner"><div class="profile-cards" id="profile-others-list"></div></div></div>')) +
      U.section(t("profile.insights"), U.block({ anchor: "profile-insights", id: "profile-insights" }));
  }

  function chooseCustom() {
    var p = period();
    U.drawer({
      title: t("profile.range_custom"), center: true,
      body: '<label class="field"><span class="field-label">' + esc(t("profile.custom_from")) + '</span><input type="date" class="text-input" id="profile-from"></label>' +
        '<label class="field"><span class="field-label">' + esc(t("profile.custom_to")) + '</span><input type="date" class="text-input" id="profile-to"></label>',
      buttons: [{ id: "ok", text: t("button.ok"), primary: true }, { id: "cancel", text: t("button.cancel") }],
      onOpen: function (panel) {
        panel.querySelector("#profile-from").value = dayText(p[0]);
        panel.querySelector("#profile-to").value = dayText(p[1]);
      },
      onButton: function (id, panel) {
        if (id !== "ok") return true;
        var a = parseDay(panel.querySelector("#profile-from").value), b = parseDay(panel.querySelector("#profile-to").value);
        if (isNaN(a) || isNaN(b)) return false;
        state.range = "custom";
        state.from = Math.min(a, b);
        state.to = Math.max(a, b);
        paint();
        return true;
      },
    });
  }

  function onClick(e) {
    var el = e.target.closest("[data-act], [data-heat], [data-scene]");
    if (!el) return;
    if (el.dataset.heat) {
      state.heat = el.dataset.heat;
      paintActivity();
      U.placeThumbs(false);
    } else if (el.dataset.scene) {
      var card = el.closest("[data-provider]");
      state.scenes[card.dataset.provider] = el.dataset.scene;
      paint();
    } else if (el.dataset.act === "profile-others") {
      state.others = !state.others;
      paintOthersFold();
      U.placeThumbs(false);
    } else if (el.dataset.act === "profile-browse") {
      window.ZhiyiApp.goTo("models");
    } else if (el.dataset.act === "profile-range") {
      var items = RANGES.map(function (r) { return { v: r, text: t(RANGE_KEYS[r]) }; });
      U.showMenu(el, items, state.range, function (v) {
        if (v === "custom") return chooseCustom();
        state.range = v;
        paint();
      });
    }
  }

  function mount(el) {
    root = el;
    el.addEventListener("click", onClick);
    B.call("profile.get").then(function (r) {
      if (root !== el) return;
      data = r || { stats: {} };
      mergeBuiltinVersions(days());
      paint();
    }, function (err) { U.toast((err && err.text) || t("web.invalid_value"), "error"); });
  }
  function unmount() {
    if (root) root.removeEventListener("click", onClick);
    root = null;
    U.closeMenu(false);
  }

  // Settings search (search.js): one entry per part, `id` = its anchor.
  var search = [
    { id: "profile-totals", title: "profile.typed", options: ["profile.peak", "profile.helped", "profile.longest", "profile.current", "profile.range"],
      keywords: "个人主页 统计 打字数 连续 profile statistics streak" },
    { id: "profile-activity", title: "profile.activity", options: ["profile.view_daily", "profile.view_weekly", "profile.view_total"], keywords: "热力图 活动 heatmap" },
    { id: "profile-models", title: "profile.rate_top", options: ["profile.scene_word", "profile.scene_sentence", "profile.scene_next", "profile.bars_helped"],
      keywords: "模型 选对率 帮到 速度 model accuracy speed" },
    { id: "profile-plugins", title: "profile.others", options: ["profile.scene_translate", "profile.scene_voice"], keywords: "插件 外掛 plugin" },
    { id: "profile-insights", title: "profile.insights", options: ["profile.top_method", "profile.languages", "profile.next_rate", "profile.sentence_rate", "profile.voice_typed", "profile.best_day"],
      keywords: "洞察 占比 insights" },
  ];

  window.ZhiyiPages.register({ id: "profile", render: render, mount: mount, unmount: unmount, search: search });
})();
