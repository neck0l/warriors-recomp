/*
 * The Warriors Recomp — static site renderer for docs/site/data/tracker.json
 * No dependencies, no tracking, no external requests. Works from file:// via
 * the inline fallback markup baked into index.html (see docs/site/tools/sync_fallback.mjs).
 */
(function (root, factory) {
  "use strict";
  var api = factory();
  if (typeof module !== "undefined" && module.exports) {
    module.exports = api;
  }
  if (root) {
    root.WarriorsTracker = api;
  }
})(typeof window !== "undefined" ? window : null, function () {
  "use strict";

  var TRACKER_URL = "data/tracker.json";
  var TICK_SVG =
    '<svg viewBox="0 0 24 24" aria-hidden="true" focusable="false">' +
    '<path d="M4 12.6l5.2 5.6L20 5.4" fill="none" stroke="currentColor" stroke-width="4" stroke-linecap="round" stroke-linejoin="round"/>' +
    "</svg>";
  var ARROW_SVG =
    '<svg class="icon" viewBox="0 0 24 24" aria-hidden="true" focusable="false">' +
    '<path d="M5 12h14M13 6l6 6-6 6" fill="none" stroke="currentColor" stroke-width="2.2" stroke-linecap="round" stroke-linejoin="round"/>' +
    "</svg>";

  function esc(value) {
    return String(value == null ? "" : value)
      .replace(/&/g, "&amp;")
      .replace(/</g, "&lt;")
      .replace(/>/g, "&gt;")
      .replace(/"/g, "&quot;")
      .replace(/'/g, "&#39;");
  }

  function fmtInt(n) {
    var s = String(Math.round(Number(n) || 0));
    return s.replace(/\B(?=(\d{3})+(?!\d))/g, ",");
  }

  function fmt1(n) {
    return (Math.round((Number(n) || 0) * 10) / 10).toFixed(1);
  }

  function pctText(n) {
    var r = Math.round((Number(n) || 0) * 10) / 10;
    return (Math.abs(r - Math.round(r)) < 0.05 ? String(Math.round(r)) : r.toFixed(1)) + "%";
  }

  function pctWidth(n) {
    return Math.max(0, Math.min(100, Number(n) || 0)).toFixed(2).replace(/\.?0+$/, "") + "%";
  }

  function chip(state, label) {
    return '<span class="chip chip-' + esc(state || "wip") + '">' + esc(label || state || "") + "</span>";
  }

  function summary(data) {
    var tracks = (data && data.tracks) || [];
    var totalWeight = 0;
    var earned = 0;
    var verified = 0;
    var untested = 0;
    tracks.forEach(function (t) {
      var w = Number(t.weight) || 0;
      var v = Math.max(0, Math.min(100, Number(t.value) || 0));
      totalWeight += w;
      earned += (w * v) / 100;
      if (t.state === "verified") verified += 1;
      if (t.state === "untested") untested += 1;
    });
    var weighted = totalWeight > 0 ? (earned / totalWeight) * 100 : 0;
    var declared = data && data.overall ? Number(data.overall.percent) : NaN;
    var mismatch = isFinite(declared) && Math.abs(declared - weighted) > 0.05;
    // The workstreams are the evidence; if overall.percent drifts from them, show the computed value.
    var pct = isFinite(declared) && !mismatch ? declared : weighted;
    return {
      tracks: tracks,
      totalWeight: totalWeight,
      earned: earned,
      weighted: weighted,
      declared: declared,
      mismatch: mismatch,
      pct: pct,
      verifiedTracks: verified,
      untestedTracks: untested,
      totalTracks: tracks.length
    };
  }

  function renderHeroFacts(data) {
    var facts = (data && data.hero_facts) || [];
    return facts.map(function (f) {
      return (
        '<li class="fact">' +
        '<strong class="fact-value">' + esc(f.value) + "</strong>" +
        '<span class="fact-label">' + esc(f.label) + "</span>" +
        (f.sub ? '<span class="fact-sub">' + esc(f.sub) + "</span>" : "") +
        "</li>"
      );
    }).join("");
  }

  function renderMeta(data, live) {
    var m = (data && data.meta) || {};
    var pill = live
      ? '<span class="led led-good" aria-hidden="true"></span> Live from <code>data/tracker.json</code>'
      : '<span class="led led-warn" aria-hidden="true"></span> Built-in snapshot (inline fallback)';
    var title = live
      ? "Fetched from " + (m.data_file || "data/tracker.json") + " when this page loaded."
      : "Live tracker.json was not fetched (file:// preview or offline). Showing the inline snapshot baked into index.html.";
    var stage = [m.version, m.stage].filter(Boolean).join(" · ");
    return (
      '<p class="meta-pill" title="' + esc(title) + '">' + pill + "</p>" +
      (m.snapshot ? '<span class="meta-item"><b>Snapshot</b> ' + esc(m.snapshot) + "</span>" : "") +
      (stage ? '<span class="meta-item"><b>Data</b> ' + esc(stage) + "</span>" : "") +
      (m.title_id ? '<span class="meta-item"><b>Title ID</b> ' + esc(m.title_id) + "</span>" : "")
    );
  }

  function renderPlanStamp(data) {
    var s = summary(data);
    var pct = pctText(s.pct);
    var label = "Tracker stamp: " + pct + " done. " + s.verifiedTracks + " of " + s.totalTracks + " workstreams verified, " + s.untestedTracks + " untested.";
    return (
      '<div class="plan-stamp" role="img" aria-label="' + esc(label) + '">' +
      '<span class="plan-stamp-big">TRACKER: ' + esc(pct) + "</span>" +
      "<small>" + esc(s.verifiedTracks + " OF " + s.totalTracks + " WORKSTREAMS VERIFIED") + "</small>" +
      '<span class="plan-stamp-sub">' + esc(s.untestedTracks + " untested · no partial credit") + "</span>" +
      "</div>"
    );
  }

  function renderPlanChecklist(data) {
    var items = (data && data.milestones) || [];
    var verified = items.filter(function (m) { return m.state === "verified"; });
    var untested = items.filter(function (m) { return m.state !== "verified"; });

    function item(m) {
      var done = m.state === "verified";
      var box = done
        ? '<span class="plan-box plan-box-on" aria-hidden="true">' + TICK_SVG + "</span>"
        : '<span class="plan-box" aria-hidden="true"></span>';
      return (
        '<li class="plan-item ' + (done ? "is-done" : "is-open") + '" data-milestone="' + esc(m.id || "") + '">' +
        box +
        "<div><strong>" + esc(m.label) + "</strong>" +
        (m.note ? '<span class="plan-note">' + esc(m.note) + "</span>" : "") +
        "</div></li>"
      );
    }

    return (
      '<div class="plan-group">' +
      '<h3 class="plan-group-title"><span class="plan-key plan-key-done" aria-hidden="true"></span>Done &amp; verified <span class="plan-count">' + verified.length + "</span></h3>" +
      '<ul class="plan-list">' + verified.map(item).join("") + "</ul>" +
      "</div>" +
      '<div class="plan-group">' +
      '<h3 class="plan-group-title"><span class="plan-key plan-key-open" aria-hidden="true"></span>Not yet tested <span class="plan-count">' + untested.length + "</span></h3>" +
      '<ul class="plan-list">' + untested.map(item).join("") + "</ul>" +
      "</div>"
    );
  }

  function renderRecompSnapshot(data) {
    var rows = (data && data.recomp_snapshot) || [];
    return rows.map(function (r) {
      return '<li><span class="rs-val">' + esc(r.value) + '</span><span class="rs-label">' + esc(r.label) + "</span></li>";
    }).join("");
  }

  function renderOverall(data) {
    var s = summary(data);
    var pct = s.pct;
    var shown = pctText(pct);
    var overall = (data && data.overall) || {};
    var summaryLine =
      "<strong>" + esc(fmt1(pct) + "% weighted completion") + "</strong> · " +
      esc(s.verifiedTracks + " of " + s.totalTracks + " workstreams verified · " + s.untestedTracks + " untested");
    var ariaText =
      (overall.label || "Weighted workstream tracker") + ": " + shown + " weighted (" + s.verifiedTracks + " of " + s.totalTracks + " workstreams verified, " + s.untestedTracks + " untested)";

    var calcRows = s.tracks.map(function (t) {
      var w = Number(t.weight) || 0;
      var v = Math.max(0, Math.min(100, Number(t.value) || 0));
      return (
        "<li><span>" + esc(t.label) + (t.state === "untested" ? " <em>(untested)</em>" : "") + "</span>" +
        "<b>" + w + " × " + v + "% = " + fmt1((w * v) / 100) + "</b></li>"
      );
    }).join("");

    var warn = s.mismatch
      ? '<p class="calc-warn" role="alert">Heads up: <code>tracker.json</code> declares <code>overall.percent</code> = ' + esc(String(s.declared)) +
        ", but the workstreams compute to " + esc(fmt1(s.weighted)) + "%. The computed value is shown above; update <code>overall.percent</code> to match.</p>"
      : "";

    return (
      '<div class="overall">' +
      '<div class="overall-figure">' +
      '<span class="overall-eyebrow">Weighted tracker</span>' +
      '<span class="overall-num" aria-hidden="true">' + esc(shown) + "</span>" +
      '<span class="overall-cap"><span class="led led-good" aria-hidden="true"></span> ' + esc(overall.label || "Weighted workstream tracker") + "</span>" +
      "</div>" +
      '<div class="overall-side">' +
      '<div class="overall-bar" role="progressbar" aria-valuemin="0" aria-valuemax="100" aria-valuenow="' + esc(String(Math.round(pct * 10) / 10)) + '" aria-valuetext="' + esc(ariaText) + '">' +
      '<div class="overall-fill" style="width:' + pctWidth(pct) + '"></div>' +
      "</div>" +
      '<div class="overall-scale" aria-hidden="true"><span>0%</span><span>25%</span><span>50%</span><span>75%</span><span>100%</span></div>' +
      '<p class="overall-summary">' + summaryLine + "</p>" +
      (overall.note ? '<p class="overall-note">' + esc(overall.note) + "</p>" : "") +
      warn +
      '<details class="calc"><summary>How the ' + esc(shown) + " is counted</summary>" +
      '<ul class="calc-list">' + calcRows + "</ul>" +
      '<p class="calc-total">Weighted total: ' + esc(fmt1(s.earned)) + " / " + s.totalWeight + " = " + esc(fmt1(s.weighted)) + "%</p>" +
      "</details>" +
      "</div>" +
      "</div>"
    );
  }

  function renderStats(data) {
    var stats = (data && data.stats) || [];
    return stats.map(function (st) {
      return (
        '<article class="stat-card" data-stat="' + esc(st.id) + '">' +
        '<div class="stat-top"><h4 class="stat-label">' + esc(st.label) + "</h4>" + chip(st.state, st.state_label) + "</div>" +
        '<p class="stat-value">' + esc(st.value) + "</p>" +
        '<p class="stat-detail">' + esc(st.detail) + "</p>" +
        "</article>"
      );
    }).join("");
  }

  function renderTracks(data) {
    var tracks = (data && data.tracks) || [];
    return tracks.map(function (t) {
      var value = Math.max(0, Math.min(100, Number(t.value) || 0));
      var state = t.state || "wip";
      var untested = state === "untested";
      var pctLabel = untested ? "0%" : value + "%";
      var aria = t.label + ": " + value + " percent, " + (t.state_label || state) + " (weight " + t.weight + " of 100)";
      return (
        '<article class="track-card is-' + esc(state) + '" data-track="' + esc(t.id || "") + '">' +
        '<div class="track-head">' +
        '<h4 class="track-name">' + esc(t.label) + "</h4>" +
        '<span class="track-pct" aria-hidden="true">' + esc(pctLabel) + "</span>" +
        "</div>" +
        '<div class="track-meta">' + chip(state, t.state_label) + '<span class="track-weight">Weight ' + esc(String(t.weight)) + " / 100</span></div>" +
        '<div class="track-bar" role="progressbar" aria-valuemin="0" aria-valuemax="100" aria-valuenow="' + value + '" aria-valuetext="' + esc(aria) + '">' +
        '<div class="track-fill" style="width:' + pctWidth(value) + '"></div>' +
        "</div>" +
        '<p class="track-note">' + esc(t.note) + "</p>" +
        "</article>"
      );
    }).join("");
  }

  function renderMilestoneRows(data) {
    var items = (data && data.milestones) || [];
    return items.map(function (m) {
      var done = m.state === "verified";
      var mark = done
        ? '<span class="box-check" aria-hidden="true">' + TICK_SVG + "</span>"
        : '<span class="box-empty" aria-hidden="true"></span>';
      return (
        '<tr class="' + (done ? "row-verified" : "row-untested") + '">' +
        '<td class="cell-check">' + mark + "</td>" +
        '<td class="cell-label">' + esc(m.label) + "</td>" +
        "<td>" + chip(m.state, done ? "VERIFIED" : "UNTESTED") + "</td>" +
        '<td class="cell-note">' + esc(m.note || "") + "</td>" +
        "</tr>"
      );
    }).join("");
  }

  function renderEvidenceRows(data) {
    var rows = (data && data.evidence) || [];
    return rows.map(function (e) {
      return (
        '<tr data-evidence="' + esc(e.id || "") + '">' +
        '<td class="cell-check-name">' + esc(e.check) + "</td>" +
        '<td class="mono cell-result">' + esc(e.result) + "</td>" +
        '<td class="cell-evidence">' + chip(e.status, e.status_label) +
        (e.note ? '<span class="ev-note">' + esc(e.note) + "</span>" : "") + "</td>" +
        "</tr>"
      );
    }).join("");
  }

  function renderReleases(data) {
    var items = ((data && data.releases) || []).slice().reverse();
    return items.map(function (r) {
      return (
        '<li class="release-item' + (r.latest ? " is-latest" : "") + '">' +
        '<div class="release-head">' +
        '<span class="release-ver">' + esc(r.tag) + "</span>" +
        (r.latest ? '<span class="release-flag">LATEST</span>' : "") +
        '<time class="release-date" datetime="' + esc(r.date) + '">' + esc(r.date) + "</time>" +
        "</div>" +
        '<p class="release-note">' + esc(r.highlight) + "</p>" +
        '<a class="release-link" href="' + esc(r.url) + '" target="_blank" rel="noopener noreferrer">Release notes' + ARROW_SVG + "</a>" +
        "</li>"
      );
    }).join("");
  }

  function renderLimits(data) {
    var items = (data && data.limits) || [];
    return items.map(function (l) {
      return (
        '<li class="limit-card" data-limit="' + esc(l.id || "") + '">' +
        '<h4 class="limit-title">' + esc(l.title) + "</h4>" +
        "<p>" + esc(l.text) + "</p>" +
        "</li>"
      );
    }).join("");
  }

  function renderChecksumRows(data) {
    var rows = (data && data.checksums) || [];
    return rows.map(function (c) {
      var canCopy = c.copy !== false && c.value;
      var copyBtn = canCopy
        ? '<button type="button" class="copy-btn" data-copy="' + esc(c.value) + '" aria-label="Copy ' + esc(c.algo) + ' for ' + esc(c.item) + '"><span class="copy-text">Copy</span></button>'
        : "";
      var valueHtml = canCopy
        ? '<span class="hash">' + esc(c.value) + "</span>" + copyBtn
        : '<span class="hash-note">' + esc(c.value) + "</span>";
      return (
        '<tr>' +
        '<td class="cell-item"><span class="ck-item">' + esc(c.item) + "</span>" +
        (c.meta ? '<span class="ck-meta">' + esc(c.meta) + "</span>" : "") + "</td>" +
        '<td class="cell-algo"><span class="algo">' + esc(c.algo) + "</span></td>" +
        '<td class="cell-hash">' + valueHtml + "</td>" +
        "</tr>"
      );
    }).join("");
  }

  var BLOCKS = {
    "hero-facts": renderHeroFacts,
    "plan-stamp": renderPlanStamp,
    "plan-checklist": renderPlanChecklist,
    "recomp-snapshot": renderRecompSnapshot,
    "tracker-meta": renderMeta,
    "overall": renderOverall,
    "stats": renderStats,
    "tracks": renderTracks,
    "milestone-rows": renderMilestoneRows,
    "evidence-rows": renderEvidenceRows,
    "releases": renderReleases,
    "limits": renderLimits,
    "checksum-rows": renderChecksumRows
  };

  function validate(data) {
    if (!data || typeof data !== "object") {
      throw new Error("tracker.json is not an object");
    }
    ["hero_facts", "recomp_snapshot", "stats", "tracks", "milestones", "evidence", "releases", "limits", "checksums"].forEach(function (key) {
      if (!Array.isArray(data[key])) {
        throw new Error("tracker.json is missing the " + key + " list");
      }
    });
    if (!data.overall || typeof data.overall.percent !== "number" || !isFinite(data.overall.percent)) {
      throw new Error("tracker.json is missing overall.percent");
    }
    var totalWeight = data.tracks.reduce(function (acc, t) { return acc + (Number(t.weight) || 0); }, 0);
    if (Math.abs(totalWeight - 100) > 0.001) {
      throw new Error("workstream weights sum to " + totalWeight + " instead of 100");
    }
    return data;
  }

  function renderAll(data, live) {
    Object.keys(BLOCKS).forEach(function (key) {
      if (typeof document === "undefined") {
        return;
      }
      var el = document.getElementById(key);
      if (el) {
        el.innerHTML = BLOCKS[key](data, live === true);
      }
    });
  }

  function copyText(text) {
    if (typeof navigator !== "undefined" && navigator.clipboard && navigator.clipboard.writeText) {
      return navigator.clipboard.writeText(text).then(
        function () { return true; },
        function () { return legacyCopy(text); }
      );
    }
    return Promise.resolve(legacyCopy(text));
  }

  function legacyCopy(text) {
    try {
      var ta = document.createElement("textarea");
      ta.value = text;
      ta.setAttribute("readonly", "");
      ta.style.position = "fixed";
      ta.style.top = "-1000px";
      ta.style.opacity = "0";
      document.body.appendChild(ta);
      ta.select();
      var ok = document.execCommand("copy");
      document.body.removeChild(ta);
      return ok;
    } catch (err) {
      return false;
    }
  }

  function selectHashText(btn) {
    try {
      var cell = btn.closest ? btn.closest("td") : null;
      var hashEl = cell ? cell.querySelector(".hash") : null;
      if (!hashEl || !window.getSelection || !document.createRange) {
        return;
      }
      var range = document.createRange();
      range.selectNodeContents(hashEl);
      var sel = window.getSelection();
      sel.removeAllRanges();
      sel.addRange(range);
    } catch (err) {
      /* selection is a convenience only */
    }
  }

  function initCopyButtons() {
    document.addEventListener("click", function (ev) {
      var target = ev.target;
      var btn = target && target.closest ? target.closest(".copy-btn") : null;
      if (!btn) {
        return;
      }
      var text = btn.getAttribute("data-copy") || "";
      var label = btn.querySelector(".copy-text") || btn;
      copyText(text).then(function (ok) {
        btn.classList.toggle("is-copied", !!ok);
        if (ok) {
          label.textContent = "Copied";
          window.setTimeout(function () {
            btn.classList.remove("is-copied");
            label.textContent = "Copy";
          }, 1600);
        } else {
          // Clipboard blocked (e.g. http on a LAN address): select the hash so Ctrl+C works.
          selectHashText(btn);
          label.textContent = "Press Ctrl+C";
          window.setTimeout(function () {
            label.textContent = "Copy";
          }, 2400);
        }
      });
    });
  }

  function initScrollSpy() {
    if (!("IntersectionObserver" in window)) {
      return;
    }
    var links = Array.prototype.slice.call(document.querySelectorAll('.main-nav a[href^="#"]'));
    var map = {};
    links.forEach(function (a) {
      map[a.getAttribute("href").slice(1)] = a;
    });
    var sections = Object.keys(map)
      .map(function (id) { return document.getElementById(id); })
      .filter(Boolean);
    if (!sections.length) {
      return;
    }
    function setActive(id) {
      links.forEach(function (a) {
        var on = a === map[id];
        a.classList.toggle("is-active", on);
        if (on) {
          a.setAttribute("aria-current", "location");
        } else {
          a.removeAttribute("aria-current");
        }
      });
    }
    var io = new IntersectionObserver(
      function (entries) {
        entries.forEach(function (entry) {
          if (entry.isIntersecting) {
            setActive(entry.target.id);
          }
        });
      },
      { rootMargin: "-40% 0px -55% 0px", threshold: 0 }
    );
    sections.forEach(function (section) { io.observe(section); });
  }

  function initLightbox() {
    var dialog = document.getElementById("lightbox");
    var triggers = Array.prototype.slice.call(document.querySelectorAll("a[data-lightbox]"));
    if (!dialog || !triggers.length || typeof dialog.showModal !== "function") {
      return;
    }
    var img = document.getElementById("lightbox-img");
    var caption = document.getElementById("lightbox-caption");
    var tag = document.getElementById("lightbox-tag");
    var count = document.getElementById("lightbox-count");
    var btnClose = dialog.querySelector(".lb-close");
    var btnPrev = dialog.querySelector(".lb-prev");
    var btnNext = dialog.querySelector(".lb-next");
    var current = 0;
    var lastTrigger = null;

    function show(index) {
      current = (index + triggers.length) % triggers.length;
      var a = triggers[current];
      var inner = a.querySelector("img");
      img.src = a.getAttribute("href");
      img.alt = (inner && inner.getAttribute("alt")) || "";
      caption.textContent = a.getAttribute("data-caption") || "";
      tag.textContent = a.getAttribute("data-tag") || "";
      count.textContent = current + 1 + " / " + triggers.length;
    }

    function open(index, trigger) {
      lastTrigger = trigger || null;
      show(index);
      document.documentElement.classList.add("lightbox-open");
      dialog.showModal();
      if (btnClose) {
        btnClose.focus();
      }
    }

    triggers.forEach(function (a, index) {
      a.addEventListener("click", function (ev) {
        if (ev.metaKey || ev.ctrlKey || ev.shiftKey || ev.altKey) {
          return;
        }
        ev.preventDefault();
        open(index, a);
      });
    });

    if (btnClose) {
      btnClose.addEventListener("click", function () { dialog.close(); });
    }
    if (btnPrev) {
      btnPrev.addEventListener("click", function () { show(current - 1); });
    }
    if (btnNext) {
      btnNext.addEventListener("click", function () { show(current + 1); });
    }
    dialog.addEventListener("click", function (ev) {
      if (ev.target === dialog) {
        dialog.close();
      }
    });
    dialog.addEventListener("keydown", function (ev) {
      if (ev.key === "ArrowLeft") {
        ev.preventDefault();
        show(current - 1);
      } else if (ev.key === "ArrowRight") {
        ev.preventDefault();
        show(current + 1);
      }
    });
    dialog.addEventListener("close", function () {
      document.documentElement.classList.remove("lightbox-open");
      if (lastTrigger && typeof lastTrigger.focus === "function") {
        lastTrigger.focus();
      }
    });
  }

  function showFallback(reason) {
    document.documentElement.classList.add("tracker-fallback");
    var meta = document.getElementById("tracker-meta");
    if (meta) {
      meta.setAttribute(
        "title",
        "Live tracker.json could not be loaded (" + (reason || "fetch unavailable") + "). Showing the inline snapshot baked into index.html; serve this folder over HTTP for live data."
      );
    }
    if (typeof console !== "undefined" && console.warn) {
      console.warn("[tracker] using inline fallback:", reason);
    }
  }

  function loadTracker() {
    if (typeof fetch !== "function") {
      showFallback("fetch unavailable");
      return;
    }
    fetch(TRACKER_URL, { cache: "no-store" })
      .then(function (res) {
        if (!res.ok) {
          throw new Error("HTTP " + res.status);
        }
        return res.json();
      })
      .then(function (data) {
        validate(data);
        renderAll(data, true);
        document.documentElement.classList.add("tracker-live");
      })
      .catch(function (err) {
        showFallback(err && err.message ? err.message : String(err));
      });
  }

  function init() {
    if (typeof document === "undefined") {
      return;
    }
    initCopyButtons();
    initScrollSpy();
    initLightbox();
    loadTracker();
  }

  if (typeof document !== "undefined") {
    if (document.readyState === "loading") {
      document.addEventListener("DOMContentLoaded", init);
    } else {
      init();
    }
  }

  return {
    BLOCKS: BLOCKS,
    TRACKER_URL: TRACKER_URL,
    summary: summary,
    validate: validate,
    renderMeta: renderMeta,
    renderAll: renderAll
  };
});
