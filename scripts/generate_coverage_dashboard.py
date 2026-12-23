#!/usr/bin/env python3
"""Generate and validate the static coverage dashboard data.

The generator reads only tracked repository metadata (``git ls-files`` paths,
tracked file contents, git tags/commit metadata, tracked ROADMAP.md, an
optional tracked coverage manifest, and an optional GitHub Releases lookup).
It never reads untracked files, build output, disc images, XBE files,
extracted game data, or compiled binaries.

Per-library coverage is reported as ``untracked`` unless a committed manifest
at ``docs/coverage-manifest.json`` provides measured line counts. No coverage
numbers are estimated or invented.
"""

from __future__ import annotations

import argparse
import datetime as dt
import json
import os
import re
import subprocess
import sys
import tempfile
import urllib.error
import urllib.request
import xml.etree.ElementTree as ET
from pathlib import Path
from typing import Any
from xml.sax.saxutils import escape as xml_escape

SCHEMA_VERSION = 2
DEFAULT_REPO_SLUG = "nekiklokan/warriors-recomp"
MANIFEST_PATH = "docs/coverage-manifest.json"
ROADMAP_PATH = "ROADMAP.md"
OVERALL_SVG_PATH = "docs/dashboard/data/overall-progress.svg"
OVERALL_SVG_WIDTH = 760
OVERALL_SVG_HEIGHT = 124
OVERALL_BAR_X = 24
OVERALL_BAR_Y = 82
OVERALL_BAR_W = 712
OVERALL_BAR_H = 16
RECOMPILATION_MANIFEST_PATH = "docs/recompilation-manifest.json"
RECOMPILATION_EXPECTED = {
    "schema_version": 1,
    "kind": "recompilation-build-stats",
    "target": {
        "region": "EUR",
        "title_id": "5454009B",
        "xbe_sha1": "1126266F440762D00303760C23990C3278025797",
        "entry": "00347897",
        "kernel_thunk": "0040FB20",
    },
    "stats": {
        "mapped_functions": 27262,
        "partitions": 128,
        "seh_functions": 191,
        "eh_continuations": 3,
        "unimplemented_instruction_traps": 621,
        "traps_in_text": 0,
        "traps_in_library_sections": 621,
    },
}
STUB_NOOP_RULE = (
    "Unimplemented or partial modules are labeled partial or untracked and are "
    "never counted as complete. No dummy or empty functions, no-op shims, "
    "hardcoded return true/0 bypasses, placeholder TODOs, or mocked runtime "
    "paths are used to make builds or tests pass."
)

# Ordered module groups. The first matching rule owns a tracked path.
MODULE_DEFS: list[dict[str, Any]] = [
    {
        "id": "recompiler",
        "label": "Recompiler / codegen",
        "description": "Static x86 recompiler analysis and C++ code generation.",
        "match": ["warriors-recomp/sdk/tools/recomp/"],
        "coverage_scope": "tool",
        "scope_note": "LLVM line coverage covers xbe_recomp (analysis and C++ codegen) exercised by a baseline full EUR codegen parity run (27,262 functions, 1,160,290 instructions, 135/135 generated files byte-identical to the v0.4.0 tree) plus 33 extra CLI/error/synthetic-XBE invocations in the shared 55-case tools suite; error and rare branches remain partly unexecuted.",
    },
    {
        "id": "runtime-cpu",
        "label": "Runtime CPU",
        "description": "x86 context, dispatch, and freestanding headers.",
        "match": ["warriors-recomp/sdk/runtime/cpu/"],
        "coverage_scope": "runtime",
        "scope_note": "LLVM line coverage over tracked cpu sources and mapped headers in the live host runtime and unit harnesses; declaration/macro-only headers have no mapped executable lines.",
    },
    {
        "id": "runtime-kernel",
        "label": "Kernel / XBE",
        "description": "Xbox kernel, memory, threads, file and disc I/O, crypto, and XBE headers.",
        "match": ["warriors-recomp/sdk/runtime/kernel/", "warriors-recomp/sdk/runtime/xbe/"],
        "coverage_scope": "runtime",
        "scope_note": "LLVM line coverage over all tracked kernel sources and mapped XBE headers in the live host runtime and unit harnesses; the temp live-exit hook only flushes the profile before std::_Exit.",
    },
    {
        "id": "runtime-gpu",
        "label": "GPU / D3D12",
        "description": "D3D12 backend, render thread, C++ shaders, textures, vertices, and FSR CPU helpers; tracked HLSL shader sources are not C++ LLVM line-covered.",
        "match": ["warriors-recomp/sdk/runtime/gpu/"],
        "coverage_scope": "runtime",
        "scope_note": "LLVM line coverage over tracked gpu .cpp sources (including the v0.3.0 d3d12 present-path and present.h helpers and the v0.4.0 texturepack.h helpers) and mapped headers in the live host runtime and tests; the live host links all 6 gpu .cpp files and harnesses link the gpu units they need. Tracked HLSL shader sources under gpu/fsr (easu.hlsl, rcas.hlsl) are not instrumented by C++ LLVM line coverage and are excluded from mapped executable-line totals; uninstantiated template-only FSR headers (ffx_a.h, ffx_fsr1.h) and other unmapped headers have no mapped lines.",
    },
    {
        "id": "runtime-xdk",
        "label": "XDK / D3D8 / HLE",
        "description": "XDK libraries and HLE: D3D8, DirectSound, XAPI, XNet, Bink, CRT math, and DSP image.",
        "match": ["warriors-recomp/sdk/runtime/xdk/"],
        "coverage_scope": "runtime",
        "scope_note": "LLVM line coverage over all tracked xdk sources (including mapped 0-hit sources such as bink.cpp, whose host override lines are unreachable in the current config) and mapped headers in the live host runtime and unit harnesses.",
    },
    {
        "id": "runtime-audio",
        "label": "Runtime audio",
        "description": "Audio interface and XAudio2 backend.",
        "match": ["warriors-recomp/sdk/runtime/audio/"],
        "coverage_scope": "runtime",
        "scope_note": "LLVM line coverage over tracked audio sources in the live host runtime and M3/M4/audio harnesses; audio.h has no mapped executable lines.",
    },
    {
        "id": "runtime-state",
        "label": "Runtime state / savestate",
        "description": "Quick Save / Quick Load state snapshot, execution, game state, and controller serialization.",
        "match": ["warriors-recomp/sdk/runtime/state/"],
        "coverage_scope": "runtime",
        "scope_note": "LLVM line coverage over the four tracked state .cpp files and mapped headers in the live host runtime and M0/M1/M3/M4/audio harnesses.",
    },
    {
        "id": "app-input",
        "label": "App / input / core",
        "description": "Host app lifecycle, dump region profiles and selection, settings, splash, handover, input, logging, and diagnostics.",
        "match": ["warriors-recomp/sdk/runtime/app/", "warriors-recomp/sdk/runtime/core/"],
        "coverage_scope": "runtime",
        "scope_note": "LLVM line coverage over tracked app/core sources (including v0.3.0 settings/present_look logic and the v0.4.0 region-profile/dump-selection code in region.cpp, game_files.cpp, game_code.cpp, splash.cpp and related changes) and mapped headers in the live host runtime and tests; SETTINGS_TEST and REGION_TEST exercise settings.cpp and region.cpp directly.",
    },
    {
        "id": "game-hooks",
        "label": "Game hooks",
        "description": "Game hooks and adapters shared by the EUR and USA dumps (identical XBE sections): D3D, DirectSound, timing, movies, prompts, context, draw distance, and XACT.",
        "match": ["warriors-recomp/src/game/"],
        "coverage_scope": "runtime",
        "scope_note": "LLVM line coverage over tracked src/game hook sources in the live host runtime and tests; comment-only hooks.cpp has no mapped executable lines.",
    },
    {
        "id": "pc-layer",
        "label": "PC layer / overlay",
        "description": "Shared PC context, overlay, game info, and APU clock.",
        "match": ["warriors-recomp/src/common/"],
        "coverage_scope": "runtime",
        "scope_note": "LLVM line coverage over all tracked src/common sources and mapped headers in the live host runtime and tests.",
    },
    {
        "id": "sdk-harness",
        "label": "SDK test harness",
        "description": "Headless harness, reference renderer, null audio/backend, pad script, and compat headers.",
        "match": ["warriors-recomp/sdk/harness/"],
        "coverage_scope": "tool",
        "scope_note": "Untracked (not measured): the headless harness is Linux-only (POSIX sockets/setenv and build.sh) and is not built or run on Windows; it also expects extracted game files, while the available read-only asset is an ISO.",
    },
    {
        "id": "sdk-config",
        "label": "SDK config / templates / XDK data",
        "description": "SDK CMake module, game template, XDK layout/signature TOML, game.toml, and build files.",
        "match": [
            "warriors-recomp/sdk/cmake/",
            "warriors-recomp/sdk/templates/",
            "warriors-recomp/sdk/xdk/",
            "warriors-recomp/config/",
            "warriors-recomp/CMakeLists.txt",
            "warriors-recomp/CMakePresets.json",
            "warriors-recomp/build.bat",
        ],
        "coverage_scope": "non_runtime",
        "scope_note": "Not applicable to LLVM C++ line coverage: group is CMake modules, TOML layouts/signatures, templates, build scripts, and configuration.",
    },
    {
        "id": "tools-symbols",
        "label": "Symbol / sync tools",
        "description": "Symbol export, xbe2pe helper, and SDK sync tooling.",
        "match": ["warriors-recomp/sdk/tools/symbols/", "warriors-recomp/sdk/tools/sdk_sync/"],
        "coverage_scope": "tool",
        "scope_note": "LLVM line coverage covers the C++ xbe_symbols tool (sdk/tools/symbols/main.cpp) exercised by a baseline full EUR scan plus 22 extra --sign/scan/malformed-input invocations (shared 55-case tools suite) with temp output; Python helper scripts and the example TOML in this group are not LLVM-instrumented and are excluded from line counts.",
    },
    {
        "id": "coverage-ci",
        "label": "Coverage dashboard / CI",
        "description": "Static coverage dashboard, deterministic generator, GitHub Pages and Linux launcher workflows, and the launcher mock-runtime test script.",
        "match": [
            "docs/dashboard/",
            "scripts/generate_coverage_dashboard.py",
            ".github/workflows/pages.yml",
            "scripts/test_linux_launcher.sh",
            ".github/workflows/linux-launcher.yml",
        ],
        "coverage_scope": "non_runtime",
        "scope_note": "Not applicable to LLVM C++ line coverage: group is the static dashboard (HTML/CSS/JS/data), Python generator, GitHub Pages and Linux launcher YAML workflows, and the bash mock-runtime test script (no game data or Wine run in CI).",
    },
    {
        "id": "docs",
        "label": "Docs / repo metadata",
        "description": "README, roadmap, contributing, changelog, build and provenance docs, Linux launcher docs, screenshots, licenses, and repo metadata.",
        "match": [
            "README.md",
            "ROADMAP.md",
            "CONTRIBUTING.md",
            "CHANGELOG.md",
            "LICENSE",
            "LICENSES.md",
            ".recomp.json",
            "docs/",
            "linux/",
            ".gitattributes",
            ".gitignore",
            "warriors-recomp/README.md",
            "warriors-recomp/.gitattributes",
            "warriors-recomp/.gitignore",
            "warriors-recomp/sdk/README.md",
            "warriors-recomp/sdk/LICENSE",
            "warriors-recomp/sdk/THIRD_PARTY.txt",
            "warriors-recomp/sdk/SDK_VERSION",
            "warriors-recomp/sdk/.gitattributes",
            "warriors-recomp/sdk/.gitignore",
            "warriors-recomp/sdk/tools/LLVM-LICENSE.txt",
        ],
        "coverage_scope": "non_runtime",
        "scope_note": "Not applicable to LLVM C++ line coverage: group is Markdown docs, screenshots/banners/media, licenses, and repository metadata.",
    },
]

ROADMAP_MILESTONES: list[dict[str, str]] = [
    {
        "id": "graphics-rendering",
        "label": "Graphics & Rendering",
        "status": "not_complete",
        "needle": "Graphics & Rendering",
        "note": "Not complete.",
    },
    {
        "id": "audio-fixes",
        "label": "Audio Fixes",
        "status": "not_complete",
        "needle": "Audio Fixes",
        "note": "Not complete.",
    },
    {
        "id": "code-coverage",
        "label": "100% Code Coverage",
        "status": "not_complete",
        "needle": "100% Code Coverage",
        "note": "Not complete.",
    },
    {
        "id": "native-playability",
        "label": "Native Playability",
        "status": "not_complete",
        "needle": "Native Playability",
        "note": "Not complete.",
    },
]

FORBIDDEN_EXTENSIONS = {
    ".iso", ".xbe", ".wad", ".bik", ".xwb", ".xsb", ".xcp",
    ".dll", ".exe", ".zip", ".7z", ".rar",
    ".obj", ".o", ".pdb", ".exp", ".lib", ".log", ".pyc",
}
FORBIDDEN_ROOT_DIRS = {
    "out", "assets", "generated", "hdd", "logs", "build", "dist",
    "private", "vendor", "shader_cache", "crashdumps", ".cache", ".tools",
    "__pycache__",
}
FORBIDDEN_SUBPATHS = (
    "warriors-recomp/out/",
    "warriors-recomp/assets/",
    "warriors-recomp/generated/",
    "warriors-recomp/build/",
    "warriors-recomp/compiler/work/",
    "warriors-recomp/logs/",
    "warriors-recomp/hdd/",
    "warriors-recomp/shader_cache/",
)
FORBIDDEN_NAMES = ("default.xbe", "warriors.dll", "warriors.exe")

# Patterns applied to every string in generated JSON. These catch leaked
# artifact paths/names without rejecting ordinary documentation words.
FORBIDDEN_JSON_PATTERNS = [
    re.compile(r"(?i)\bdefault\.xbe\b"),
    re.compile(r"(?i)\bwarriors\.(dll|exe)\b"),
    re.compile(r"(?i)\.(iso|xbe|wad|bik|xwb|xsb|xcp|dll|exe|zip|7z|rar)\b"),
    re.compile(
        r"(?i)(^|[/\\])(out|generated|hdd|logs|private|vendor|build|dist|"
        r"shader_cache|crashdumps|__pycache__)([/\\]|$)"
    ),
    re.compile(r"(?i)(^|/)assets/"),
    re.compile(r"(?i)compiler[/\\]work"),
]

SHA_RE = re.compile(r"^[0-9a-f]{40}$")
TAG_RE = re.compile(r"^[A-Za-z0-9][A-Za-z0-9._+-]*$")


class CoverageError(Exception):
    """Raised when repository metadata or generated data is invalid."""


def is_int(value: Any) -> bool:
    return isinstance(value, int) and not isinstance(value, bool)


def is_number(value: Any) -> bool:
    return isinstance(value, (int, float)) and not isinstance(value, bool)


def format_percent(percent: float) -> str:
    if abs(percent - round(percent)) < 1e-9:
        return f"{int(round(percent))}%"
    return f"{percent:.1f}%"


def run_git(root: Path, args: list[str], *, check: bool = True) -> subprocess.CompletedProcess[bytes]:
    proc = subprocess.run(
        ["git", *args],
        cwd=str(root),
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
    )
    if check and proc.returncode != 0:
        err = proc.stderr.decode("utf-8", "replace").strip()
        raise CoverageError(f"git {' '.join(args)} failed: {err}")
    return proc


def git_text(root: Path, args: list[str], *, check: bool = True) -> str:
    return run_git(root, args, check=check).stdout.decode("utf-8", "replace").strip()


def repo_root_default() -> Path:
    return Path(__file__).resolve().parent.parent


def tracked_paths(root: Path) -> list[str]:
    raw = run_git(root, ["ls-files", "-z"]).stdout
    parts = [p for p in raw.split(b"\0") if p]
    try:
        return [p.decode("utf-8") for p in parts]
    except UnicodeDecodeError as exc:
        raise CoverageError("git ls-files returned a non-UTF-8 path") from exc


def forbidden_path_reason(path: str) -> str | None:
    lower = path.lower()
    parts = lower.split("/")
    if any(part in ("", ".", "..") for part in parts):
        return "non-normalized path"
    name = parts[-1]
    if name in FORBIDDEN_NAMES:
        return "forbidden artifact name"
    suffix = Path(name).suffix.lower()
    if suffix in FORBIDDEN_EXTENSIONS:
        return f"forbidden extension {suffix}"
    if parts[0] in FORBIDDEN_ROOT_DIRS:
        return f"forbidden top-level directory {parts[0]}"
    for sub in FORBIDDEN_SUBPATHS:
        if lower.startswith(sub):
            return f"forbidden subpath {sub}"
    for segment in parts[:-1]:
        if segment in ("out", "generated", "hdd", "logs", "shader_cache", "crashdumps", "__pycache__", ".cache", ".tools"):
            return f"forbidden directory segment {segment}"
    if "compiler" in parts and "work" in parts:
        return "forbidden compiler/work path"
    return None


def read_tracked_file(root: Path, rel: str) -> bytes:
    path = root / rel
    if path.is_symlink():
        raise CoverageError(f"tracked path is a symlink: {rel}")
    resolved = path.resolve()
    try:
        resolved.relative_to(root.resolve())
    except ValueError as exc:
        raise CoverageError(f"tracked path escapes repository: {rel}") from exc
    if not path.is_file():
        raise CoverageError(f"tracked file is missing from the working tree: {rel}")
    return path.read_bytes()


def count_lines(data: bytes) -> tuple[bool, int]:
    binary = b"\0" in data
    if not binary:
        try:
            data.decode("utf-8")
        except UnicodeDecodeError:
            binary = True
    if binary:
        return True, 0
    return False, len(data.splitlines())


def module_for_path(path: str) -> str:
    for mod in MODULE_DEFS:
        for pattern in mod["match"]:
            if pattern.endswith("/"):
                if path.startswith(pattern):
                    return mod["id"]
            elif path == pattern:
                return mod["id"]
    return "other"


def parse_iso_date(value: str, field: str) -> dt.datetime:
    try:
        parsed = dt.datetime.fromisoformat(value.replace("Z", "+00:00"))
    except (TypeError, ValueError) as exc:
        raise CoverageError(f"{field} is not an ISO-8601 date: {value!r}") from exc
    if parsed.tzinfo is None:
        raise CoverageError(f"{field} must include a timezone: {value!r}")
    return parsed


def repo_slug(root: Path) -> str:
    env_slug = os.environ.get("GITHUB_REPOSITORY", "").strip()
    if re.fullmatch(r"[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+", env_slug):
        return env_slug
    remote = git_text(root, ["remote", "get-url", "origin"], check=False)
    match = re.search(r"github\.com[:/]([A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+?)(?:\.git)?$", remote)
    if match:
        return match.group(1)
    return DEFAULT_REPO_SLUG


def pages_url_for(slug: str) -> str:
    """Public URL of the coverage dashboard (staged under /coverage/ by the Pages workflow)."""
    owner, repo = slug.split("/", 1)
    return f"https://{owner.lower()}.github.io/{repo.lower()}/coverage/"


def collect_git_metadata(root: Path, slug: str) -> dict[str, Any]:
    sha = git_text(root, ["rev-parse", "HEAD"]).lower()
    if not SHA_RE.fullmatch(sha):
        raise CoverageError(f"unexpected HEAD SHA: {sha!r}")
    commit_date = git_text(root, ["show", "-s", "--format=%cI", "HEAD"])
    parse_iso_date(commit_date, "commit.date")

    branch = git_text(root, ["symbolic-ref", "--short", "-q", "HEAD"], check=False)
    env_ref = os.environ.get("GITHUB_REF_NAME", "").strip()
    env_ref_type = os.environ.get("GITHUB_REF_TYPE", "").strip()
    if env_ref:
        ref = env_ref
        ref_type = env_ref_type if env_ref_type in ("branch", "tag") else "branch"
    elif branch:
        ref = branch
        ref_type = "branch"
    else:
        ref = "detached"
        ref_type = "detached"

    tags_raw = git_text(root, ["tag", "--list", "--sort=v:refname"])
    all_tags = [t for t in tags_raw.splitlines() if t.strip()]
    for tag in all_tags:
        if not TAG_RE.fullmatch(tag):
            raise CoverageError(f"unexpected tag name: {tag!r}")
    at_head_raw = git_text(root, ["tag", "--points-at", "HEAD"])
    at_head = sorted(t for t in at_head_raw.splitlines() if t.strip())

    tag_dates: dict[str, str] = {}
    for tag in all_tags:
        date = git_text(root, ["log", "-1", "--format=%cI", tag])
        parse_iso_date(date, f"tag {tag} date")
        tag_dates[tag] = date

    return {
        "sha": sha,
        "short_sha": sha[:7],
        "date": commit_date,
        "ref": ref,
        "ref_type": ref_type,
        "commit_url": f"https://github.com/{slug}/commit/{sha}",
        "tags_at_head": at_head,
        "all_tags": all_tags,
        "tag_dates": tag_dates,
    }


def collect_releases(slug: str, offline: bool) -> dict[str, Any]:
    fallback = {"source": "untracked", "latest": None, "items": []}
    if offline or os.environ.get("COVERAGE_OFFLINE", "").strip() in ("1", "true", "yes"):
        return fallback
    token = (
        os.environ.get("COVERAGE_GITHUB_TOKEN")
        or os.environ.get("GITHUB_TOKEN")
        or os.environ.get("GH_TOKEN")
        or ""
    ).strip()
    url = f"https://api.github.com/repos/{slug}/releases?per_page=20"
    headers = {
        "Accept": "application/vnd.github+json",
        "User-Agent": "warriors-recomp-coverage-generator",
        "X-GitHub-Api-Version": "2022-11-28",
    }
    if token:
        headers["Authorization"] = f"Bearer {token}"
    try:
        req = urllib.request.Request(url, headers=headers)
        with urllib.request.urlopen(req, timeout=6) as resp:
            if resp.status != 200:
                return fallback
            payload = json.loads(resp.read().decode("utf-8"))
    except Exception:
        return fallback
    if not isinstance(payload, list):
        return fallback
    items: list[dict[str, Any]] = []
    for entry in payload:
        if not isinstance(entry, dict):
            continue
        tag_name = entry.get("tag_name")
        if not isinstance(tag_name, str) or not TAG_RE.fullmatch(tag_name):
            continue
        html_url = entry.get("html_url")
        if not isinstance(html_url, str) or not html_url.startswith(f"https://github.com/{slug}/releases/"):
            continue
        published_at = entry.get("published_at")
        if published_at is not None and not isinstance(published_at, str):
            published_at = None
        name = entry.get("name")
        if name is not None and not isinstance(name, str):
            name = None
        items.append(
            {
                "tag_name": tag_name,
                "name": name,
                "published_at": published_at,
                "html_url": html_url,
                "prerelease": bool(entry.get("prerelease", False)),
                "draft": bool(entry.get("draft", False)),
            }
        )
    items = [i for i in items if not i["draft"]]
    items.sort(key=lambda i: (i["published_at"] or "", i["tag_name"]), reverse=True)
    latest = items[0] if items else None
    return {"source": "github-api", "latest": latest, "items": items}


def load_manifest(
    root: Path,
    tracked: list[str],
    module_ids: set[str],
    module_scopes: dict[str, str] | None = None,
) -> tuple[bool, dict[str, Any] | None]:
    if MANIFEST_PATH not in tracked:
        return False, None
    raw = read_tracked_file(root, MANIFEST_PATH)
    try:
        manifest = json.loads(raw.decode("utf-8-sig"))
    except (UnicodeDecodeError, json.JSONDecodeError) as exc:
        raise CoverageError(f"{MANIFEST_PATH} is not valid UTF-8 JSON: {exc}") from exc
    if not isinstance(manifest, dict):
        raise CoverageError(f"{MANIFEST_PATH} must be a JSON object")
    if manifest.get("schema_version") != 1:
        raise CoverageError(f"{MANIFEST_PATH} schema_version must be 1")
    source = manifest.get("source")
    if not isinstance(source, str) or not source.strip():
        raise CoverageError(f"{MANIFEST_PATH} must include a non-empty source string")
    modules = manifest.get("modules")
    if not isinstance(modules, dict):
        raise CoverageError(f"{MANIFEST_PATH} must include a modules object")
    for module_id, entry in modules.items():
        if module_id not in module_ids:
            raise CoverageError(f"{MANIFEST_PATH} references unknown module id {module_id!r}")
        scope = (module_scopes or {}).get(module_id, "runtime")
        if scope in ("non_runtime", "other"):
            raise CoverageError(
                f"{MANIFEST_PATH} entry {module_id!r} is not a measurable runtime/tool module "
                f"(coverage_scope={scope!r})"
            )
        if not isinstance(entry, dict):
            raise CoverageError(f"{MANIFEST_PATH} entry {module_id!r} must be an object")
        status = entry.get("status")
        if status not in ("complete", "partial", "untracked"):
            raise CoverageError(f"{MANIFEST_PATH} entry {module_id!r} has invalid status {status!r}")
        if status == "untracked":
            if entry.get("covered_lines") is not None or entry.get("total_lines") is not None:
                raise CoverageError(f"{MANIFEST_PATH} untracked entry {module_id!r} must not carry counts")
            continue
        covered = entry.get("covered_lines")
        total = entry.get("total_lines")
        if not is_int(covered) or not is_int(total):
            raise CoverageError(f"{MANIFEST_PATH} entry {module_id!r} needs integer covered_lines and total_lines")
        if total <= 0 or covered < 0 or covered > total:
            raise CoverageError(f"{MANIFEST_PATH} entry {module_id!r} has invalid line counts")
        if status == "complete" and covered != total:
            raise CoverageError(f"{MANIFEST_PATH} entry {module_id!r} cannot be complete unless covered_lines == total_lines")
        if status == "partial" and covered >= total:
            raise CoverageError(f"{MANIFEST_PATH} entry {module_id!r} is partial but covered_lines >= total_lines")
        verified_at = entry.get("verified_at")
        if not isinstance(verified_at, str) or not SHA_RE.fullmatch(verified_at.lower()):
            raise CoverageError(f"{MANIFEST_PATH} entry {module_id!r} needs a 40-character verified_at commit SHA")
        method = entry.get("method")
        if not isinstance(method, str) or not method.strip():
            raise CoverageError(f"{MANIFEST_PATH} entry {module_id!r} needs a non-empty method string")
    return True, manifest


def parse_json_bytes(raw: bytes, label: str) -> Any:
    def reject_constant(value: str) -> Any:
        raise CoverageError(f"validation failed: non-finite JSON number in {label}: {value}")

    try:
        text = raw.decode("utf-8-sig")
    except UnicodeDecodeError as exc:
        raise CoverageError(f"{label} is not valid UTF-8: {exc}") from exc
    try:
        return json.loads(text, parse_constant=reject_constant)
    except json.JSONDecodeError as exc:
        raise CoverageError(f"malformed JSON in {label}: {exc}") from exc


def validate_recompilation_manifest(manifest: Any) -> None:
    _require(isinstance(manifest, dict), "recompilation manifest must be a JSON object")
    _require(
        set(manifest.keys()) == {"schema_version", "kind", "target", "stats", "provenance"},
        "recompilation manifest has missing or unexpected top-level fields",
    )
    _require(manifest["schema_version"] == 1, "recompilation manifest schema_version must be 1")
    _require(manifest["kind"] == RECOMPILATION_EXPECTED["kind"], "recompilation manifest kind mismatch")

    target = manifest["target"]
    _require(isinstance(target, dict), "recompilation manifest target must be an object")
    _require(set(target.keys()) == set(RECOMPILATION_EXPECTED["target"].keys()), "recompilation manifest target fields mismatch")
    for key, expected in RECOMPILATION_EXPECTED["target"].items():
        _require(isinstance(target.get(key), str) and target[key] == expected, f"recompilation manifest target.{key} mismatch")

    stats = manifest["stats"]
    _require(isinstance(stats, dict), "recompilation manifest stats must be an object")
    _require(set(stats.keys()) == set(RECOMPILATION_EXPECTED["stats"].keys()), "recompilation manifest stats fields mismatch")
    for key, expected in RECOMPILATION_EXPECTED["stats"].items():
        _require(is_int(stats.get(key)) and stats[key] == expected, f"recompilation manifest stats.{key} mismatch")
    _require(
        stats["traps_in_text"] + stats["traps_in_library_sections"] == stats["unimplemented_instruction_traps"],
        "recompilation manifest trap totals must add up",
    )

    provenance = manifest["provenance"]
    _require(isinstance(provenance, dict), "recompilation manifest provenance must be an object")
    _require(set(provenance.keys()) == {"snapshot", "sources", "notes"}, "recompilation manifest provenance fields mismatch")
    _require(isinstance(provenance["snapshot"], str) and provenance["snapshot"].strip() != "", "recompilation manifest provenance.snapshot must be non-empty")
    sources = provenance["sources"]
    _require(isinstance(sources, list) and len(sources) > 0, "recompilation manifest provenance.sources must be a non-empty list")
    for idx, source in enumerate(sources):
        _require(isinstance(source, str) and source.strip() != "", f"recompilation manifest provenance.sources[{idx}] must be non-empty")
    notes = provenance["notes"]
    _require(isinstance(notes, str) and notes.strip() != "", "recompilation manifest provenance.notes must be non-empty")
    _require("not a coverage percentage" in notes.lower(), "recompilation manifest provenance.notes must state it is not a coverage percentage")
    _scan_forbidden_strings(manifest, "recompilation-manifest")


def load_recompilation_manifest(root: Path, tracked: list[str]) -> dict[str, Any]:
    if RECOMPILATION_MANIFEST_PATH not in tracked:
        raise CoverageError(f"{RECOMPILATION_MANIFEST_PATH} is not tracked; a verified recompilation snapshot manifest is required")
    raw = read_tracked_file(root, RECOMPILATION_MANIFEST_PATH)
    manifest = parse_json_bytes(raw, RECOMPILATION_MANIFEST_PATH)
    validate_recompilation_manifest(manifest)
    return manifest


def build_recompilation_section(manifest: dict[str, Any]) -> dict[str, Any]:
    stats = manifest["stats"]
    return {
        "manifest_path": RECOMPILATION_MANIFEST_PATH,
        "kind": manifest["kind"],
        "target": manifest["target"],
        "stats": stats,
        "provenance": manifest["provenance"],
        "headline": f"Recompiled: {stats['mapped_functions']:,} functions mapped",
        "not_coverage": "Recompilation build statistics, not a coverage percentage.",
    }


def build_tracked_section(
    root: Path,
    tracked: list[str],
    manifest_tracked: bool,
    manifest: dict[str, Any] | None,
    recompiled_functions: int,
) -> tuple[dict[str, Any], dict[str, Any], dict[str, Any]]:
    for path in tracked:
        reason = forbidden_path_reason(path)
        if reason:
            raise CoverageError(f"tracked path is forbidden ({reason}): {path}")

    module_order: list[str] = []
    module_meta: dict[str, dict[str, Any]] = {}
    for mod in MODULE_DEFS:
        module_order.append(mod["id"])
        module_meta[mod["id"]] = {
            "id": mod["id"],
            "label": mod["label"],
            "description": mod["description"],
            "coverage_scope": mod["coverage_scope"],
            "scope_note": mod["scope_note"],
            "file_count": 0,
            "text_file_count": 0,
            "binary_file_count": 0,
            "line_count": 0,
        }

    total_files = 0
    total_text = 0
    total_binary = 0
    total_lines = 0
    for path in tracked:
        mod_id = module_for_path(path)
        if mod_id == "other":
            if "other" not in module_meta:
                module_order.append("other")
                module_meta["other"] = {
                    "id": "other",
                    "label": "Other tracked files",
                    "description": "Tracked files outside the named module groups.",
                    "coverage_scope": "other",
                    "scope_note": "Tracked files outside the named module groups; not measured.",
                    "file_count": 0,
                    "text_file_count": 0,
                    "binary_file_count": 0,
                    "line_count": 0,
                }
        data = read_tracked_file(root, path)
        binary, lines = count_lines(data)
        meta = module_meta[mod_id]
        meta["file_count"] += 1
        if binary:
            meta["binary_file_count"] += 1
            total_binary += 1
        else:
            meta["text_file_count"] += 1
            meta["line_count"] += lines
            total_text += 1
            total_lines += lines
        total_files += 1

    manifest_modules = (manifest or {}).get("modules", {}) if manifest_tracked else {}
    modules: list[dict[str, Any]] = []
    measured = 0
    measured_covered = 0
    measured_total = 0
    not_applicable = 0
    untracked = 0
    for mod_id in module_order:
        meta = module_meta[mod_id]
        if meta["file_count"] == 0:
            continue
        scope = meta["coverage_scope"]
        entry = manifest_modules.get(mod_id) if manifest_tracked else None
        if scope == "non_runtime":
            coverage = None
            status = "not_applicable"
            not_applicable += 1
        elif entry and entry.get("status") in ("partial", "complete"):
            covered = int(entry["covered_lines"])
            total = int(entry["total_lines"])
            percent = round((covered / total) * 100.0, 1)
            coverage = {
                "covered_lines": covered,
                "total_lines": total,
                "percent": percent,
                "verified_at": entry["verified_at"].lower(),
                "method": entry["method"].strip(),
            }
            status = entry["status"]
            measured += 1
            measured_covered += covered
            measured_total += total
        else:
            coverage = None
            status = "untracked"
            untracked += 1
        modules.append(
            {
                **meta,
                "coverage_status": status,
                "coverage": coverage,
            }
        )

    relevant_modules = [m for m in modules if m["coverage_scope"] != "non_runtime"]
    if not manifest_tracked or measured == 0:
        overall_status = "untracked"
    elif all(m["coverage_status"] == "complete" for m in relevant_modules):
        overall_status = "complete"
    else:
        overall_status = "partial"

    if manifest_tracked:
        note = (
            f"Coverage counts come from the committed {MANIFEST_PATH}; the percentage covers measured "
            f"code/tool modules only. {not_applicable} non-runtime groups are not applicable and "
            f"{untracked} {'module stays' if untracked == 1 else 'modules stay'} untracked."
            if measured
            else "A coverage manifest is tracked but has no measured module entries; coverage stays untracked. "
            f"{not_applicable} non-runtime groups are not applicable."
        )
    else:
        note = (
            "No per-library coverage manifest is tracked. Per-module coverage is "
            "reported as untracked; file and line counts are verified from git ls-files."
        )

    tracked_section = {
        "source": "git ls-files",
        "file_count": total_files,
        "text_file_count": total_text,
        "binary_file_count": total_binary,
        "line_count": total_lines,
        "modules": modules,
    }
    coverage_section = {
        "manifest_path": MANIFEST_PATH,
        "manifest_tracked": manifest_tracked,
        "status": overall_status,
        "modules_measured": measured,
        "modules_not_applicable": not_applicable,
        "modules_untracked": untracked,
        "modules_total": len(modules),
        "covered_lines": measured_covered if measured else None,
        "total_lines": measured_total if measured else None,
        "note": note,
    }
    modules_total = len(modules)
    recompiled_label = f"Recompiled: {recompiled_functions:,} functions mapped"
    if overall_status == "untracked":
        if manifest_tracked:
            untracked_note = (
                f"Recompiled code exists ({recompiled_functions:,} functions mapped); the tracked coverage manifest "
                "has no measured module entries. Percentage unavailable until measured entries are committed; "
                f"{not_applicable} non-runtime groups are not applicable."
            )
        else:
            untracked_note = (
                f"Recompiled code exists ({recompiled_functions:,} functions mapped); per-module measured coverage "
                "is not yet tracked. Percentage unavailable until a real manifest is committed; "
                f"{not_applicable} non-runtime groups are not applicable."
            )
        overall_section = {
            "status": "untracked",
            "percent": None,
            "covered_lines": None,
            "total_lines": None,
            "modules_tracked": 0,
            "modules_not_applicable": not_applicable,
            "modules_untracked": untracked,
            "modules_total": modules_total,
            "label": "Coverage measurement: untracked",
            "detail": "No measured coverage manifest committed",
            "note": untracked_note,
            "recompiled_label": recompiled_label,
            "headline": f"{recompiled_label} · Coverage measurement: untracked",
            "manifest_path": MANIFEST_PATH,
            "manifest_tracked": manifest_tracked,
            "svg_path": OVERALL_SVG_PATH,
        }
    else:
        percent = round((measured_covered / measured_total) * 100.0, 1)
        pct_text = format_percent(percent)
        label = f"{pct_text} complete" if overall_status == "complete" else f"{pct_text} measured"
        if overall_status == "complete":
            overall_note = (
                f"All tracked code/tool modules have complete measured entries in {MANIFEST_PATH}; "
                f"{not_applicable} non-runtime groups are not applicable."
            )
        else:
            overall_note = (
                f"Measured from {MANIFEST_PATH}; {measured} measured code/tool modules only; "
                f"{not_applicable} non-runtime groups not applicable, {untracked} untracked."
            )
        overall_section = {
            "status": overall_status,
            "percent": percent,
            "covered_lines": measured_covered,
            "total_lines": measured_total,
            "modules_tracked": measured,
            "modules_not_applicable": not_applicable,
            "modules_untracked": untracked,
            "modules_total": modules_total,
            "label": label,
            "detail": (
                f"{measured} of {modules_total} modules measured · "
                f"{measured_covered:,} / {measured_total:,} lines"
            ),
            "note": overall_note,
            "recompiled_label": recompiled_label,
            "headline": f"{recompiled_label} · Coverage measurement: {label}",
            "manifest_path": MANIFEST_PATH,
            "manifest_tracked": manifest_tracked,
            "svg_path": OVERALL_SVG_PATH,
        }
    return tracked_section, coverage_section, overall_section


def build_milestones(root: Path, tracked: list[str], git_meta: dict[str, Any], slug: str) -> list[dict[str, Any]]:
    milestones: list[dict[str, Any]] = []
    tags = git_meta["all_tags"]
    latest_tag = tags[-1] if tags else None
    for tag in tags:
        milestones.append(
            {
                "id": f"tag-{tag}",
                "label": tag,
                "status": "released",
                "date": git_meta["tag_dates"].get(tag),
                "source": "git-tag",
                "url": f"https://github.com/{slug}/releases/tag/{tag}",
                "note": "Latest release tag." if tag == latest_tag else "Released tag.",
            }
        )
    roadmap_text = ""
    if ROADMAP_PATH in tracked:
        roadmap_text = read_tracked_file(root, ROADMAP_PATH).decode("utf-8", "replace")
    roadmap_lower = roadmap_text.lower()
    for item in ROADMAP_MILESTONES:
        if item["needle"].lower() in roadmap_lower:
            milestones.append(
                {
                    "id": item["id"],
                    "label": item["label"],
                    "status": item["status"],
                    "date": None,
                    "source": ROADMAP_PATH,
                    "url": f"https://github.com/{slug}/blob/main/{ROADMAP_PATH}",
                    "note": item["note"],
                }
            )
    return milestones


def render_overall_svg(data: dict[str, Any]) -> str:
    overall = data["overall"]
    commit = data["commit"]
    status = overall["status"]
    percent = overall["percent"]
    headline = overall["headline"]
    detail = overall["detail"]
    note = overall["note"]
    accent = {"untracked": "#6f7b8a", "partial": "#1e5f8a", "complete": "#1c6b49"}[status]
    w, h = OVERALL_SVG_WIDTH, OVERALL_SVG_HEIGHT
    bx, by, bw, bh = OVERALL_BAR_X, OVERALL_BAR_Y, OVERALL_BAR_W, OVERALL_BAR_H
    mono = "ui-monospace, 'Cascadia Mono', Consolas, monospace"
    serif = "'Iowan Old Style', 'Palatino Linotype', Palatino, Georgia, serif"
    sans = "ui-sans-serif, system-ui, -apple-system, 'Segoe UI', Roboto, Arial, sans-serif"
    parts = [
        f'<svg xmlns="http://www.w3.org/2000/svg" width="{w}" height="{h}" viewBox="0 0 {w} {h}" role="img" aria-labelledby="overall-title overall-desc">',
        f'  <title id="overall-title">Recompilation and coverage: {xml_escape(headline)} \u2014 {xml_escape(detail)}</title>',
        f'  <desc id="overall-desc">{xml_escape(note)}</desc>',
        "  <defs>",
        '    <pattern id="overall-hatch-pattern" patternUnits="userSpaceOnUse" width="8" height="8" patternTransform="rotate(45)">',
        '      <rect width="8" height="8" fill="#e3e7ec"/>',
        '      <line x1="0" y1="0" x2="0" y2="8" stroke="#aeb7c2" stroke-width="2"/>',
        "    </pattern>",
        "  </defs>",
        f'  <rect x="0.5" y="0.5" width="{w - 1}" height="{h - 1}" rx="10" fill="#fbfaf6" stroke="#d6d0c2"/>',
        f'  <rect x="1" y="1" width="5" height="{h - 2}" rx="2" fill="{accent}"/>',
        f'  <text x="24" y="24" font-family="{mono}" font-size="10" letter-spacing="1.2" fill="#5c6877">RECOMPILATION &amp; COVERAGE</text>',
        f'  <text x="{w - 24}" y="24" text-anchor="end" font-family="{mono}" font-size="11" fill="#33404f">{xml_escape(detail)}</text>',
        f'  <text x="{w - 24}" y="42" text-anchor="end" font-family="{mono}" font-size="10" fill="#5c6877">commit {xml_escape(commit["short_sha"])}</text>',
        f'  <text x="24" y="66" font-family="{serif}" font-size="17" font-weight="600" fill="#1b2430">{xml_escape(headline)}</text>',
        f'  <rect id="overall-track" x="{bx}" y="{by}" width="{bw}" height="{bh}" rx="8" fill="#e7e2d6" stroke="#d6d0c2"/>',
    ]
    if status == "untracked":
        parts.append(f'  <rect id="overall-hatch" x="{bx}" y="{by}" width="{bw}" height="{bh}" rx="8" fill="url(#overall-hatch-pattern)"/>')
    else:
        fill_w = round(bw * float(percent) / 100.0, 2)
        parts.append(f'  <rect id="overall-fill" x="{bx}" y="{by}" width="{fill_w}" height="{bh}" rx="8" fill="{accent}"/>')
    parts.append(
        f'  <text x="24" y="113" font-family="{sans}" font-size="10" fill="#5c6877">{xml_escape(note)}</text>'
    )
    parts.append("</svg>")
    return "\n".join(parts) + "\n"


def generate(root: Path, *, offline: bool = False) -> dict[str, Any]:
    root = root.resolve()
    tracked = tracked_paths(root)
    slug = repo_slug(root)
    git_meta = collect_git_metadata(root, slug)
    releases = collect_releases(slug, offline)

    module_ids = {m["id"] for m in MODULE_DEFS}
    module_scopes = {m["id"]: m["coverage_scope"] for m in MODULE_DEFS}
    manifest_tracked, manifest = load_manifest(root, tracked, module_ids, module_scopes)
    recompilation_manifest = load_recompilation_manifest(root, tracked)
    recompilation_section = build_recompilation_section(recompilation_manifest)
    tracked_section, coverage_section, overall_section = build_tracked_section(
        root,
        tracked,
        manifest_tracked,
        manifest,
        recompilation_manifest["stats"]["mapped_functions"],
    )
    milestones = build_milestones(root, tracked, git_meta, slug)

    data: dict[str, Any] = {
        "schema_version": SCHEMA_VERSION,
        "generated_by": "scripts/generate_coverage_dashboard.py",
        "project": {
            "name": "The Warriors Recomp",
            "repo": slug,
            "repo_url": f"https://github.com/{slug}",
            "pages_url": pages_url_for(slug),
            "target": "EUR + USA Xbox (Title ID 5454009B)",
            "license": "MIT",
        },
        "commit": {
            "sha": git_meta["sha"],
            "short_sha": git_meta["short_sha"],
            "date": git_meta["date"],
            "ref": git_meta["ref"],
            "ref_type": git_meta["ref_type"],
            "commit_url": git_meta["commit_url"],
        },
        "tags": {
            "latest": git_meta["all_tags"][-1] if git_meta["all_tags"] else None,
            "at_head": git_meta["tags_at_head"],
            "all": git_meta["all_tags"],
        },
        "releases": releases,
        "tracked": tracked_section,
        "coverage": coverage_section,
        "recompilation": recompilation_section,
        "overall": overall_section,
        "milestones": milestones,
        "rules": {
            "stub_noop_rule": STUB_NOOP_RULE,
            "coverage_rule": (
                "Coverage is untracked unless a committed manifest supplies measured LLVM line counts "
                "for a runtime or tool module. Non-runtime groups (docs, config, dashboard/CI) are "
                "marked not applicable and never counted. Missing coverage is never rendered as 0% or "
                "100%; complete requires covered_lines == total_lines for every code/tool module."
            ),
        },
    }
    validate_data(data)
    return data


def _require(condition: bool, message: str) -> None:
    if not condition:
        raise CoverageError(f"validation failed: {message}")


def _scan_forbidden_strings(value: Any, path: str) -> None:
    if isinstance(value, str):
        for pattern in FORBIDDEN_JSON_PATTERNS:
            if pattern.search(value):
                raise CoverageError(f"validation failed: forbidden artifact/path pattern in {path}: {value!r}")
    elif isinstance(value, dict):
        for key, item in value.items():
            _require(isinstance(key, str) and key != "", f"non-string or empty key at {path}")
            _scan_forbidden_strings(key, f"{path}.<key>")
            _scan_forbidden_strings(item, f"{path}.{key}")
    elif isinstance(value, list):
        for idx, item in enumerate(value):
            _scan_forbidden_strings(item, f"{path}[{idx}]")


def _validate_coverage_entry(entry: Any, where: str) -> tuple[int, int]:
    _require(isinstance(entry, dict), f"{where} must be an object or null")
    for key in ("covered_lines", "total_lines", "percent", "verified_at", "method"):
        _require(key in entry, f"{where} missing {key}")
    covered = entry["covered_lines"]
    total = entry["total_lines"]
    percent = entry["percent"]
    _require(is_int(covered) and covered >= 0, f"{where}.covered_lines must be a non-negative integer")
    _require(is_int(total) and total > 0, f"{where}.total_lines must be a positive integer")
    _require(covered <= total, f"{where}.covered_lines cannot exceed total_lines")
    _require(is_number(percent) and 0.0 <= float(percent) <= 100.0, f"{where}.percent out of range")
    expected = round((covered / total) * 100.0, 1)
    _require(abs(float(percent) - expected) < 0.05, f"{where}.percent does not match covered_lines/total_lines")
    _require(isinstance(entry["verified_at"], str) and SHA_RE.fullmatch(entry["verified_at"]), f"{where}.verified_at must be a 40-char SHA")
    _require(isinstance(entry["method"], str) and entry["method"].strip() != "", f"{where}.method must be non-empty")
    return covered, total


def validate_data(data: Any) -> None:
    _require(isinstance(data, dict), "top-level JSON must be an object")
    _require(data.get("schema_version") == SCHEMA_VERSION, f"schema_version must be {SCHEMA_VERSION}")
    _require(data.get("generated_by") == "scripts/generate_coverage_dashboard.py", "generated_by mismatch")
    _scan_forbidden_strings(data, "$")

    project = data.get("project")
    _require(isinstance(project, dict), "project must be an object")
    for key in ("name", "repo", "repo_url", "pages_url", "target", "license"):
        _require(isinstance(project.get(key), str) and project[key].strip() != "", f"project.{key} must be a non-empty string")
    _require(re.fullmatch(r"[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+", project["repo"]) is not None, "project.repo must be owner/name")
    _require(project["repo_url"] == f"https://github.com/{project['repo']}", "project.repo_url mismatch")
    _require(project["pages_url"].startswith("https://") and project["pages_url"].endswith("/"), "project.pages_url must be an https URL ending in /")

    commit = data.get("commit")
    _require(isinstance(commit, dict), "commit must be an object")
    for key in ("sha", "short_sha", "date", "ref", "ref_type", "commit_url"):
        _require(isinstance(commit.get(key), str) and commit[key].strip() != "", f"commit.{key} must be a non-empty string")
    _require(SHA_RE.fullmatch(commit["sha"]) is not None, "commit.sha must be 40 lowercase hex characters")
    _require(commit["short_sha"] == commit["sha"][:7], "commit.short_sha must match commit.sha")
    parse_iso_date(commit["date"], "commit.date")
    _require(commit["ref_type"] in ("branch", "tag", "detached"), "commit.ref_type is invalid")
    _require(commit["commit_url"] == f"https://github.com/{project['repo']}/commit/{commit['sha']}", "commit.commit_url mismatch")

    tags = data.get("tags")
    _require(isinstance(tags, dict), "tags must be an object")
    _require("latest" in tags and "at_head" in tags and "all" in tags, "tags missing required fields")
    _require(isinstance(tags["all"], list) and all(isinstance(t, str) and TAG_RE.fullmatch(t) for t in tags["all"]), "tags.all must be a list of tag names")
    _require(isinstance(tags["at_head"], list) and all(isinstance(t, str) and TAG_RE.fullmatch(t) for t in tags["at_head"]), "tags.at_head must be a list of tag names")
    _require(tags["latest"] is None or (isinstance(tags["latest"], str) and tags["latest"] in tags["all"]), "tags.latest must be null or in tags.all")
    _require(all(t in tags["all"] for t in tags["at_head"]), "tags.at_head entries must be in tags.all")

    releases = data.get("releases")
    _require(isinstance(releases, dict), "releases must be an object")
    _require(releases.get("source") in ("github-api", "untracked"), "releases.source must be github-api or untracked")
    _require(isinstance(releases.get("items"), list), "releases.items must be a list")
    if releases["source"] == "untracked":
        _require(releases.get("latest") is None, "untracked releases.latest must be null")
        _require(releases["items"] == [], "untracked releases.items must be empty")
    else:
        for idx, item in enumerate(releases["items"]):
            _require(isinstance(item, dict), f"releases.items[{idx}] must be an object")
            _require(isinstance(item.get("tag_name"), str) and TAG_RE.fullmatch(item["tag_name"]) is not None, f"releases.items[{idx}].tag_name invalid")
            _require(isinstance(item.get("html_url"), str) and item["html_url"].startswith(f"https://github.com/{project['repo']}/releases/"), f"releases.items[{idx}].html_url invalid")
            _require(isinstance(item.get("prerelease"), bool) and isinstance(item.get("draft"), bool), f"releases.items[{idx}] flags must be booleans")
            _require(item["published_at"] is None or isinstance(item["published_at"], str), f"releases.items[{idx}].published_at invalid")
            _require(item["name"] is None or isinstance(item["name"], str), f"releases.items[{idx}].name invalid")
        latest = releases.get("latest")
        _require(latest is None or latest in releases["items"], "releases.latest must be null or one of releases.items")

    tracked = data.get("tracked")
    _require(isinstance(tracked, dict), "tracked must be an object")
    _require(tracked.get("source") == "git ls-files", "tracked.source must be git ls-files")
    for key in ("file_count", "text_file_count", "binary_file_count", "line_count"):
        _require(is_int(tracked.get(key)) and tracked[key] >= 0, f"tracked.{key} must be a non-negative integer")
    _require(tracked["text_file_count"] + tracked["binary_file_count"] == tracked["file_count"], "tracked text+binary counts must equal file_count")
    modules = tracked.get("modules")
    _require(isinstance(modules, list) and len(modules) > 0, "tracked.modules must be a non-empty list")

    seen_ids: set[str] = set()
    sum_files = 0
    sum_text = 0
    sum_binary = 0
    sum_lines = 0
    measured = 0
    not_applicable = 0
    untracked = 0
    measured_covered = 0
    measured_total = 0
    for idx, mod in enumerate(modules):
        where = f"tracked.modules[{idx}]"
        _require(isinstance(mod, dict), f"{where} must be an object")
        for key in ("id", "label", "description", "coverage_scope", "scope_note"):
            _require(isinstance(mod.get(key), str) and mod[key].strip() != "", f"{where}.{key} must be a non-empty string")
        _require(re.fullmatch(r"[a-z0-9-]+", mod["id"]) is not None, f"{where}.id must be lowercase slug")
        _require(mod["id"] not in seen_ids, f"duplicate module id {mod['id']!r}")
        seen_ids.add(mod["id"])
        for key in ("file_count", "text_file_count", "binary_file_count", "line_count"):
            _require(is_int(mod.get(key)) and mod[key] >= 0, f"{where}.{key} must be a non-negative integer")
        _require(mod["file_count"] > 0, f"{where}.file_count must be positive")
        _require(mod["text_file_count"] + mod["binary_file_count"] == mod["file_count"], f"{where} text+binary counts must equal file_count")
        _require(mod["coverage_scope"] in ("runtime", "tool", "non_runtime", "other"), f"{where}.coverage_scope invalid")
        _require(mod.get("coverage_status") in ("untracked", "not_applicable", "partial", "complete"), f"{where}.coverage_status invalid")
        _require("coverage" in mod, f"{where} missing coverage")
        scope = mod["coverage_scope"]
        status = mod["coverage_status"]
        if scope == "non_runtime":
            _require(status == "not_applicable", f"{where} non-runtime module must have coverage_status not_applicable")
            _require(mod["coverage"] is None, f"{where}.coverage must be null when not_applicable")
            not_applicable += 1
        elif scope == "other":
            _require(status == "untracked", f"{where} other module must have coverage_status untracked")
            _require(mod["coverage"] is None, f"{where}.coverage must be null when untracked")
            untracked += 1
        elif status == "untracked":
            _require(mod["coverage"] is None, f"{where}.coverage must be null when untracked")
            untracked += 1
        else:
            _require(status in ("partial", "complete"), f"{where}.coverage_status invalid for code/tool module")
            covered, total = _validate_coverage_entry(mod["coverage"], f"{where}.coverage")
            if status == "complete":
                _require(covered == total, f"{where} complete requires covered_lines == total_lines")
            else:
                _require(covered < total, f"{where} partial requires covered_lines < total_lines")
            measured += 1
            measured_covered += covered
            measured_total += total
        sum_files += mod["file_count"]
        sum_text += mod["text_file_count"]
        sum_binary += mod["binary_file_count"]
        sum_lines += mod["line_count"]

    _require(sum_files == tracked["file_count"], "module file counts must sum to tracked.file_count")
    _require(sum_text == tracked["text_file_count"], "module text counts must sum to tracked.text_file_count")
    _require(sum_binary == tracked["binary_file_count"], "module binary counts must sum to tracked.binary_file_count")
    _require(sum_lines == tracked["line_count"], "module line counts must sum to tracked.line_count")

    coverage = data.get("coverage")
    _require(isinstance(coverage, dict), "coverage must be an object")
    _require(coverage.get("manifest_path") == MANIFEST_PATH, "coverage.manifest_path mismatch")
    _require(isinstance(coverage.get("manifest_tracked"), bool), "coverage.manifest_tracked must be boolean")
    _require(coverage.get("status") in ("untracked", "partial", "complete"), "coverage.status invalid")
    _require(is_int(coverage.get("modules_measured")) and coverage["modules_measured"] == measured, "coverage.modules_measured mismatch")
    _require(is_int(coverage.get("modules_not_applicable")) and coverage["modules_not_applicable"] == not_applicable, "coverage.modules_not_applicable mismatch")
    _require(is_int(coverage.get("modules_untracked")) and coverage["modules_untracked"] == untracked, "coverage.modules_untracked mismatch")
    _require(is_int(coverage.get("modules_total")) and coverage["modules_total"] == len(modules), "coverage.modules_total mismatch")
    _require(measured + not_applicable + untracked == len(modules), "coverage module category counts must sum to modules_total")
    _require(isinstance(coverage.get("note"), str) and coverage["note"].strip() != "", "coverage.note must be non-empty")
    relevant_modules = [m for m in modules if m["coverage_scope"] != "non_runtime"]
    if not coverage["manifest_tracked"]:
        _require(coverage["status"] == "untracked", "coverage.status must be untracked without a manifest")
        _require(measured == 0, "no module may be measured without a manifest")
        _require(coverage.get("covered_lines") is None and coverage.get("total_lines") is None, "coverage line totals must be null when untracked")
    else:
        if measured == 0:
            _require(coverage["status"] == "untracked", "coverage.status must be untracked when no module is measured")
            _require(coverage.get("covered_lines") is None and coverage.get("total_lines") is None, "coverage line totals must be null when unmeasured")
        else:
            _require(coverage.get("covered_lines") == measured_covered, "coverage.covered_lines mismatch")
            _require(coverage.get("total_lines") == measured_total, "coverage.total_lines mismatch")
            _require(not any(m["coverage_status"] == "not_applicable" for m in relevant_modules), "code/tool module cannot be not_applicable")
            if relevant_modules and all(m["coverage_status"] == "complete" for m in relevant_modules):
                _require(coverage["status"] == "complete", "coverage.status must be complete when all code/tool modules are complete")
            else:
                _require(coverage["status"] == "partial", "coverage.status must be partial when any code/tool module is partial or untracked")

    recompilation = data.get("recompilation")
    _require(isinstance(recompilation, dict), "recompilation must be an object")
    _require(
        set(recompilation.keys()) == {"manifest_path", "kind", "target", "stats", "provenance", "headline", "not_coverage"},
        "recompilation fields mismatch",
    )
    _require(recompilation["manifest_path"] == RECOMPILATION_MANIFEST_PATH, "recompilation.manifest_path mismatch")
    _require(recompilation["kind"] == RECOMPILATION_EXPECTED["kind"], "recompilation.kind mismatch")
    _require(isinstance(recompilation["target"], dict) and set(recompilation["target"].keys()) == set(RECOMPILATION_EXPECTED["target"].keys()), "recompilation.target fields mismatch")
    for key, expected in RECOMPILATION_EXPECTED["target"].items():
        _require(isinstance(recompilation["target"].get(key), str) and recompilation["target"][key] == expected, f"recompilation.target.{key} mismatch")
    _require(isinstance(recompilation["stats"], dict) and set(recompilation["stats"].keys()) == set(RECOMPILATION_EXPECTED["stats"].keys()), "recompilation.stats fields mismatch")
    for key, expected in RECOMPILATION_EXPECTED["stats"].items():
        _require(is_int(recompilation["stats"].get(key)) and recompilation["stats"][key] == expected, f"recompilation.stats.{key} mismatch")
    provenance = recompilation["provenance"]
    _require(isinstance(provenance, dict) and set(provenance.keys()) == {"snapshot", "sources", "notes"}, "recompilation.provenance fields mismatch")
    _require(isinstance(provenance["snapshot"], str) and provenance["snapshot"].strip() != "", "recompilation.provenance.snapshot must be non-empty")
    _require(isinstance(provenance["sources"], list) and len(provenance["sources"]) > 0 and all(isinstance(s, str) and s.strip() != "" for s in provenance["sources"]), "recompilation.provenance.sources must be a non-empty list of strings")
    _require(isinstance(provenance["notes"], str) and "not a coverage percentage" in provenance["notes"].lower(), "recompilation.provenance.notes must state it is not a coverage percentage")
    mapped_functions = recompilation["stats"]["mapped_functions"]
    recompiled_label = f"Recompiled: {mapped_functions:,} functions mapped"
    _require(recompilation["headline"] == recompiled_label, "recompilation.headline mismatch")
    _require(recompilation["not_coverage"] == "Recompilation build statistics, not a coverage percentage.", "recompilation.not_coverage mismatch")

    overall = data.get("overall")
    _require(isinstance(overall, dict), "overall must be an object")
    for key in (
        "status", "percent", "covered_lines", "total_lines", "modules_tracked",
        "modules_not_applicable", "modules_untracked",
        "modules_total", "label", "detail", "note", "recompiled_label", "headline",
        "manifest_path", "manifest_tracked", "svg_path",
    ):
        _require(key in overall, f"overall missing {key}")
    _require(overall["status"] == coverage["status"], "overall.status must match coverage.status")
    _require(overall["manifest_path"] == MANIFEST_PATH, "overall.manifest_path mismatch")
    _require(overall["manifest_tracked"] == coverage["manifest_tracked"], "overall.manifest_tracked mismatch")
    _require(overall["svg_path"] == OVERALL_SVG_PATH, "overall.svg_path mismatch")
    _require(is_int(overall["modules_tracked"]) and overall["modules_tracked"] == measured, "overall.modules_tracked mismatch")
    _require(is_int(overall["modules_not_applicable"]) and overall["modules_not_applicable"] == not_applicable, "overall.modules_not_applicable mismatch")
    _require(is_int(overall["modules_untracked"]) and overall["modules_untracked"] == untracked, "overall.modules_untracked mismatch")
    _require(is_int(overall["modules_total"]) and overall["modules_total"] == len(modules), "overall.modules_total mismatch")
    for key in ("label", "detail", "note", "recompiled_label", "headline"):
        _require(isinstance(overall[key], str) and overall[key].strip() != "", f"overall.{key} must be a non-empty string")
    _require(overall["recompiled_label"] == recompiled_label, "overall.recompiled_label mismatch")
    if overall["status"] == "untracked":
        _require(overall["percent"] is None, "overall.percent must be null when untracked")
        _require(overall["covered_lines"] is None and overall["total_lines"] is None, "overall line totals must be null when untracked")
        _require(overall["modules_tracked"] == 0, "overall.modules_tracked must be 0 when untracked")
        _require(overall["label"] == "Coverage measurement: untracked", "overall.label mismatch when untracked")
        _require(overall["detail"] == "No measured coverage manifest committed", "overall.detail mismatch when untracked")
        expected_note = (
            f"Recompiled code exists ({mapped_functions:,} functions mapped); the tracked coverage manifest has no measured module entries. Percentage unavailable until measured entries are committed; {not_applicable} non-runtime groups are not applicable."
            if coverage["manifest_tracked"]
            else f"Recompiled code exists ({mapped_functions:,} functions mapped); per-module measured coverage is not yet tracked. Percentage unavailable until a real manifest is committed; {not_applicable} non-runtime groups are not applicable."
        )
        _require(overall["note"] == expected_note, "overall.note mismatch when untracked")
        _require(overall["headline"] == f"{recompiled_label} \u00b7 Coverage measurement: untracked", "overall.headline mismatch when untracked")
    else:
        _require(is_number(overall["percent"]) and 0.0 <= float(overall["percent"]) <= 100.0, "overall.percent out of range")
        expected_percent = round((measured_covered / measured_total) * 100.0, 1)
        _require(abs(float(overall["percent"]) - expected_percent) < 0.05, "overall.percent mismatch")
        _require(overall["covered_lines"] == measured_covered and overall["total_lines"] == measured_total, "overall line totals mismatch")
        pct_text = format_percent(float(overall["percent"]))
        expected_label = f"{pct_text} complete" if overall["status"] == "complete" else f"{pct_text} measured"
        _require(overall["label"] == expected_label, "overall.label mismatch")
        expected_detail = f"{measured} of {len(modules)} modules measured \u00b7 {measured_covered:,} / {measured_total:,} lines"
        _require(overall["detail"] == expected_detail, "overall.detail mismatch")
        expected_note = (
            f"All tracked code/tool modules have complete measured entries in {MANIFEST_PATH}; {not_applicable} non-runtime groups are not applicable."
            if overall["status"] == "complete"
            else f"Measured from {MANIFEST_PATH}; {measured} measured code/tool modules only; {not_applicable} non-runtime groups not applicable, {untracked} untracked."
        )
        _require(overall["note"] == expected_note, "overall.note mismatch")
        _require(overall["headline"] == f"{recompiled_label} \u00b7 Coverage measurement: {expected_label}", "overall.headline mismatch")

    milestones = data.get("milestones")
    _require(isinstance(milestones, list) and len(milestones) > 0, "milestones must be a non-empty list")
    seen_milestones: set[str] = set()
    for idx, ms in enumerate(milestones):
        where = f"milestones[{idx}]"
        _require(isinstance(ms, dict), f"{where} must be an object")
        for key in ("id", "label", "status", "source", "url", "note"):
            _require(isinstance(ms.get(key), str) and ms[key].strip() != "", f"{where}.{key} must be a non-empty string")
        _require(ms["id"] not in seen_milestones, f"duplicate milestone id {ms['id']!r}")
        seen_milestones.add(ms["id"])
        _require(ms["status"] in ("released", "in_progress", "not_complete"), f"{where}.status invalid")
        _require(ms["source"] in ("git-tag", ROADMAP_PATH), f"{where}.source invalid")
        _require(ms["url"].startswith(f"https://github.com/{project['repo']}/"), f"{where}.url must point at the repository")
        if ms["status"] == "released":
            _require(ms["source"] == "git-tag", f"{where} released milestone must come from a git tag")
            _require(isinstance(ms.get("date"), str), f"{where}.date must be set for released milestones")
            parse_iso_date(ms["date"], f"{where}.date")
        else:
            _require(ms["source"] == ROADMAP_PATH, f"{where} non-released milestone must cite {ROADMAP_PATH}")
            _require(ms.get("date") is None, f"{where}.date must be null for non-released milestones")

    rules = data.get("rules")
    _require(isinstance(rules, dict), "rules must be an object")
    _require(rules.get("stub_noop_rule") == STUB_NOOP_RULE, "rules.stub_noop_rule mismatch")
    _require(isinstance(rules.get("coverage_rule"), str) and rules["coverage_rule"].strip() != "", "rules.coverage_rule must be non-empty")


def validate_overall_svg(path: Path, data: dict[str, Any]) -> None:
    try:
        raw = path.read_text(encoding="utf-8")
    except OSError as exc:
        raise CoverageError(f"cannot read {path}: {exc}") from exc
    for pattern in FORBIDDEN_JSON_PATTERNS:
        if pattern.search(raw):
            raise CoverageError(f"validation failed: forbidden artifact/path pattern in {path}")
    try:
        root = ET.fromstring(raw)
    except ET.ParseError as exc:
        raise CoverageError(f"validation failed: malformed SVG in {path}: {exc}") from exc
    _require(root.tag.endswith("svg"), f"{path} root element must be svg")
    overall = data["overall"]
    commit = data["commit"]
    text_all = " ".join(t.strip() for t in root.itertext() if t and t.strip())
    for needle in (overall["headline"], overall["detail"], overall["note"], f"commit {commit['short_sha']}"):
        _require(needle in text_all, f"{path} missing expected text: {needle!r}")
    ids = {elem.get("id"): elem for elem in root.iter() if elem.get("id")}
    _require("overall-track" in ids, f"{path} missing overall-track")
    if overall["status"] == "untracked":
        _require("overall-fill" not in ids, f"{path} must not contain a fill bar when coverage is untracked")
        _require("overall-hatch" in ids, f"{path} must contain a hatched empty bar when coverage is untracked")
        _require("%" not in text_all, f"{path} must not show a percentage when coverage is untracked")
    else:
        _require("overall-fill" in ids, f"{path} missing overall-fill for measured coverage")
        _require("overall-hatch" not in ids, f"{path} must not show the untracked hatch when coverage is measured")
        expected_w = round(OVERALL_BAR_W * float(overall["percent"]) / 100.0, 2)
        actual_raw = ids["overall-fill"].get("width")
        try:
            actual_w = float(actual_raw) if actual_raw is not None else None
        except ValueError:
            actual_w = None
        _require(actual_w is not None and abs(actual_w - expected_w) < 0.05, f"{path} fill width does not match overall.percent")
        _require(format_percent(float(overall["percent"])) in text_all, f"{path} missing percent label")


def validate_against_repo(root: Path, data: dict[str, Any]) -> None:
    root = root.resolve()
    tracked = tracked_paths(root)
    for path in tracked:
        reason = forbidden_path_reason(path)
        _require(reason is None, f"tracked path is forbidden ({reason}): {path}")
    tracked_section = data["tracked"]
    _require(tracked_section["file_count"] == len(tracked), f"tracked.file_count {tracked_section['file_count']} != git ls-files count {len(tracked)}")
    module_ids = {m["id"] for m in MODULE_DEFS}
    counts: dict[str, int] = {}
    for path in tracked:
        mod_id = module_for_path(path)
        if mod_id == "other":
            _require("other" in {m["id"] for m in tracked_section["modules"]}, "unmatched tracked files exist but no 'other' module is present")
        else:
            _require(mod_id in module_ids, f"unknown module id {mod_id}")
        counts[mod_id] = counts.get(mod_id, 0) + 1
    for mod in tracked_section["modules"]:
        _require(mod["file_count"] == counts.get(mod["id"], 0), f"module {mod['id']} file_count does not match git ls-files")


def load_json_strict(path: Path) -> Any:
    def reject_constant(value: str) -> Any:
        raise CoverageError(f"validation failed: non-finite JSON number {value}")

    try:
        raw = path.read_text(encoding="utf-8")
    except OSError as exc:
        raise CoverageError(f"cannot read {path}: {exc}") from exc
    try:
        return json.loads(raw, parse_constant=reject_constant)
    except json.JSONDecodeError as exc:
        raise CoverageError(f"malformed JSON in {path}: {exc}") from exc


def write_text_atomic(path: Path, text: str, *, prefix: str, suffix: str) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    fd, tmp_name = tempfile.mkstemp(prefix=prefix, suffix=suffix, dir=str(path.parent))
    try:
        with os.fdopen(fd, "w", encoding="utf-8", newline="\n") as handle:
            handle.write(text)
        os.replace(tmp_name, path)
    except Exception:
        try:
            os.unlink(tmp_name)
        except OSError:
            pass
        raise


def write_json(path: Path, data: dict[str, Any]) -> None:
    text = json.dumps(data, indent=2, ensure_ascii=False) + "\n"
    write_text_atomic(path, text, prefix=".coverage-", suffix=".json")


def write_svg(path: Path, text: str) -> None:
    write_text_atomic(path, text, prefix=".overall-", suffix=".svg")


def resolve_path(root: Path, value: str | None, default: Path) -> Path:
    if value is None:
        return default
    path = Path(value)
    return path if path.is_absolute() else root / path


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Generate or validate coverage dashboard data from tracked repository metadata.")
    parser.add_argument("--repo-root", default=None, help="Repository root (default: parent of scripts/)")
    parser.add_argument("--out", default="docs/dashboard/data/coverage.json", help="Output JSON path relative to repo root")
    parser.add_argument("--svg", default=None, help="Output SVG path relative to repo root (default: overall-progress.svg beside --out)")
    parser.add_argument("--validate", metavar="PATH", default=None, help="Validate an existing JSON file instead of generating")
    parser.add_argument("--against-repo", action="store_true", help="With --validate, also compare counts against git ls-files")
    parser.add_argument("--offline", action="store_true", help="Skip the optional GitHub Releases lookup")
    args = parser.parse_args(argv)

    root = Path(args.repo_root).resolve() if args.repo_root else repo_root_default()
    try:
        if args.validate:
            data_path = resolve_path(root, args.validate, root / "docs/dashboard/data/coverage.json")
            data = load_json_strict(data_path)
            validate_data(data)
            svg_path = resolve_path(root, args.svg, data_path.parent / "overall-progress.svg")
            validate_overall_svg(svg_path, data)
            if args.against_repo:
                validate_against_repo(root, data)
            tracked = data["tracked"]
            overall = data["overall"]
            print(
                "coverage data OK: "
                f"commit={data['commit']['short_sha']} files={tracked['file_count']} "
                f"lines={tracked['line_count']} modules={len(tracked['modules'])} "
                f"coverage={overall['status']} overall={overall['label']!r} "
                f"svg={svg_path}"
            )
            return 0

        data = generate(root, offline=args.offline)
        out_path = resolve_path(root, args.out, root / "docs/dashboard/data/coverage.json")
        svg_path = resolve_path(root, args.svg, out_path.parent / "overall-progress.svg")
        write_json(out_path, data)
        write_svg(svg_path, render_overall_svg(data))
        validate_overall_svg(svg_path, data)
        tracked = data["tracked"]
        overall = data["overall"]
        print(
            "wrote coverage data: "
            f"{out_path} commit={data['commit']['short_sha']} files={tracked['file_count']} "
            f"lines={tracked['line_count']} modules={len(tracked['modules'])} "
            f"coverage={overall['status']} overall={overall['label']!r} "
            f"releases={data['releases']['source']}"
        )
        print(f"wrote overall progress SVG: {svg_path}")
        return 0
    except CoverageError as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
