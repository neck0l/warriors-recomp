# Coverage dashboard

Static progress view for *The Warriors Recomp*, published with GitHub Pages at
<https://nekiklokan.github.io/warriors-recomp/coverage/>. The dashboard lives
under `/coverage/` of the site root (<https://nekiklokan.github.io/warriors-recomp/>),
which is the project's landing page and weighted progress tracker (`docs/site/`).

The page reads `data/coverage.json` and the overall progress bar shown in the
README is `data/overall-progress.svg`. Both are generated at deploy time from
the checked-out commit by `scripts/generate_coverage_dashboard.py`. The
generator reads only tracked repository metadata:

- `git ls-files` paths and tracked file contents for per-module file and line
  counts (binary files are counted as files, not lines);
- commit SHA/date/ref and git tags;
- `ROADMAP.md` for in-progress and not-complete milestones;
- the required verified recompilation snapshot at
  `docs/recompilation-manifest.json` (missing, malformed, mismatched, or
  forbidden fields fail validation);
- the committed coverage manifest at `docs/coverage-manifest.json` (optional
  for the generator; currently tracked);
- an optional GitHub Releases API lookup (skipped or marked `untracked` when no
  token is available or the request fails).

It never reads untracked files, `out/`, disc images, XBE files, extracted game
data, `Warriors.dll`, or other build artifacts. The workflow validates the
generated JSON, then stages a `_site` Pages artifact: `docs/site/` at the root
and this dashboard (`docs/dashboard/`) under `_site/coverage/`. Dashboard assets
use relative paths (`./styles.css`, `./app.js`, `./data/coverage.json`), and the
generated `project.pages_url` points at
`https://nekiklokan.github.io/warriors-recomp/coverage/`.

## Local preview

From the repository root:

```sh
python scripts/generate_coverage_dashboard.py --out docs/dashboard/data/coverage.json --svg docs/dashboard/data/overall-progress.svg
python scripts/generate_coverage_dashboard.py --validate docs/dashboard/data/coverage.json --svg docs/dashboard/data/overall-progress.svg
python -m http.server 8000 --directory docs/dashboard
```

Open <http://localhost:8000/>. Opening `index.html` directly from disk may fail
because browsers block `file://` fetches; the page shows the local preview
commands when data cannot be loaded.

To preview the full GitHub Pages layout (site at `/`, this dashboard at
`/coverage/`), stage `_site` the same way `.github/workflows/pages.yml` does —
copy `docs/site/.` to `_site/` and `docs/dashboard/.` to `_site/coverage/` —
then serve `_site` on port 8000 and open <http://localhost:8000/> and
<http://localhost:8000/coverage/>. The header's "Site & tracker" link (`../`)
returns to the landing page.

## Coverage status

`docs/coverage-manifest.json` is tracked with real measured entries for **11 of
the 15** tracked module groups at commit
`6a73d19` (**v0.4.1 code**; C++ identical to the v0.4.1 release; 90.5% of measured
lines). This is a fresh measurement on v0.4.1 code (it replaces the older v0.3.0
baseline at `5232b2c`, 70.1% over 11 groups) and includes the v0.4.x lines:
`sdk/runtime/app/region.cpp` 60/60 (100%), `sdk/runtime/kernel/movie_hd.cpp`
508/531 (95.7%) and `sdk/runtime/gpu/texturepack.h` 451/460 (98.0%), plus the
Phase 2 texture-pipeline changes and the single-executable EUR+USA dump support /
HD movie work released in v0.4.0. All 11 measured modules are `partial`; none is
`complete`. v0.4.1 adds no C++ runtime/tool source files (the experimental Linux
Wine/Proton launch wrapper, docs, mock tests and CI workflow only), so the
measured v0.4.1-code totals cover C++ identical to the v0.4.1 release:

| Module id | Covered / total mapped executable lines | Percent |
| --- | ---: | ---: |
| `recompiler` | 2,570 / 2,588 | 99.3% |
| `runtime-cpu` | 533 / 605 | 88.1% |
| `runtime-kernel` | 6,633 / 7,244 | 91.6% |
| `runtime-gpu` | 6,211 / 7,531 | 82.5% |
| `runtime-xdk` | 5,285 / 5,623 | 94.0% |
| `runtime-audio` | 327 / 353 | 92.6% |
| `runtime-state` | 2,520 / 2,745 | 91.8% |
| `app-input` | 2,090 / 2,326 | 89.9% |
| `game-hooks` | 1,093 / 1,227 | 89.1% |
| `pc-layer` | 333 / 358 | 93.0% |
| `tools-symbols` | 1,094 / 1,098 | 99.6% |
| **Measured overall** | **28,689 / 31,698** | **90.5%** |

The counts come from fresh LLVM source-based line coverage (clang 22.1.0-rc3
`-fprofile-instr-generate -fcoverage-mapping`, `llvm-cov` 22.1.8 LCOV) on clean
v0.4.1 source at commit `6a73d19`. The instrumented **live host** compiles and
links all 57 tracked runtime/game `.cpp` files (56 mapped; `src/game/hooks.cpp`
is comment-only) plus mapped headers (77 mapped runtime/game files: 56 `.cpp` +
21 headers; 8 `recompiler` files, 1 `tools-symbols` file) and provides each
file's canonical mapped executable line set. It was exercised in **71 real live
Windows sessions** (EUR + USA, real GPU): baseline tutorial smoke;
first-run local DLL builds (compile UI, cache restore, compiler delete, blocker);
FSR EASU+RCAS/box/vivid/filmic/off plus `render_percent` and window
resizes/fullscreen; texture pack/dump/manifest/hot reload; USA 720p `_hd` and
EUR HD redirects (wide/4:3/folder/missing source); input/menu/tutorial/arena
fuzz; and splash/error/region argument cases. Bink host override lines in
`xdk/bink.cpp` stayed 0/36 because the config maps `Bink*` symbols to 0 even
though movies play; 2 live sessions are logged `ok=false` only due to harness
assertion-label bugs but are valid clean runs whose profiles are included; one
scripted `story_new_profile` run stopped at name-entry (`ok=false`) but is a
valid profile. Instrumented unit/integration harnesses add M0 172/0, M1 597/0,
M3 2,328/0, M4 3,282/0, audio 1,020/0, PRESENT_HELPERS 96/0, SETTINGS_TEST
180/0, REGION_TEST 78/0, MOVIE_HD_TEST 245/0, TEXTUREPACK 3,118/0, TEXTUREDUMPER
155/0 and runtime relist 29/0, plus extra temp white-box harnesses: `x86_ops`
68/0, `texture.cpp` 2,472/0, `vertex.cpp` 279/0, `pc_prompts.cpp` 754/0,
kernel-extra 918/0 (RTL, time/status/semaphore/timer/file/snapshot export paths),
XNet-extra 411/0 ×2 runs (all Winsock/XNet exports with real loopback traffic)
and D3D8/DirectSound extra 1,595/0 (575 new assertions plus the original 1,020).
`xbe_recomp` and `xbe_symbols` were compiled with the same coverage flags and
exercised by a baseline run plus the 55-case extra tools suite, including a full
EUR codegen parity run for `xbe_recomp` (27,262 functions, 1,160,290
instructions, 135/135 generated files byte-identical to the v0.4.0 tree) and a
baseline symbols run for `xbe_symbols` (179/243 functions, 10/12 data; Python
helpers and example TOML excluded). Line hits are unioned across all measured
binaries on each file's canonical executable line set (runtime/game modules:
live host mapping; `recompiler`: `xbe_recomp` mapping; `tools-symbols`:
`xbe_symbols` mapping). Totals are executable lines mapped in tracked files of
each measured module; uninstantiated templates, declaration-only headers
(`core/input.h` is declaration-only and is not a mapped header), and
comment-only `src/game/hooks.cpp` have no mapped lines. Tracked HLSL shader
sources under `gpu/fsr/` (`easu.hlsl`, `rcas.hlsl`) and the template-only FSR
headers (`ffx_a.h`, `ffx_fsr1.h`) are not instrumented by C++ LLVM line
coverage and are excluded from mapped executable-line totals (the HLSL shaders
are not C++ and have no mapped lines; the uninstantiated template headers have
no mapped executable lines); they remain tracked text in the dashboard's
repository file/line counts. The live exit used a temp-only line-preserving
profile flush hook before `std::_Exit` in a copy of `kernel/boot.cpp`; the
tracked source is unchanged. The manifest `source` and per-module `method`
fields record the exact scope and exclusions.

**Limitations of this baseline.** These results are a baseline, not 100% coverage
or completion. The measurement covers the 11 measured code/tool modules only, and
all 11 remain `partial`. `xdk/bink.cpp` stays at 0/36 because its host override
lines are unreachable in the current config (`Bink*` symbols map to 0), and some
defensive/error and rare GPU paths remain uncovered (`gpu/d3d12.cpp` 2,692/3,644;
`gpu/shaders.cpp` 601/770; `kernel/boot.cpp` 56/148). Live-run line hits can vary
slightly with interaction, resize, and focus path. Full-game playthrough
(missions, cutscenes, long sessions), audio by ear, gamepad, real Linux
GPUs/Proton/Steam Deck, and performance/soak remain untested. The measurement
commit `6a73d19` is v0.4.1 code (C++ identical to the v0.4.1 release); the v0.4.1
experimental Linux Wine/Proton launch layer adds no C++ lines (its scripts, docs
and CI are non-runtime), and the v0.4.x region-profile, HD movie and Phase 2
texture lines are included in the totals. Evidence (instrumented builds, profiles
and live logs) stayed in temporary workspaces outside the repository; no game
data is committed.

The remaining 4 of 15 groups are **not counted** in the percentage:

- `sdk-harness` (1 group, 15 files) is `coverage_status: "untracked"` with
  `coverage: null`: the headless harness is Linux-only (POSIX sockets/`setenv`
  and `build.sh`), is not built or run on Windows, and expects extracted game
  files while the available read-only asset is an ISO image.
- `sdk-config` (CMake/TOML/templates/build config), `coverage-ci` (static
  dashboard, Python generator, Pages workflow) and `docs` (Markdown, media,
  licences, metadata) are **non-runtime** groups and are reported with
  `coverage_status: "not_applicable"` and `coverage: null`. LLVM C++ line
  coverage does not apply to them and they are never counted as 0% or 100%.

Every tracked file (see `tracked.file_count` in `data/coverage.json`) maps to a
named group; the old `other`
catch-all is now empty and omitted. The overall percentage covers only the 11
measured runtime/tool modules, not the whole repository. Missing coverage is
never rendered as 0% or 100%, no module is marked complete without
`covered_lines == total_lines`, and no counts are estimated or invented.

## Recompilation snapshot

`coverage.json` includes a `recompilation` section copied from
`docs/recompilation-manifest.json`. It is a verified build-stats snapshot from
the v0.4.1 clean Release build (Windows host code unchanged from v0.4.0;
counts unchanged from v0.4.0/v0.3.0/v0.2.0), not a coverage percentage:

- Target: EUR Xbox, Title ID `5454009B`, EUR XBE SHA-1
  `1126266F440762D00303760C23990C3278025797`, entry `00347897`, kernel thunk
  `0040FB20`. The accepted USA retail `default.xbe` (SHA-1
  `fe246a74501cd10d2ce89ca5dbda5080d2b2edcc`) has byte-identical sections and
  the same title id, entry, kernel thunk and XDK libraries, so the single
  recompiled code image and these statistics serve both dumps in the v0.4.0
  single executable and its v0.4.1 fresh rebuild (`Warriors.exe`, which also adds USA 720p `_hd` movie
  selection on wide output and an optional read-only EUR HD movie redirect from
  the player's own local USA dump/folder as host-side changes with no new
  recompiled code).
- Stats: 27,262 mapped functions, 128 partitions, 191 SEH functions, 3 EH
  continuations, 621 unimplemented-instruction trap sites, 0 traps in `.text`,
  and 621 traps in library sections.
- Provenance: `v0.4.1 clean build`; sources `README.md`, `docs/BUILDING.md`,
  `docs/PROVENANCE.md`, and `CHANGELOG.md`. The manifest stores counts,
  addresses, and hashes only.

Milestones on the dashboard come from git tags and the roadmap: released
milestones (including Quick Save / Quick Load via `v0.2.0`, the graphics
present chain via `v0.3.0`, EUR + USA / HD movies via `v0.4.0`, and the
experimental Linux Wine/Proton launch layer via `v0.4.1`) come from git tags
only, while Graphics & Rendering, Audio Fixes, 100% Code Coverage and Native
Playability remain not-complete roadmap items. Because the `v0.4.1` tag is
created when the release is published, a pre-tag snapshot lists `v0.4.0` as
the latest tag; the Pages workflow regenerates and validates the data from the
tagged commit on deploy, so the published dashboard picks up `v0.4.1` as the
latest released tag after the release tag exists.

The dashboard shows this snapshot in a separate **Recompilation snapshot**
panel, and the overall headline reads
`Recompiled: 27,262 functions mapped · Coverage measurement: 90.5% measured`.

## Overall progress

`coverage.json` includes an `overall` summary computed from the committed
coverage manifest and the recompilation snapshot:

- Current snapshot (measured partial at `6a73d19` / v0.4.1 code):
  `status: "partial"`, `percent: 90.5`, `covered_lines: 28689`,
  `total_lines: 31698`, `modules_tracked: 11`, `modules_not_applicable: 3`,
  `modules_untracked: 1`, `modules_total: 15`, `label: "90.5% measured"`,
  `detail: "11 of 15 modules measured · 28,689 / 31,698 lines"`, and `note:
  "Measured from docs/coverage-manifest.json; 11 measured code/tool modules
  only; 3 non-runtime groups not applicable, 1 untracked."`. The SVG bar fills to
  90.5%; the headline reads `Recompiled: 27,262 functions mapped · Coverage
  measurement: 90.5% measured`. The percentage is over measured entries only;
  non-runtime groups are not applicable and the unmeasured module stays
  untracked.
- Without measured entries: `status: "untracked"`, `percent: null`,
  `covered_lines: null`, `total_lines: null`, `modules_tracked: 0`,
  `modules_not_applicable`/`modules_untracked`/`modules_total` equal to the
  tracked group counts, `label: "Coverage measurement: untracked"`, and
  `detail: "No measured coverage manifest committed"`. The SVG bar is hatched
  and empty and no percentage is shown.
- With measured entries: `percent` is `round(covered_lines / total_lines * 100,
  1)` over the measured entries, `status` is `partial` or `complete`, and the
  SVG bar fills to that percentage. The headline becomes
  `Recompiled: 27,262 functions mapped · Coverage measurement: NN% measured`
  (or `100% complete`). `modules_tracked` counts measured modules;
  `modules_not_applicable` counts non-runtime groups; `modules_untracked`
  counts unmeasured code/tool modules. `complete` requires every runtime/tool
  module to be measured with `covered_lines == total_lines`; non-runtime groups
  do not block it and are never counted.

The committed `data/overall-progress.svg` and `data/coverage.json` are a
snapshot generated from the code/docs commit (after the fresh v0.4.1-code
measurement and docs updates) and committed as a data refresh (matching the
repository's post-change refresh convention); the Pages workflow regenerates and
validates both files from the checked-out deployed commit before deployment.

### Coverage manifest schema

The committed `docs/coverage-manifest.json` follows manifest schema 1 (a
manifest is optional for the generator, but when present it must validate).
The generated `docs/dashboard/data/coverage.json` uses dashboard schema 2.

```json
{
  "schema_version": 1,
  "source": "Short description of how line coverage was measured.",
  "modules": {
    "runtime-state": {
      "status": "partial",
      "covered_lines": 2520,
      "total_lines": 2745,
      "verified_at": "<40-character commit SHA where the measurement was taken>",
      "method": "How the LLVM line coverage was measured and scoped"
    }
  }
}
```

Rules enforced by the generator and validator:

- `status` is `complete`, `partial`, or `untracked`.
- `partial` and `complete` require integer `covered_lines` and `total_lines`
  with `0 <= covered_lines <= total_lines` and `total_lines > 0`.
- `complete` requires `covered_lines == total_lines`; `partial` requires
  `covered_lines < total_lines`.
- `verified_at` must be a 40-character commit SHA and `method` must be non-empty.
- Module IDs must be one of the 15 named generator module IDs (`recompiler`,
  `runtime-cpu`, `runtime-kernel`, `runtime-gpu`, `runtime-xdk`,
  `runtime-audio`, `runtime-state`, `app-input`, `game-hooks`, `pc-layer`,
  `sdk-harness`, `sdk-config`, `tools-symbols`, `coverage-ci`, `docs`). `other`
  is not a valid manifest ID, and non-runtime groups (`sdk-config`,
  `coverage-ci`, `docs`) cannot have measured entries; a manifest entry for
  any of them is rejected.
- Dashboard schema 2 adds per-module `coverage_scope` (`runtime`, `tool`, or
  `non_runtime`; `other` only if unmapped files exist), `scope_note`, the
  `not_applicable` status for non-runtime groups, and
  `modules_measured`/`modules_not_applicable`/`modules_untracked` counts in
  `coverage` and `overall`. Validation requires the counts to add up to
  `modules_total`.
- Modules without a measured entry stay `untracked`. An overall status is
  `complete` only when every runtime/tool module has a complete measured entry;
  non-runtime groups are marked `not_applicable` and never rendered as 0% or
  100%.

## Stub / no-op rule

Unimplemented or partial modules are labeled `partial` or `untracked` and are
never counted as complete. No dummy or empty functions, no-op shims, hardcoded
`return true`/`return 0` bypasses, placeholder TODOs, or mocked runtime paths
are used to make builds or tests pass. See
[CONTRIBUTING.md](../../CONTRIBUTING.md) for the repository rule.
