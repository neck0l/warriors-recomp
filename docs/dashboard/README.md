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
- an optional committed coverage manifest at `docs/coverage-manifest.json`;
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

No per-library coverage manifest is tracked at this time. Every module is
therefore reported with `coverage_status: "untracked"` and `coverage: null`.
Missing coverage is never rendered as 0% or 100%, and no completed counts are
invented.

## Recompilation snapshot

`coverage.json` includes a `recompilation` section copied from
`docs/recompilation-manifest.json`. It is a verified build-stats snapshot from
the v0.1.4 clean build, not a coverage percentage:

- Target: EUR Xbox, Title ID `5454009B`, EUR XBE SHA-1
  `1126266F440762D00303760C23990C3278025797`, entry `00347897`, kernel thunk
  `0040FB20`.
- Stats: 27,262 mapped functions, 128 partitions, 191 SEH functions, 3 EH
  continuations, 621 unimplemented-instruction trap sites, 0 traps in `.text`,
  and 621 traps in library sections.
- Provenance: `v0.1.4 clean build`; sources `README.md`, `docs/BUILDING.md`,
  `docs/PROVENANCE.md`, and `CHANGELOG.md`. The manifest stores counts,
  addresses, and hashes only.

The dashboard shows this snapshot in a separate **Recompilation snapshot**
panel, and the overall headline reads
`Recompiled: 27,262 functions mapped · Coverage measurement: untracked` while
no measured coverage manifest is committed.

## Overall progress

`coverage.json` includes an `overall` summary computed from the optional
committed coverage manifest and the recompilation snapshot:

- Without measured entries: `status: "untracked"`, `percent: null`,
  `covered_lines: null`, `total_lines: null`, `modules_tracked: 0`,
  `modules_total` equal to the number of tracked module groups, `label:
  "Coverage measurement: untracked"`, and `detail: "No measured coverage
  manifest committed"`. The SVG bar is hatched and empty; the headline reads
  `Recompiled: 27,262 functions mapped · Coverage measurement: untracked`.
  Recompiled code exists, but per-module measured coverage is not yet tracked.
  No percentage is shown.
- With measured entries: `percent` is `round(covered_lines / total_lines * 100,
  1)` over the measured entries, `status` is `partial` or `complete`, and the
  SVG bar fills to that percentage. The headline becomes
  `Recompiled: 27,262 functions mapped · Coverage measurement: NN% measured`
  (or `100% complete`). `modules_tracked` counts modules with measured entries;
  unmeasured modules stay untracked.

The committed `data/overall-progress.svg` is a snapshot generated from the
previous commit; the Pages workflow regenerates and validates both files from
the checked-out commit before deployment.

### Optional manifest schema

If measured coverage is committed later, add `docs/coverage-manifest.json`:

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
- Modules without a measured entry stay `untracked`. An overall status is
  `complete` only when every tracked module has a complete measured entry.

## Stub / no-op rule

Unimplemented or partial modules are labeled `partial` or `untracked` and are
never counted as complete. No dummy or empty functions, no-op shims, hardcoded
`return true`/`return 0` bypasses, placeholder TODOs, or mocked runtime paths
are used to make builds or tests pass. See
[CONTRIBUTING.md](../../CONTRIBUTING.md) for the repository rule.
