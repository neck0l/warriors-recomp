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
`5232b2c4a90efcc261d6e55ac909240cbf7058fe` (v0.3.0 main code, 70.1% of measured
lines). This is a fresh v0.3.0 measurement (it replaces the stale v0.2.0
measurement at `3739494`, 65.4% over 8 groups) and includes the v0.3.0 graphics
changes (`gpu/present.h`, `gpu/d3d12.cpp`, `gpu/fsr_con.h`) and
`app/settings.cpp`/`app/app.h` changes. All 11 measured modules are `partial`;
none is `complete`. The baseline commit `5232b2c` predates the
Phase 2 texture-pipeline changes merged later (`texturepack.h`,
`texturedumper.cpp`, `d3d12.cpp`) and the single-executable EUR+USA dump
support released in v0.4.0 (`region.cpp`, dump detection/selection in
`game_files.cpp`, region work folders/DLL cache in `game_code.cpp`, and the
HD movie changes: new `kernel/movie_hd.{h,cpp}`, the `kernel/files.cpp` movie
redirect and snapshot File extra format 3, `xdk/d3d8.cpp` quad refit,
`HalBootSMCVideoMode` in `kernel/xboxkrnl.cpp`, `movie_hd`/`movie_hd_source`
settings, and related clock/identity/kernel edits); those newer lines are not
included in these totals and need a future re-measurement. The post-v0.3.0
work adds one tracked runtime/game `.cpp` (`kernel/movie_hd.cpp`), so the live
host would link 56 such files; the 70.1% baseline remains the 55-file v0.3.0
measurement. USA 720p `_hd` movie selection and the EUR HD movie redirect are
implemented, independently live-verified (GO; see README/ROADMAP/docs/BUILDING.md)
and released as alpha in v0.4.0, while their new lines are not yet in the
coverage totals. v0.4.1 adds no C++ runtime/tool source files (the experimental
Linux Wine/Proton launch wrapper, docs, mock tests and CI workflow only), so
the 70.1% baseline and its scope are unchanged:

| Module id | Covered / total mapped executable lines | Percent |
| --- | ---: | ---: |
| `recompiler` | 2,241 / 2,588 | 86.6% |
| `runtime-cpu` | 374 / 605 | 61.8% |
| `runtime-kernel` | 4,601 / 6,484 | 71.0% |
| `runtime-gpu` | 3,924 / 6,727 | 58.3% |
| `runtime-xdk` | 3,860 / 5,582 | 69.2% |
| `runtime-audio` | 327 / 353 | 92.6% |
| `runtime-state` | 2,517 / 2,743 | 91.8% |
| `app-input` | 1,074 / 2,031 | 52.9% |
| `game-hooks` | 940 / 1,227 | 76.6% |
| `pc-layer` | 299 / 358 | 83.5% |
| `tools-symbols` | 730 / 1,098 | 66.5% |
| **Measured overall** | **20,887 / 29,796** | **70.1%** |

The counts come from fresh LLVM source-based line coverage (clang 22.1.0-rc3
`-fprofile-instr-generate -fcoverage-mapping`, `llvm-cov` 22.1.8 LCOV) on clean
source at commit `5232b2c4a90efcc261d6e55ac909240cbf7058fe`. The instrumented
**live host** compiles and links all 55 tracked runtime/game `.cpp` files
(including the four `state/*.cpp` sources, now the first-class `runtime-state`
module) and provides each file's canonical mapped executable line set; it ran
in a single live tutorial smoke run (Coney Island tutorial reached, clean
WM_CLOSE exit code 0) with shipped v0.3.0 default settings (`present_look=auto`
→ filmic, `upscaler=off`, `render_percent=100`). The independent temp
M0/M1/M3/M4/audio test harnesses link the relevant subset (43 of the 55
runtime/game `.cpp` files, plus dependencies and test sources; all passed:
M0 172/0 observations=1, M1 597/0, M3 2328/0, M4 3282/0, audio 1020/0), and
temp copies of the targeted graphics tests (PRESENT_HELPERS 96/0, SETTINGS_TEST
113/0) exercise the new `present.h`, `app.h`, `settings.cpp` and `fsr_con.h`
code; SETTINGS_TEST links the instrumented `app/settings.cpp` and `core/log.cpp`.
`xbe_recomp` was compiled with the same coverage flags and run once on the EUR
XBE (full codegen: 27,262 functions, 135 generated files byte-identical to the
v0.3.0 clean-build generated tree); `xbe_symbols` was compiled and run once on
the EUR XBE writing a temp config. Line hits are unioned across all measured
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

**Limitations of this baseline.** The live coverage comes from a single tutorial
smoke run with shipped v0.3.0 default settings (`present_look=auto` → filmic,
`upscaler=off`, `render_percent=100`). FSR EASU/RCAS shader branches (the HLSL
shader sources are not C++ LLVM-instrumented), non-default look/upscale modes,
and rare resize/present paths were not live-exercised in this coverage run; the
CPU present/FSR helpers and settings were exercised by the targeted
`PRESENT_HELPERS` and `SETTINGS_TEST` tests. Live-run line hits can vary slightly
with interaction, resize, and focus path. These results are a baseline, not 100%
coverage or completion. The baseline commit `5232b2c` precedes the
Phase 2 texture-pipeline merge and the single-executable EUR+USA dump support
shipped in v0.4.0 with its region-profile and HD movie redirect/quad-refit
code; the newer texture-pack, region-profile and HD movie code is not included
in the 70.1% figure yet. That HD movie behavior (USA 720p `_hd` selection, EUR
redirect with `movie_hd` / `movie_hd_source`, quad refit for wide/4:3 output,
snapshot format 3) was independently live-verified (GO: USA 1280×720 `_hd`
movies and 4:3 base path, EUR redirect auto/explicit/invalid/disabled/4:3
letterbox with visual checks, cross-region snapshots, region switching, USA-only
auto-detect, `--region` errors) and re-checked on the clean extracted v0.4.0
archive; the remaining live limits are listed in README/ROADMAP/docs/BUILDING.md.
The v0.4.1 experimental Linux Wine/Proton launch layer runs the same Windows
host and adds no C++ lines; it was independently verified in clean
software-Vulkan containers and on the exact v0.4.1 archives (the 70.1% figure
is unaffected).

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
`Recompiled: 27,262 functions mapped · Coverage measurement: 70.1% measured`.

## Overall progress

`coverage.json` includes an `overall` summary computed from the committed
coverage manifest and the recompilation snapshot:

- Current snapshot (measured partial at `5232b2c` / v0.3.0 main code):
  `status: "partial"`, `percent: 70.1`, `covered_lines: 20887`,
  `total_lines: 29796`, `modules_tracked: 11`, `modules_not_applicable: 3`,
  `modules_untracked: 1`, `modules_total: 15`, `label: "70.1% measured"`,
  `detail: "11 of 15 modules measured · 20,887 / 29,796 lines"`, and `note:
  "Measured from docs/coverage-manifest.json; 11 measured code/tool modules
  only; 3 non-runtime groups not applicable, 1 untracked."`. The SVG bar fills to
  70.1%; the headline reads `Recompiled: 27,262 functions mapped · Coverage
  measurement: 70.1% measured`. The percentage is over measured entries only;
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
snapshot generated from the code/docs commit and committed as a data refresh
(matching the repository's post-change refresh convention); the Pages workflow
regenerates and validates both files from the checked-out deployed commit
before deployment.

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
      "covered_lines": 2517,
      "total_lines": 2743,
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
