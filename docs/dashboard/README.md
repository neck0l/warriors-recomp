# Coverage dashboard

Static progress view for *The Warriors Recomp*, published with GitHub Pages at
<https://neck0l.github.io/warriors-recomp/>.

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
generated JSON before uploading the Pages artifact.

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

## Coverage status

`docs/coverage-manifest.json` is tracked with real measured entries for **8 of
the 15** tracked module groups at commit
`3739494be286bb831b849daa5019404ca45ee864` (v0.2.0 main code, 65.4% of measured
lines). **It was not re-measured for the v0.3.0 graphics changes** and does not
describe v0.3.0 code. All eight measured modules are `partial`; none is
`complete`:

| Module id | Covered / total mapped executable lines | Percent |
| --- | ---: | ---: |
| `runtime-cpu` | 380 / 605 | 62.8% |
| `runtime-kernel` | 4,589 / 6,484 | 70.8% |
| `runtime-gpu` | 3,794 / 6,647 | 57.1% |
| `runtime-xdk` | 3,851 / 5,582 | 69.0% |
| `runtime-audio` | 327 / 353 | 92.6% |
| `app-input` | 1,008 / 1,979 | 50.9% |
| `game-hooks` | 940 / 1,227 | 76.6% |
| `pc-layer` | 299 / 358 | 83.5% |
| **Measured overall** | **15,188 / 23,235** | **65.4%** |

The counts come from LLVM source-based line coverage (clang 22.1.0-rc3
`-fprofile-instr-generate -fcoverage-mapping`, `llvm-cov` 22.1.8 LCOV) on the
clean v0.2.0 main source at commit `3739494` (not re-measured for v0.3.0). The tracked runtime/game `.cpp` files were compiled
into an instrumented host runtime exercised by a live tutorial smoke run and
into independent temp M0/M1/M3/M4/audio test harnesses (all passed). Totals are
executable lines mapped in tracked files of each named module; uninstantiated
templates, declaration-only headers, and comment-only `src/game/hooks.cpp` have
no mapped lines. The live exit used a temp-only line-preserving profile flush
hook before `std::_Exit` in a copy of `kernel/boot.cpp`; the tracked source at
the commit is unchanged. The manifest `source` and per-module `method` fields
record the exact scope and exclusions.

The remaining 7 of 15 groups are reported with `coverage_status: "untracked"`
and `coverage: null` because no measured entry exists for them: `recompiler`
(codegen/recompiler tools), `sdk-harness`, `sdk-config`, `tools-symbols`,
`coverage-ci`, `docs`, and `other` (state sources and files outside the named
groups). The manifest schema accepts only the 14 named module IDs, so `other`
stays untracked even though the raw run includes state sources. The overall
percentage covers only the measured modules, not the whole repository. Missing
coverage is never rendered as 0% or 100%, no module is marked complete without
`covered_lines == total_lines`, and no counts are estimated or invented.

## Recompilation snapshot

`coverage.json` includes a `recompilation` section copied from
`docs/recompilation-manifest.json`. It is a verified build-stats snapshot from
the v0.3.0 clean build (counts unchanged from v0.2.0), not a coverage percentage:

- Target: EUR Xbox, Title ID `5454009B`, EUR XBE SHA-1
  `1126266F440762D00303760C23990C3278025797`, entry `00347897`, kernel thunk
  `0040FB20`.
- Stats: 27,262 mapped functions, 128 partitions, 191 SEH functions, 3 EH
  continuations, 621 unimplemented-instruction trap sites, 0 traps in `.text`,
  and 621 traps in library sections.
- Provenance: `v0.3.0 clean build`; sources `README.md`, `docs/BUILDING.md`,
  `docs/PROVENANCE.md`, and `CHANGELOG.md`. The manifest stores counts,
  addresses, and hashes only.

The dashboard shows this snapshot in a separate **Recompilation snapshot**
panel, and the overall headline reads
`Recompiled: 27,262 functions mapped · Coverage measurement: 65.4% measured`.

## Overall progress

`coverage.json` includes an `overall` summary computed from the committed
coverage manifest and the recompilation snapshot:

- Current snapshot (measured partial, manifest measured at `3739494` / v0.2.0
  main code and not re-measured for v0.3.0): `status: "partial"`, `percent: 65.4`,
  `covered_lines: 15188`, `total_lines: 23235`, `modules_tracked: 8`,
  `modules_total: 15`, `label: "65.4% measured"`, and `detail: "8 of 15
  modules tracked · 15,188 / 23,235 lines"`. The SVG bar fills to 65.4%; the
  headline reads `Recompiled: 27,262 functions mapped · Coverage measurement:
  65.4% measured`. The percentage is over measured entries only; unmeasured
  modules stay untracked.
- Without measured entries: `status: "untracked"`, `percent: null`,
  `covered_lines: null`, `total_lines: null`, `modules_tracked: 0`,
  `modules_total` equal to the number of tracked module groups, `label:
  "Coverage measurement: untracked"`, and `detail: "No measured coverage
  manifest committed"`. The SVG bar is hatched and empty and no percentage is
  shown.
- With measured entries: `percent` is `round(covered_lines / total_lines * 100,
  1)` over the measured entries, `status` is `partial` or `complete`, and the
  SVG bar fills to that percentage. The headline becomes
  `Recompiled: 27,262 functions mapped · Coverage measurement: NN% measured`
  (or `100% complete`). `modules_tracked` counts modules with measured entries;
  unmeasured modules stay untracked.

The committed `data/overall-progress.svg` and `data/coverage.json` are a
snapshot generated from the base commit before the docs commit; the v0.3.0
release-prep commit intentionally does not regenerate them (they are refreshed
post-tag, as in v0.2.0), and the Pages workflow regenerates and validates both
files from the checked-out deployed commit before deployment.

### Coverage manifest schema

The committed `docs/coverage-manifest.json` follows this schema (a manifest is
optional for the generator, but when present it must validate):

```json
{
  "schema_version": 1,
  "source": "Short description of how line coverage was measured.",
  "modules": {
    "recompiler": {
      "status": "partial",
      "covered_lines": 1200,
      "total_lines": 2824,
      "verified_at": "<40-character commit SHA where the measurement was taken>",
      "method": "Instrumented line trace or equivalent"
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
- Module IDs must be one of the 14 named generator module IDs (`recompiler`,
  `runtime-cpu`, `runtime-kernel`, `runtime-gpu`, `runtime-xdk`,
  `runtime-audio`, `app-input`, `game-hooks`, `pc-layer`, `sdk-harness`,
  `sdk-config`, `tools-symbols`, `coverage-ci`, `docs`); `other` is not a valid
  manifest ID and stays untracked.
- Modules without a measured entry stay `untracked`. An overall status is
  `complete` only when every tracked module has a complete measured entry.

## Stub / no-op rule

Unimplemented or partial modules are labeled `partial` or `untracked` and are
never counted as complete. No dummy or empty functions, no-op shims, hardcoded
`return true`/`return 0` bypasses, placeholder TODOs, or mocked runtime paths
are used to make builds or tests pass. See
[CONTRIBUTING.md](../../CONTRIBUTING.md) for the repository rule.
