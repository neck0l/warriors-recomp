(function () {
  "use strict";

  var DATA_URL = "./data/coverage.json";
  var SVG_NS = "http://www.w3.org/2000/svg";
  var numberFmt = new Intl.NumberFormat("en-US");
  var state = {
    data: null,
    metric: "line_count",
    selectedId: null,
    treemapWidth: 0
  };

  function $(id) {
    return document.getElementById(id);
  }

  function fmt(value) {
    return numberFmt.format(Number(value) || 0);
  }

  function el(tag, className, text) {
    var node = document.createElement(tag);
    if (className) node.className = className;
    if (text !== undefined && text !== null) node.textContent = String(text);
    return node;
  }

  function clear(node) {
    while (node.firstChild) node.removeChild(node.firstChild);
  }

  function svgEl(tag, attrs) {
    var node = document.createElementNS(SVG_NS, tag);
    if (attrs) {
      Object.keys(attrs).forEach(function (key) {
        node.setAttribute(key, String(attrs[key]));
      });
    }
    return node;
  }

  function safeUrl(url) {
    return typeof url === "string" && /^https:\/\//.test(url) ? url : "#";
  }

  function externalLink(className, text, url) {
    var link = el("a", className, text);
    var href = safeUrl(url);
    link.href = href;
    if (href !== "#") {
      link.target = "_blank";
      link.rel = "noopener noreferrer";
    }
    return link;
  }

  function formatDate(iso) {
    if (!iso) return "date unknown";
    var date = new Date(iso);
    if (Number.isNaN(date.getTime())) return String(iso);
    return date.toISOString().slice(0, 10);
  }

  function formatDateTime(iso) {
    if (!iso) return "date unknown";
    var date = new Date(iso);
    if (Number.isNaN(date.getTime())) return String(iso);
    return date.toISOString().slice(0, 16).replace("T", " ") + " UTC";
  }

  function statusBadge(status) {
    return el("span", "badge badge-" + String(status).replace(/_/g, "-"), status);
  }

  function validateShape(data) {
    if (!data || typeof data !== "object") throw new Error("coverage.json is not an object");
    if (data.schema_version !== 2) throw new Error("unsupported schema_version");
    if (!data.project || !data.commit || !data.tags || !data.releases) throw new Error("missing snapshot metadata");
    if (!data.tracked || !Array.isArray(data.tracked.modules) || data.tracked.modules.length === 0) {
      throw new Error("missing tracked module list");
    }
    if (!data.coverage || !Array.isArray(data.milestones) || !data.rules) throw new Error("missing coverage, milestones, or rules");
    if (typeof data.coverage.modules_not_applicable !== "number" || typeof data.coverage.modules_untracked !== "number") {
      throw new Error("missing coverage category counts");
    }
    var seenModuleIds = {};
    data.tracked.modules.forEach(function (mod) {
      if (!mod || typeof mod.id !== "string" || seenModuleIds[mod.id]) throw new Error("invalid tracked module entry");
      seenModuleIds[mod.id] = true;
      if (["untracked", "not_applicable", "partial", "complete"].indexOf(mod.coverage_status) === -1) {
        throw new Error("invalid module coverage status");
      }
      if (["runtime", "tool", "non_runtime", "other"].indexOf(mod.coverage_scope) === -1) {
        throw new Error("invalid module coverage scope");
      }
      if (typeof mod.scope_note !== "string" || !mod.scope_note) throw new Error("missing module scope note");
      if (mod.coverage_scope === "non_runtime" && mod.coverage_status !== "not_applicable") {
        throw new Error("non-runtime module must be marked not applicable");
      }
      if (mod.coverage_scope !== "non_runtime" && mod.coverage_status === "not_applicable") {
        throw new Error("code/tool module cannot be not applicable");
      }
      if (mod.coverage_status === "partial" || mod.coverage_status === "complete") {
        if (!mod.coverage || typeof mod.coverage.covered_lines !== "number" || typeof mod.coverage.total_lines !== "number" || typeof mod.coverage.percent !== "number") {
          throw new Error("measured module missing coverage counts");
        }
      } else if (mod.coverage !== null) {
        throw new Error("unmeasured module must not carry coverage counts");
      }
    });
    if (!data.overall || typeof data.overall !== "object") throw new Error("missing overall coverage summary");
    if (["untracked", "partial", "complete"].indexOf(data.overall.status) === -1) {
      throw new Error("invalid overall coverage status");
    }
    if (data.overall.status === "untracked" && data.overall.percent !== null) {
      throw new Error("untracked overall coverage must not carry a percentage");
    }
    if (
      typeof data.overall.label !== "string" ||
      typeof data.overall.detail !== "string" ||
      typeof data.overall.note !== "string" ||
      typeof data.overall.recompiled_label !== "string" ||
      typeof data.overall.headline !== "string"
    ) {
      throw new Error("incomplete overall coverage summary");
    }
    if (!data.recompilation || typeof data.recompilation !== "object" || !data.recompilation.target || !data.recompilation.stats || !data.recompilation.provenance) {
      throw new Error("missing recompilation snapshot");
    }
    if (typeof data.recompilation.headline !== "string" || typeof data.recompilation.not_coverage !== "string") {
      throw new Error("incomplete recompilation snapshot");
    }
    if (typeof data.rules.stub_noop_rule !== "string" || !data.rules.stub_noop_rule) {
      throw new Error("missing stub/no-op rule");
    }
  }

  function renderHeaderLinks(data) {
    var repo = safeUrl(data.project.repo_url);
    $("repo-link").href = repo;
    $("roadmap-link").href = repo + "/blob/main/ROADMAP.md";
    $("contrib-link").href = repo + "/blob/main/CONTRIBUTING.md";
  }

  function makeCard(options) {
    var card = el(options.href ? "a" : "div", "status-card" + (options.tone ? " is-" + options.tone : ""));
    if (options.href) {
      var href = safeUrl(options.href);
      card.href = href;
      if (href !== "#") {
        card.target = "_blank";
        card.rel = "noopener noreferrer";
      }
    }
    card.appendChild(el("span", "card-label", options.label));
    card.appendChild(el("span", "card-value", options.value));
    card.appendChild(el("span", "card-sub", options.sub));
    return card;
  }

  function renderStatusCards(data) {
    var wrap = $("status-cards");
    clear(wrap);
    var commit = data.commit;
    var tags = data.tags;
    var releases = data.releases;
    var tracked = data.tracked;
    var coverage = data.coverage;
    var latestRelease = releases.latest;

    wrap.appendChild(makeCard({
      label: "Commit",
      value: commit.short_sha,
      sub: commit.ref + " (" + commit.ref_type + ")",
      href: commit.commit_url
    }));
    wrap.appendChild(makeCard({
      label: "Commit date",
      value: formatDate(commit.date),
      sub: formatDateTime(commit.date)
    }));
    wrap.appendChild(makeCard({
      label: "Latest tag",
      value: tags.latest || "none",
      sub: tags.at_head.length ? "at HEAD: " + tags.at_head.join(", ") : "latest git tag; not at HEAD"
    }));
    if (latestRelease) {
      wrap.appendChild(makeCard({
        label: "Release",
        value: latestRelease.tag_name,
        sub: latestRelease.name || (latestRelease.published_at ? formatDate(latestRelease.published_at) : "GitHub release"),
        href: latestRelease.html_url
      }));
    } else {
      wrap.appendChild(makeCard({
        label: "Release",
        value: "untracked",
        sub: tags.latest ? "release lookup unavailable; latest tag " + tags.latest : "no release metadata",
        tone: "untracked"
      }));
    }
    wrap.appendChild(makeCard({
      label: "Tracked files",
      value: fmt(tracked.file_count),
      sub: fmt(tracked.text_file_count) + " text / " + fmt(tracked.binary_file_count) + " binary"
    }));
    wrap.appendChild(makeCard({
      label: "Tracked lines",
      value: fmt(tracked.line_count),
      sub: "text files only; binary excluded"
    }));
    wrap.appendChild(makeCard({
      label: "Coverage manifest",
      value: coverage.status,
      sub: coverage.manifest_tracked
        ? fmt(coverage.modules_measured) + " of " + fmt(coverage.modules_total) + " measured · " + fmt(coverage.modules_not_applicable) + " non-runtime · " + fmt(coverage.modules_untracked) + " untracked"
        : "no measured manifest committed",
      tone: coverage.status
    }));

    $("snapshot-note").textContent =
      "Commit " + commit.short_sha + " on " + commit.ref + " · " + formatDateTime(commit.date);
  }

  function renderOverall(data) {
    var overall = data.overall;
    var panel = $("overall-panel");
    panel.classList.remove("is-untracked", "is-partial", "is-complete");
    panel.classList.add("is-" + overall.status);
    $("overall-heading").textContent = overall.recompiled_label;
    $("overall-status").textContent = overall.label;
    $("overall-detail").textContent = overall.detail;
    $("overall-note").textContent = overall.note;
    var bar = $("overall-bar");
    var fill = $("overall-fill");
    var untracked = overall.status === "untracked" || overall.percent === null || overall.percent === undefined;
    bar.classList.toggle("is-untracked", untracked);
    if (untracked) {
      fill.style.width = "0%";
    } else {
      var pct = Math.max(0, Math.min(100, Number(overall.percent)));
      fill.style.width = pct.toFixed(2) + "%";
    }
    bar.setAttribute("aria-label", "Overall coverage: " + overall.headline + " — " + overall.detail);
  }

  function renderRecompilation(data) {
    var recompilation = data.recompilation;
    var target = recompilation.target;
    var stats = recompilation.stats;
    var provenance = recompilation.provenance;
    var list = $("recompilation-stats");
    clear(list);
    var items = [
      ["Target", target.region + " Xbox \u00b7 Title ID " + target.title_id + " (same code serves the accepted USA dump in v0.4.0/v0.4.1; USA 720p movie selection and the EUR HD movie redirect are host-side changes with no new recompiled code, and the v0.4.1 Linux Wine/Proton launch layer runs the same Windows host without adding recompiled code)", false],
      ["EUR XBE SHA-1 (USA shares every section)", target.xbe_sha1, true],
      ["Entry", target.entry, false],
      ["Kernel thunk", target.kernel_thunk, false],
      ["Mapped functions", fmt(stats.mapped_functions), false],
      ["Partitions", fmt(stats.partitions), false],
      ["SEH functions", fmt(stats.seh_functions), false],
      ["EH continuations", fmt(stats.eh_continuations), false],
      ["Unimplemented-instruction trap sites", fmt(stats.unimplemented_instruction_traps), false],
      ["Traps in .text", fmt(stats.traps_in_text), false],
      ["Traps in library sections", fmt(stats.traps_in_library_sections), false]
    ];
    items.forEach(function (item) {
      var wrap = el("div", "recompilation-stat" + (item[2] ? " is-wide" : ""));
      wrap.appendChild(el("dt", null, item[0]));
      wrap.appendChild(el("dd", null, item[1]));
      list.appendChild(wrap);
    });
    var sources = Array.isArray(provenance.sources) ? provenance.sources.join(", ") : "";
    $("recompilation-note").textContent =
      provenance.notes + (sources ? " Sources: " + sources + "." : "");
  }

  function renderRules(data) {
    $("stub-rule").textContent = data.rules.stub_noop_rule;
    $("coverage-rule").textContent = data.rules.coverage_rule || "";
  }

  function renderLegend(data) {
    var legend = $("treemap-legend");
    clear(legend);
    var counts = { untracked: 0, not_applicable: 0, partial: 0, complete: 0 };
    data.tracked.modules.forEach(function (mod) {
      if (counts[mod.coverage_status] !== undefined) counts[mod.coverage_status] += 1;
    });
    var entries = [
      ["partial", "partial (measured)"],
      ["complete", "complete (measured)"],
      ["untracked", "untracked (not measured)"],
      ["not_applicable", "not applicable (non-runtime)"]
    ];
    entries.forEach(function (entry) {
      var status = entry[0];
      var item = el("span", "legend-item");
      item.appendChild(el("span", "swatch swatch-" + status.replace(/_/g, "-")));
      item.appendChild(el("span", null, entry[1] + " — " + counts[status] + (counts[status] === 1 ? " module" : " modules")));
      legend.appendChild(item);
    });
  }

  function worst(row, area, side) {
    var max = 0;
    var min = Infinity;
    for (var i = 0; i < row.length; i += 1) {
      if (row[i].area > max) max = row[i].area;
      if (row[i].area < min) min = row[i].area;
    }
    if (area <= 0 || side <= 0 || min === Infinity || min <= 0) return Infinity;
    return Math.max((side * side * max) / (area * area), (area * area) / (side * side * min));
  }

  function squarify(items, x, y, width, height) {
    var total = items.reduce(function (sum, item) { return sum + item.value; }, 0);
    if (total <= 0 || width <= 0 || height <= 0) return [];
    var scale = (width * height) / total;
    var remaining = items
      .map(function (item) {
        return { id: item.id, label: item.label, module: item.module, value: item.value, area: item.value * scale };
      })
      .filter(function (item) { return item.area > 0; });
    var rects = [];
    var rx = x;
    var ry = y;
    var rw = width;
    var rh = height;

    while (remaining.length > 0) {
      var side = Math.min(rw, rh);
      var row = [remaining[0]];
      var rowArea = remaining[0].area;
      var best = worst(row, rowArea, side);
      var index = 1;
      while (index < remaining.length) {
        var candidate = row.concat([remaining[index]]);
        var candidateArea = rowArea + remaining[index].area;
        var candidateWorst = worst(candidate, candidateArea, side);
        if (candidateWorst > best) break;
        row = candidate;
        rowArea = candidateArea;
        best = candidateWorst;
        index += 1;
      }

      if (rw >= rh) {
        var colW = rh > 0 ? rowArea / rh : 0;
        var cy = ry;
        row.forEach(function (item) {
          var itemH = colW > 0 ? item.area / colW : 0;
          rects.push({ id: item.id, label: item.label, module: item.module, value: item.value, x: rx, y: cy, w: colW, h: itemH });
          cy += itemH;
        });
        rx += colW;
        rw -= colW;
      } else {
        var rowH = rw > 0 ? rowArea / rw : 0;
        var cx = rx;
        row.forEach(function (item) {
          var itemW = rowH > 0 ? item.area / rowH : 0;
          rects.push({ id: item.id, label: item.label, module: item.module, value: item.value, x: cx, y: ry, w: itemW, h: rowH });
          cx += itemW;
        });
        ry += rowH;
        rh -= rowH;
      }
      remaining = remaining.slice(row.length);
    }
    return rects;
  }

  function fitText(text, maxWidth, charWidth) {
    var maxChars = Math.floor(maxWidth / charWidth);
    if (maxChars < 4) return "";
    if (text.length <= maxChars) return text;
    return text.slice(0, Math.max(1, maxChars - 1)).trimEnd() + "…";
  }

  function round(value) {
    return Math.round(value * 100) / 100;
  }

  function renderTreemap() {
    if (!state.data) return;
    var container = $("treemap");
    var width = Math.max(280, Math.floor(container.clientWidth || 900));
    var height = width < 560 ? 440 : Math.max(360, Math.min(600, Math.round(width * 0.54)));
    var metric = state.metric;
    var modules = state.data.tracked.modules.slice();
    var items = modules
      .map(function (mod) {
        return { id: mod.id, label: mod.label, value: Number(mod[metric]) || 0, module: mod };
      })
      .filter(function (item) { return item.value > 0; })
      .sort(function (a, b) {
        return b.value - a.value || a.label.localeCompare(b.label);
      });

    var rects = squarify(items, 0, 0, width, height);
    var svg = svgEl("svg", {
      viewBox: "0 0 " + width + " " + height,
      width: width,
      height: height,
      role: "img",
      "aria-label": "Treemap of " + items.length + " tracked modules sized by " + (metric === "line_count" ? "tracked lines" : "tracked files")
    });

    var defs = svgEl("defs");
    var pattern = svgEl("pattern", {
      id: "tm-hatch",
      patternUnits: "userSpaceOnUse",
      width: 8,
      height: 8,
      patternTransform: "rotate(45)"
    });
    pattern.appendChild(svgEl("rect", { width: 8, height: 8, fill: "#e3e7ec" }));
    pattern.appendChild(svgEl("line", { x1: 0, y1: 0, x2: 0, y2: 8, stroke: "rgba(27,36,48,0.14)", "stroke-width": 2 }));
    defs.appendChild(pattern);
    svg.appendChild(defs);

    var fills = {
      untracked: "url(#tm-hatch)",
      not_applicable: "#e9e4d8",
      partial: "#f8e2bd",
      complete: "#d3ecdf"
    };

    rects.forEach(function (rect) {
      var pad = 1.5;
      var x = rect.x + pad;
      var y = rect.y + pad;
      var w = Math.max(0, rect.w - pad * 2);
      var h = Math.max(0, rect.h - pad * 2);
      if (w < 2 || h < 2) return;
      var mod = rect.module;
      var status = mod.coverage_status;
      var group = svgEl("g", {
        class: "tm-cell" + (state.selectedId === rect.id ? " is-selected" : ""),
        "data-id": rect.id,
        tabindex: "0",
        role: "button",
        "aria-label": rect.label + ": " + fmt(mod[metric]) + " " + (metric === "line_count" ? "lines" : "files") + ", coverage " + status
      });
      var title = svgEl("title");
      title.textContent = rect.label + "\n" + fmt(mod.line_count) + " lines · " + fmt(mod.file_count) + " files\ncoverage: " + status +
        ((status === "untracked" || status === "not_applicable") ? "\n" + mod.scope_note : "");
      group.appendChild(title);
      group.appendChild(svgEl("rect", {
        class: "tm-box",
        x: round(x),
        y: round(y),
        width: round(w),
        height: round(h),
        rx: 4,
        fill: fills[status] || fills.untracked
      }));

      var textX = x + 8;
      var maxTextW = w - 16;
      if (maxTextW > 24 && h > 20) {
        var labelText = fitText(rect.label, maxTextW, 7.4);
        if (labelText) {
          var labelNode = svgEl("text", { class: "tm-label", x: round(textX), y: round(y + 19) });
          labelNode.textContent = labelText;
          group.appendChild(labelNode);
        }
        if (h >= 38) {
          var metaText = metric === "line_count"
            ? fmt(mod.line_count) + " lines · " + fmt(mod.file_count) + " files"
            : fmt(mod.file_count) + " files · " + fmt(mod.line_count) + " lines";
          var metaFit = fitText(metaText, maxTextW, 6.7);
          if (metaFit) {
            var metaNode = svgEl("text", { class: "tm-meta", x: round(textX), y: round(y + 35) });
            metaNode.textContent = metaFit;
            group.appendChild(metaNode);
          }
        }
        if (h >= 54) {
          var statusFit = fitText("coverage: " + status, maxTextW, 6.2);
          if (statusFit) {
            var statusNode = svgEl("text", { class: "tm-status", x: round(textX), y: round(y + 50) });
            statusNode.textContent = statusFit;
            group.appendChild(statusNode);
          }
        }
      }

      group.addEventListener("click", function () { selectModule(rect.id, false); });
      group.addEventListener("keydown", function (event) {
        if (event.key === "Enter" || event.key === " ") {
          event.preventDefault();
          selectModule(rect.id, false);
        }
      });
      svg.appendChild(group);
    });

    clear(container);
    container.appendChild(svg);
    state.treemapWidth = width;
  }

  function renderDetail() {
    var detail = $("module-detail");
    clear(detail);
    var mod = null;
    if (state.data && state.selectedId) {
      mod = state.data.tracked.modules.filter(function (item) { return item.id === state.selectedId; })[0] || null;
    }
    if (!mod) {
      detail.hidden = true;
      return;
    }
    detail.hidden = false;

    var head = el("div", "detail-head");
    head.appendChild(el("h3", null, mod.label));
    var close = el("button", "detail-close", "Clear selection");
    close.type = "button";
    close.addEventListener("click", function () {
      state.selectedId = null;
      renderTreemap();
      renderGrid();
      renderDetail();
    });
    head.appendChild(close);
    detail.appendChild(head);
    detail.appendChild(el("p", "detail-desc", mod.description));

    var stats = el("p", "detail-stats");
    function addStat(label, value) {
      var span = el("span");
      span.appendChild(document.createTextNode(label + " "));
      span.appendChild(el("strong", null, value));
      stats.appendChild(span);
    }
    var totalLines = state.data.tracked.line_count || 0;
    var share = totalLines > 0 ? ((mod.line_count / totalLines) * 100).toFixed(1) + "%" : "n/a";
    addStat("Files:", fmt(mod.file_count));
    addStat("Text / binary:", fmt(mod.text_file_count) + " / " + fmt(mod.binary_file_count));
    addStat("Lines:", fmt(mod.line_count));
    addStat("Share of tracked lines:", share);
    addStat("Scope:", mod.coverage_scope);
    addStat("Coverage:", mod.coverage_status);
    if (mod.coverage) {
      addStat("Measured:", fmt(mod.coverage.covered_lines) + " / " + fmt(mod.coverage.total_lines) + " lines (" + mod.coverage.percent + "%)");
      addStat("Method:", mod.coverage.method);
      addStat("Verified at:", String(mod.coverage.verified_at).slice(0, 7));
    }
    detail.appendChild(stats);
    detail.appendChild(el("p", "detail-note", mod.scope_note));
  }

  function renderGrid() {
    if (!state.data) return;
    var grid = $("module-grid");
    clear(grid);
    var totalLines = state.data.tracked.line_count || 0;
    state.data.tracked.modules.forEach(function (mod) {
      var selected = state.selectedId === mod.id;
      var card = el("button", "module-card" + (selected ? " is-selected" : ""));
      card.type = "button";
      card.setAttribute("aria-pressed", selected ? "true" : "false");

      var top = el("span", "card-top");
      top.appendChild(el("span", "module-name", mod.label));
      top.appendChild(statusBadge(mod.coverage_status));
      card.appendChild(top);
      card.appendChild(el("span", "module-desc", mod.description));
      if (mod.coverage_status === "untracked" || mod.coverage_status === "not_applicable") {
        card.appendChild(el("span", "module-scope-note", mod.scope_note));
      }

      var stats = el("span", "module-stats");
      stats.appendChild(el("span", null, fmt(mod.file_count) + " files"));
      stats.appendChild(el("span", null, fmt(mod.line_count) + " lines"));
      if (mod.binary_file_count > 0) {
        stats.appendChild(el("span", null, fmt(mod.binary_file_count) + " binary"));
      }
      card.appendChild(stats);

      var sharePct = totalLines > 0 ? (mod.line_count / totalLines) * 100 : 0;
      var share = el("span", "module-share");
      share.appendChild(el("span", null, sharePct.toFixed(1) + "% of tracked lines · coverage: " + mod.coverage_status));
      var track = el("span", "share-track");
      var fill = el("span", "share-fill");
      fill.style.width = Math.max(0, Math.min(100, sharePct)).toFixed(2) + "%";
      track.appendChild(fill);
      share.appendChild(track);
      card.appendChild(share);

      card.addEventListener("click", function () { selectModule(mod.id, true); });
      grid.appendChild(card);
    });
  }

  function renderMilestones() {
    var list = $("milestones");
    clear(list);
    state.data.milestones.forEach(function (ms) {
      var li = el("li", "milestone status-" + ms.status);
      var badgeTone = ms.status === "released" ? "complete" : ms.status === "in_progress" ? "partial" : "untracked";
      li.appendChild(el("span", "milestone-pill badge badge-" + badgeTone, ms.status.replace("_", " ")));

      var body = el("div", "milestone-body");
      var main = el("div", "milestone-main");
      main.appendChild(el("span", "milestone-label", ms.label));
      if (ms.date) main.appendChild(el("span", "milestone-date", formatDate(ms.date)));
      main.appendChild(externalLink("milestone-source", ms.source, ms.url));
      body.appendChild(main);
      body.appendChild(el("p", "milestone-note", ms.note));
      li.appendChild(body);
      list.appendChild(li);
    });
  }

  function renderNotes() {
    var data = state.data;
    var list = $("data-notes");
    clear(list);
    var tracked = data.tracked;
    var coverage = data.coverage;
    var notes = [
      "Commit " + data.commit.short_sha + " on " + data.commit.ref + "; tracked counts come from git ls-files at the checked-out commit.",
      "Tracked files: " + fmt(tracked.file_count) + " (" + fmt(tracked.text_file_count) + " text, " + fmt(tracked.binary_file_count) + " binary); " + fmt(tracked.line_count) + " lines counted from text files only.",
      coverage.manifest_tracked
        ? "Coverage manifest " + coverage.manifest_path + " is tracked; " + fmt(coverage.modules_measured) + " of " + fmt(coverage.modules_total) + " modules have measured LLVM line entries (" + fmt(coverage.modules_not_applicable) + " non-runtime groups not applicable, " + fmt(coverage.modules_untracked) + " untracked)."
        : "No coverage manifest is tracked at " + coverage.manifest_path + "; every module is reported as untracked or not applicable.",
      "Overall coverage: " + data.overall.headline + ". " + data.overall.detail + ". " + data.overall.note,
      "Recompilation snapshot: " + data.recompilation.headline + ". " + data.recompilation.not_coverage,
      "v0.4.1 (Linux via Wine/Proton launch layer): the experimental linux/run-warriors.sh wrapper runs the same Windows host on Linux through umu-launcher, Steam Proton or plain Wine with vkd3d-proton and DXVK dxgi (not a native Linux build; native d3dcompiler_47 is a one-time Protontricks/winetricks/--d3dcompiler47 step). Verified in clean Ubuntu 24.04 software-Vulkan containers (Wine 11, Mesa lavapipe): mock tests 245/0, EUR and USA first-run builds, HD movies, F5/F6, FSR/look, DDS dumps, PNG replacement pack, clean exits; Windows host code and behavior are unchanged from v0.4.0. Real GPU, Proton/umu, Steam Deck and audio-by-ear checks remain open.",
      "v0.4.0 (EUR + USA in one executable): the host executable runs both retail dumps with region profiles, USA 720p _hd movie selection on 3:2-or-wider output, and an optional read-only EUR HD movie redirect from your own local USA dump or movie folder (settings movie_hd / movie_hd_source; quad refit; snapshot format 3). Build, unit and regression tests pass, and the EUR+USA, HD movie and region paths were independently live-verified (GO, no blockers or majors). LLVM line coverage was later re-measured on v0.4.1 code at commit 6a73d19: 28,689 / 31,698 executable lines (90.5%) across 11 of 15 tracked module groups, all partial, now including these lines; the older 70.1% baseline at 5232b2c is superseded.",
      data.releases.source === "github-api"
        ? "Release metadata was read from the GitHub Releases API; git tags remain the source for released tags."
        : "GitHub release metadata is untracked for this snapshot (optional lookup unavailable or offline); released tags still come from git.",
      "No untracked files, build output, disc images, XBE files, extracted game data, or compiled binaries are read by the generator or counted here."
    ];
    notes.forEach(function (text) {
      list.appendChild(el("li", null, text));
    });
    var ruleItem = el("li");
    ruleItem.appendChild(document.createTextNode("Stub / no-op rule: unimplemented or partial modules are never counted as complete. See "));
    ruleItem.appendChild(externalLink(null, "CONTRIBUTING.md", safeUrl(data.project.repo_url) + "/blob/main/CONTRIBUTING.md"));
    ruleItem.appendChild(document.createTextNode("."));
    list.appendChild(ruleItem);
  }

  function renderFooter() {
    var data = state.data;
    var footer = $("footer-source");
    clear(footer);
    footer.appendChild(document.createTextNode("Data from commit "));
    footer.appendChild(externalLink(null, data.commit.short_sha, data.commit.commit_url));
    footer.appendChild(document.createTextNode(" on " + data.commit.ref + " · "));
    footer.appendChild(externalLink(null, data.project.repo, data.project.repo_url));
    footer.appendChild(document.createTextNode(" · "));
    footer.appendChild(externalLink(null, data.project.pages_url, data.project.pages_url));
  }

  function selectModule(id, fromGrid) {
    state.selectedId = state.selectedId === id ? null : id;
    renderTreemap();
    renderGrid();
    renderDetail();
    if (state.selectedId && fromGrid) {
      $("module-detail").scrollIntoView({ behavior: "smooth", block: "nearest" });
    }
  }

  function renderAll() {
    var data = state.data;
    renderHeaderLinks(data);
    renderStatusCards(data);
    renderOverall(data);
    renderRecompilation(data);
    renderRules(data);
    renderLegend(data);
    renderTreemap();
    renderDetail();
    renderGrid();
    renderMilestones();
    renderNotes();
    renderFooter();
  }

  function bindControls() {
    var select = $("metric-select");
    select.addEventListener("change", function () {
      state.metric = select.value === "file_count" ? "file_count" : "line_count";
      renderTreemap();
    });

    if ("ResizeObserver" in window) {
      var raf = 0;
      var observer = new ResizeObserver(function () {
        if (!state.data) return;
        var width = Math.floor($("treemap").clientWidth || 0);
        if (width === state.treemapWidth) return;
        cancelAnimationFrame(raf);
        raf = requestAnimationFrame(renderTreemap);
      });
      observer.observe($("treemap"));
    }
  }

  function showLoadError(error) {
    $("loading").hidden = true;
    var panel = $("load-error");
    panel.hidden = false;
    var message = error && error.message ? error.message : String(error);
    if (window.location.protocol === "file:") {
      message += " The page is open from file://; browsers block local fetch requests. Serve docs/dashboard over HTTP instead.";
    }
    $("load-error-message").textContent = "Could not load " + DATA_URL + ": " + message;
  }

  function load() {
    fetch(DATA_URL, { cache: "no-store" })
      .then(function (response) {
        if (!response.ok) throw new Error("HTTP " + response.status + " for " + DATA_URL);
        return response.json();
      })
      .then(function (data) {
        validateShape(data);
        state.data = data;
        $("content").hidden = false;
        $("loading").hidden = true;
        renderAll();
      })
      .catch(showLoadError);
  }

  bindControls();
  load();
})();
