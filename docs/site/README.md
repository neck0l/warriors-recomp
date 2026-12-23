# docs/site/ — The Warriors Recomp site & progress tracker (GitHub Pages root)

Static, self-contained landing page and weighted progress tracker for **The Warriors Recomp**
(original Xbox, EUR + USA, Title ID `5454009B`). No build step, no external fonts, no CDNs,
no analytics, no cookies, no trackers. Every asset loads from this folder.

The site is published at <https://nekiklokan.github.io/warriors-recomp/>; the existing
coverage dashboard is published alongside it at
<https://nekiklokan.github.io/warriors-recomp/coverage/> (staged from `docs/dashboard/`).

## Theme

1979 New York / Coney Island after dark: asphalt, boardwalk planks, subway tile and
weathered poster paper; sodium-amber streetlamp glow, gang red, electric teal and Wonder
Wheel neon; system display/serif/mono/handwriting font stacks only. All decorative art
(Wonder Wheel, Parachute Jump, boardwalk railing, subway tiles, spray can, icons, favicon)
is original inline CSS/SVG — no copyrighted game logos or characters, no generated art.

## Files

| Path | What it is |
|---|---|
| `index.html` | Single-page site: hero, What is this?, The Plan, The Tracker, Screenshots, Download, Links, footer. Contains a baked-in fallback snapshot of the tracker. |
| `site.css` | All styling, responsive layout (360 px → 1440 px+), textures and motion rules. |
| `site.js` | Fetches `data/tracker.json` and re-renders every tracker block; handles copy buttons, the screenshot lightbox and nav scroll-spy. Falls back to the inline snapshot when `fetch` fails (e.g. `file://`). UI code is dependency-free; it also exports its renderers for Node. |
| `data/tracker.json` | **Single source of truth** for tracker numbers, labels, workstreams, milestones, evidence rows, releases, limits, checksums and hero facts. |
| `assets/favicon.svg` | Original Wonder Wheel favicon (SVG). |
| `tools/sync_fallback.mjs` | Refreshes the inline fallback blocks in `index.html` from `data/tracker.json` using the renderers in `site.js`; validates the data first. |
| `media/*.webp` | Six real captures (1280×720 WebP, ~300 KB total). Three from the v0.4.1 verification runs, three earlier maintainer `docs/media` captures. Do not replace with mockups. |

## Preview locally

```powershell
# Option A: static server (live tracker.json fetch, 127.0.0.1 is a secure context for copy buttons)
python -m http.server 8771 --bind 127.0.0.1 --directory docs/site
# open http://127.0.0.1:8771/

# Option B: open docs/site/index.html directly (file://)
# The page shows the inline fallback snapshot and a "Built-in snapshot (inline fallback)" pill.
```

To preview the full GitHub Pages layout locally (site at `/`, coverage dashboard at `/coverage/`),
stage a `_site` folder the same way `.github/workflows/pages.yml` does:

```powershell
# stage _site = docs/site/* at root + docs/dashboard/ under coverage/
# then: python -m http.server 8780 --bind 127.0.0.1 --directory _site
# open http://127.0.0.1:8780/ and http://127.0.0.1:8780/coverage/
```

The `Coverage dashboard` links on the site are relative (`coverage/`), so they resolve on
GitHub Pages and in the staged preview. In the bare `docs/site` preview they point to a
`coverage/` folder that only exists after staging.

## Updating the tracker

Edit `docs/site/data/tracker.json`:

- `overall.percent` — headline tracker percentage (currently `76`). Keep it equal to the
  weighted result of `tracks[]` (weights sum to 100). Verified workstreams count their full
  weight; untested workstreams count 0% until a verification run covers them. If
  `overall.percent` disagrees with the weighted result, the page shows the computed value
  and a warning note.
- `tracks[]` — the 10 weighted workstreams (`weight`, `value`, `state`: `verified` / `untested`).
- `stats[]` — the six snapshot cards.
- `hero_facts[]` — the four numbers in the hero strip.
- `recomp_snapshot[]` + `recomp_note` — codegen counts (not coverage).
- `milestones[]` — checklist items (`state: "verified" | "untested"` + evidence `note`).
  Rendered twice: as tick boxes in **The Plan** and as rows in the **Milestone ledger**.
- `evidence[]` — rows in the **Test evidence** table (`status`: `verified` / `host` / `archive` / `baseline`).
- `releases[]` — release ledger (newest first in the page, newest last in the file).
- `limits[]` — known limits / open bugs callout cards.
- `checksums[]` — rows in the Download checksum table (`copy: false` hides the Copy button).
- `meta` — snapshot date, version/stage and source notes shown next to the data pill.

After editing `tracker.json`, the live site (over HTTP / GitHub Pages) picks the changes up
on reload. Refresh the `file://` fallback baked into `index.html` before committing:

```powershell
node docs/site/tools/sync_fallback.mjs
node --check docs/site/site.js
node --check docs/site/tools/sync_fallback.mjs
```

The sync helper validates the tracker (required lists, weights sum to 100, numeric
`overall.percent`) and fails if any `<!-- fallback:<name>:start/end -->` marker is missing.

## Notes

- External links point at `github.com/nekiklokan/warriors-recomp` (repo, releases, release
  assets, docs) and `nekiklokan.github.io/warriors-recomp/coverage/` via the relative
  `coverage/` link. If a release asset filename changes, update the Download section in
  `index.html` and the matching rows in `data/tracker.json`.
- Only `.webp` and `.svg` images live here; new media is optimized WebP and total page media
  stays around 300 KB. No PNGs are added to `docs/site/`.
- Three captures come from the v0.4.1 archive verification runs (EUR tutorial, USA overlay,
  EUR quick-save toast); three come from the earlier `docs/media/` maintainer captures and
  are labelled as such in their captions. Game captures remain the property of their
  respective rights holders; the project is an unofficial fan project.
- No external requests are made by the page: no fonts, CDNs, analytics, cookies or trackers.
- The root CSS and JS are named `site.css` and `site.js`, not `styles.css`/`app.js`: the old coverage dashboard previously served `/styles.css` and `/app.js` from the same root, so returning visitors could combine the new HTML with stale cached copies of those files (unstyled page). If the stylesheet or script is ever served from a previously used URL again, rename it or add a content hash instead of reusing the path.
  The only network request on load is `data/tracker.json` from the same origin.
- The tracker percentage (workstreams) is deliberately separate from the LLVM line-coverage
  baseline (`90.5%` on v0.4.1 code at commit `6a73d19`: 28,689 / 31,698 executable lines,
  11 of 15 module groups, all partial; 3 non-runtime groups not applicable, `sdk-harness`
  untracked; not 100% coverage or a completion score); see the methodology cards
  in the Tracker section and `docs/dashboard/README.md`.
