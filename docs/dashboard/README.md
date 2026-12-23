# Coverage dashboard

Static coverage view for *The Warriors Recomp*, published at <https://nekiklokan.github.io/warriors-recomp/coverage/> (staged from `docs/dashboard/` under `/coverage/` of the site root).

The page reads `data/coverage.json`; the README badge is `data/overall-progress.svg`. Both are generated from the checked-out commit by `scripts/generate_coverage_dashboard.py`, which reads only tracked metadata:

- `git ls-files` paths and tracked file contents for per-module file and line counts (binary files count as files, not lines);
- commit SHA/date/ref and git tags;
- `ROADMAP.md` for non-released milestones;
- the required recompilation snapshot at `docs/recompilation-manifest.json` (missing, malformed, mismatched or forbidden fields fail validation);
- the committed coverage manifest at `docs/coverage-manifest.json` (optional for the generator, currently tracked);
- an optional GitHub Releases API lookup (skipped without a token).

It never reads untracked files, `out/`, disc images, XBE files, extracted game data, `Warriors.dll` or build artifacts. `.github/workflows/pages.yml` regenerates and validates the data, then stages `_site/` (`docs/site/` at the root, `docs/dashboard/` under `_site/coverage/`). Assets use relative paths; `project.pages_url` is `https://nekiklokan.github.io/warriors-recomp/coverage/`.

## Local preview

From the repository root:

```sh
python scripts/generate_coverage_dashboard.py --out docs/dashboard/data/coverage.json --svg docs/dashboard/data/overall-progress.svg
python scripts/generate_coverage_dashboard.py --validate docs/dashboard/data/coverage.json --svg docs/dashboard/data/overall-progress.svg --against-repo
python -m http.server 8000 --directory docs/dashboard
```

Open <http://localhost:8000/> (opening `index.html` from disk fails because browsers block `file://` fetches). For the full Pages layout, stage `_site` as the workflow does (`docs/site/.` at the root, `docs/dashboard/.` under `_site/coverage/`), serve `_site` and open `/` and `/coverage/`.

After commits that change tracked files, regenerate both files and commit them (`chore: refresh coverage dashboard data`); `--validate ... --against-repo` must pass.

## Coverage status

`docs/coverage-manifest.json` has measured entries for 11 of the 15 tracked module groups at commit `6a73d19` (v0.4.1 code): 28,689 / 31,698 executable lines (90.5%). It replaces the v0.3.0 baseline at `5232b2c` (70.1%) and includes the v0.4.x lines: `sdk/runtime/app/region.cpp` 60/60, `sdk/runtime/kernel/movie_hd.cpp` 508/531, `sdk/runtime/gpu/texturepack.h` 451/460. All 11 measured modules are `partial`; v0.4.1 adds no C++ runtime/tool source files.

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

Counts come from LLVM source-based line coverage (clang 22.1.0-rc3 `-fprofile-instr-generate -fcoverage-mapping`, llvm-profdata/llvm-cov 22.1.8 LCOV) on v0.4.1 source at `6a73d19`: an instrumented live host (57 tracked runtime/game `.cpp` files, 56 mapped, plus 21 mapped headers; also 8 `recompiler` files and 1 `tools-symbols` file) run in 71 real Windows sessions (EUR + USA, real GPU) and unioned with instrumented harnesses (M0 172/0, M1 597/0, M3 2,328/0, M4 3,282/0, audio 1,020/0, PRESENT_HELPERS 96/0, SETTINGS_TEST 180/0, REGION_TEST 78/0, MOVIE_HD_TEST 245/0, TEXTUREPACK 3,118/0, TEXTUREDUMPER 155/0, runtime relist 29/0, and extra white-box harnesses) and tool runs (`xbe_recomp` codegen parity, `xbe_symbols`, 55-case extra suite).

Limits: the 11 measured code/tool modules only, all `partial`. `xdk/bink.cpp` is 0/36 (host override lines unreachable in the current config); `gpu/d3d12.cpp` 2,692/3,644, `gpu/shaders.cpp` 601/770 and `kernel/boot.cpp` 56/148 leave defensive/error and rare GPU paths uncovered. Two of the 71 live sessions logged `ok=false` from harness assertion-label bugs only (valid profiles included). Tracked HLSL shaders under `gpu/fsr/` and template-only FSR headers are excluded from mapped executable-line totals. Live hits vary slightly with interaction and resize. Full-game play, audio by ear, gamepad, real Linux GPUs/Proton/Steam Deck and performance/soak remain untested. The other 4 of 15 groups are not counted: `sdk-harness` is `untracked` (Linux-only headless harness), and `sdk-config`, `coverage-ci` and `docs` are non-runtime groups marked `not_applicable` (never 0% or 100%). Every tracked file maps to a named group; `other` is empty.

## Recompilation snapshot

`coverage.json` copies a `recompilation` section from `docs/recompilation-manifest.json` (v0.4.1 clean build; Windows host unchanged from v0.4.0): EUR target Title ID `5454009B`, XBE SHA-1 `1126266F440762D00303760C23990C3278025797`, entry `00347897`, kernel thunk `0040FB20`; the accepted USA XBE (SHA-1 `fe246a74501cd10d2ce89ca5dbda5080d2b2edcc`) shares every section. Stats: 27,262 mapped functions, 128 partitions, 191 SEH functions, 3 EH continuations, 621 traps (0 in `.text`, 621 in library sections). Build statistics, not coverage. Headline: `Recompiled: 27,262 functions mapped · Coverage measurement: 90.5% measured`.

Milestones come from git tags and `ROADMAP.md`; Graphics & Rendering, Audio Fixes, 100% Code Coverage and Native Playability remain not complete. The Pages workflow regenerates the data on deploy from the tagged commit.

## Overall progress

`overall` is computed from the coverage manifest and the recompilation snapshot. Current snapshot: `status: "partial"`, `percent: 90.5`, `covered_lines: 28689`, `total_lines: 31698`, `modules_tracked: 11`, `modules_not_applicable: 3`, `modules_untracked: 1`, `modules_total: 15`, `label: "90.5% measured"`, `detail: "11 of 15 modules measured · 28,689 / 31,698 lines"`. Without measured entries the status is `untracked` (null percent, hatched empty SVG bar, label `Coverage measurement: untracked`); with measured entries `percent = round(covered_lines / total_lines * 100, 1)` over measured entries only, and `complete` requires every runtime/tool module to be measured with `covered_lines == total_lines`. Non-runtime groups never block completion and are never rendered as 0% or 100%.

## Coverage manifest schema

`docs/coverage-manifest.json` follows manifest schema 1; generated `coverage.json` uses dashboard schema 2.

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

- `status` is `complete`, `partial` or `untracked`. `partial`/`complete` require integer `covered_lines` and `total_lines` with `0 <= covered_lines <= total_lines` and `total_lines > 0`; `complete` requires equality. `verified_at` is a 40-character commit SHA and `method` is non-empty.
- Module IDs are the 15 generator IDs (`recompiler`, `runtime-cpu`, `runtime-kernel`, `runtime-gpu`, `runtime-xdk`, `runtime-audio`, `runtime-state`, `app-input`, `game-hooks`, `pc-layer`, `sdk-harness`, `sdk-config`, `tools-symbols`, `coverage-ci`, `docs`); `other` is not valid, and `sdk-config`, `coverage-ci` and `docs` cannot have measured entries.
- Dashboard schema 2 adds `coverage_scope` (`runtime`, `tool`, `non_runtime`), `scope_note`, the `not_applicable` status and `modules_measured`/`modules_not_applicable`/`modules_untracked` counts (summing to `modules_total`). Modules without an entry stay `untracked`.

## Stub / no-op rule

Unimplemented or partial modules are labeled `partial` or `untracked` and never counted as complete. No dummy or empty functions, no-op shims, hardcoded `return true`/`return 0` bypasses, placeholder TODOs or mocked runtime paths are used to make builds or tests pass. See [CONTRIBUTING.md](../../CONTRIBUTING.md).
