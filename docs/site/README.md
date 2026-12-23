# docs/site

Static landing page and weighted progress tracker for The Warriors Recomp, published at <https://nekiklokan.github.io/warriors-recomp/>; the coverage dashboard (`docs/dashboard/`) is published alongside it at <https://nekiklokan.github.io/warriors-recomp/coverage/>. No build step, external fonts, CDNs, analytics, cookies or trackers; every asset loads from this folder.

## Files

| Path | What it is |
|---|---|
| `index.html` | Single-page site: hero, overview, plan, tracker, screenshots, download, links, footer. Contains the inline fallback snapshot of the tracker. |
| `site.css`, `site.js` | Styling and layout; fetches `data/tracker.json` and renders every tracker block, copy buttons, the screenshot lightbox and nav scroll-spy. Falls back to the inline snapshot when `fetch` fails (for example `file://`). Exports its renderers for Node. |
| `data/tracker.json` | Single source for tracker numbers, labels, workstreams, milestones, evidence rows, releases, limits, checksums and hero facts. |
| `assets/favicon.svg` | Wonder Wheel favicon. |
| `tools/sync_fallback.mjs` | Refreshes the inline fallback blocks in `index.html` from `data/tracker.json` using the `site.js` renderers; validates the data first. |
| `media/*.webp` | Six real captures (1280×720 WebP, about 300 KB total): three from the v0.4.1 archive verification runs, three from earlier `docs/media/` captures. |

The root stylesheet and script are named `site.css` and `site.js` (not `styles.css`/`app.js`) so returning visitors do not pair the new HTML with stale cached coverage-dashboard assets from the old root URLs. If an asset is ever served from a reused URL again, rename it or add a content hash. The only network request on load is `data/tracker.json` from the same origin.

## Preview locally

```sh
# static server (live tracker.json fetch; 127.0.0.1 is a secure context for copy buttons)
python -m http.server 8771 --bind 127.0.0.1 --directory docs/site
# open http://127.0.0.1:8771/
# or open docs/site/index.html directly (file://): the page shows the inline fallback snapshot

# full Pages layout: copy docs/site/. to _site/ and docs/dashboard/. to _site/coverage/,
# then: python -m http.server 8780 --bind 127.0.0.1 --directory _site
# open http://127.0.0.1:8780/ and http://127.0.0.1:8780/coverage/
```

The `Coverage dashboard` links are relative (`coverage/`), so they resolve on GitHub Pages and in the staged preview; in the bare `docs/site` preview that folder only exists after staging.

## Updating the tracker

Edit `docs/site/data/tracker.json`: `overall.percent` (currently 76; must equal the weighted result of `tracks[]`, weights sum to 100), `tracks[]` (10 workstreams with `weight`, `value`, `state`), `stats[]`, `hero_facts[]`, `recomp_snapshot[]` + `recomp_note`, `milestones[]`, `evidence[]`, `releases[]`, `limits[]`, `checksums[]` and `meta`. Verified workstreams count their full weight; untested ones count 0% until a verification run covers them. If `overall.percent` disagrees with the weights, the page shows the computed value and a warning.

After editing `tracker.json`, refresh the inline fallback and check the scripts before committing:

```sh
node docs/site/tools/sync_fallback.mjs
node --check docs/site/site.js
node --check docs/site/tools/sync_fallback.mjs
```

`sync_fallback.mjs` validates the tracker (required lists, weights sum to 100, numeric `overall.percent`) and fails if a `<!-- fallback:<name>:start/end -->` marker is missing. Do not hand-edit the fallback blocks in `index.html`.

External links point at `github.com/nekiklokan/warriors-recomp`; if a release asset filename changes, update the Download section in `index.html` and the matching rows in `tracker.json`. Only `.webp` and `.svg` images live here. Game captures remain the property of their rights holders; the project is an unofficial fan project. The weighted tracker (76%) is separate from the LLVM line-coverage baseline (90.5% on v0.4.1 code at `6a73d19`: 28,689 / 31,698 lines, 11 of 15 module groups, all partial); see [docs/dashboard/README.md](../dashboard/README.md).
