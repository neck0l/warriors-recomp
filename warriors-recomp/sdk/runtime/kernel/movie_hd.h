#pragma once
// HD (1280x720) Bink movies for the EUR dump, read at runtime from the user's own USA dump or HD movie folder
// (movie-hd-parity design). Pure mapping/header/quad helpers plus the immutable movie HD source used by
// kernel/files.cpp (file-layer redirect) and d3d8.cpp (movie-quad refit). Sources are only ever opened read-only;
// nothing is copied or written, and snapshots never carry host paths.
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "kernel/disc.h"  // Disc::Entry identity in MovieHdProbe

namespace kernel {

// ---- pure helpers (no I/O; unit-tested) ----
enum class MovieRequestKind : uint8_t { Pal = 0, WPal = 1 };

struct MovieRequest {
    std::string base;       // base movie name as requested (letters, digits, '_' or '-', up to 64 chars)
    MovieRequestKind kind = MovieRequestKind::Pal;
    std::string suffix;     // "_pal" or "_w_pal"
    std::string canonical;  // "\??\D:\bik_pal\<base><suffix>.bik"
};

// True for the EUR guest's D:\bik_pal\<base>_pal.bik and <base>_w_pal.bik requests (also without the \??\ prefix,
// any case, '/' or '\'). Anything else ("bik\", "_hd", subfolders, other drives, dotted names) is left untouched.
bool MovieHdMapRequest(std::string_view xbox_path, MovieRequest& out);

// First bytes of a Bink file: "BIK" magic at +0 (byte 3 is the version letter), LE32 width at +20, height at +24.
// Sanity bounds: 320 <= width <= 4096, 240 <= height <= 2304.
bool MovieBikHeader(const uint8_t* hdr, size_t len, uint32_t& width, uint32_t& height);
// A 16:9 movie wider than the 640x480 EUR movies (1280x720, 1920x1080): width > 640, width <= 4096,
// 360 <= height <= 2304 and width * 9 == height * 16. Rejects the USA trailer_hd.bik (640x480).
bool MovieBikIsHd(uint32_t width, uint32_t height);

struct MovieRect {
    float x = 0, y = 0, w = 0, h = 0;
};

// The 16:9 picture area for a movie inside a guest render target: the whole frame on a widescreen output
// (anamorphic, like the EUR _w_pal movies) or a centered letterbox on a 4:3/non-wide output (640x480 gives
// (0,60)-(640,420)). False when the movie is not 16:9 or a dimension is zero.
bool MovieQuadFit(uint32_t rt_w, uint32_t rt_h, uint32_t movie_w, uint32_t movie_h, bool widescreen_output,
                  MovieRect& out);

struct MoviePlane {
    bool valid = false;
    uint32_t format = 0;  // guest texture format byte (L8 0x00 / LIN_L8 0x13)
    uint32_t width = 0, height = 0;
};

struct MovieQuadDraw {
    uint32_t prim = 0, count = 0, stride = 0, fvf_handle = 0;  // QUADLIST (8), 4, 0x24, FVF 0x244
    MoviePlane stages[3];                                     // Bink planes: Y, U, V
    uint32_t rt_w = 0, rt_h = 0;
    bool widescreen_output = false;
    const uint8_t* vertices = nullptr;  // count * stride bytes: XYZRHW (x at +0, y at +4), DIFFUSE, TEX2
};

// Detects the Bink movie quad of an HD (16:9, wider than 640) movie that the guest laid out at its own pixel size on
// a smaller render target (1280x720 on the EUR 640x480 frame gives (-320,-120)-(960,600), a 2x center crop) and
// returns the guest rect to remap from and the fitted 16:9 rect. False for every other draw: quads that already fit
// inside the target (e.g. a 640x480 trailer on a 1280x720 target), already-fitted quads, non-Bink draws.
bool MovieQuadNeedsFit(const MovieQuadDraw& draw, MovieRect& old_rect, MovieRect& fit_rect);

// ---- movie HD source (one immutable source chosen before Boot) ----
enum class MovieHdKind : uint8_t { None = 0, Disc = 1, Folder = 2 };
enum class MovieHdPick : uint8_t { Auto = 0, HdOnly = 1, WOnly = 2 };

struct MovieHdOptions {
    std::string active_region;                   // region id of the active dump ("eur" / "usa")
    bool movie_hd = true;                        // Settings::movie_hd
    std::string explicit_source;                 // Settings::movie_hd_source (empty = auto)
    std::filesystem::path exe_dir;
    std::filesystem::path assets_dir;            // <assets> beside the exe (may be empty)
    std::vector<std::filesystem::path> other_isos;  // disc images in assets other than the active dump
    std::string usa_xbe_sha1;                    // lower-case USA XBE SHA-1 (preferred ISO source)
};

struct MovieHdProbe {
    bool found = false;
    MovieHdPick pick = MovieHdPick::Auto;  // HdOnly when _hd served it, WOnly when the <base>_w.bik fallback did
    bool host_backed = false;              // folder source (false: disc source)
    bool hd = false;                       // header is 16:9 HD (> 640 wide): the quad refit applies
    uint32_t width = 0, height = 0;
    std::string entry_name;                // privacy-safe relative name, e.g. "bik/logo_hd.bik"
    std::filesystem::path host_path;       // folder source only
    uint64_t size = 0;
    const Disc::Entry* disc_entry = nullptr;  // disc source only; valid while the source is installed
    // diagnostics for fallback logging only:
    bool hd_candidate_seen = false;
    std::string hd_candidate_name;
    uint32_t hd_candidate_w = 0, hd_candidate_h = 0;
};

// Chooses the source once, after FindGame and Settings::Load and before Boot:
//  - non-EUR active region: disabled (a USA dump uses its own bik\ movies natively);
//  - movie_hd=false: disabled;
//  - explicit source: only that path (an ISO opened read-only through Disc, or a folder); unusable -> warning and
//    no fallback to auto;
//  - auto: folders <assets>\bik, <assets>, <assets>\bik_pal holding a valid <name>_hd.bik, then another ISO in assets
//    (USA XBE SHA-1 preferred, sorted order) holding a valid bik\<name>_hd.bik.
void InitMovieHd(const MovieHdOptions& options);
void ResetMovieHd();  // tests

struct MovieHdStatus {
    MovieHdKind kind = MovieHdKind::None;
    std::string label;  // privacy-safe description for logs ("assets\\<file>.iso", "assets\\bik", ...)
};
MovieHdStatus CurrentMovieHdStatus();
bool MovieHdEnabled();
std::shared_ptr<const Disc> MovieHdDisc();  // the source disc, or null

// Resolves a mapped request against the current source. Auto: <base>_hd.bik with a valid 16:9 HD header first, then
// (widescreen requests only) <base>_w.bik with a sane Bink header. HdOnly / WOnly force one candidate (snapshot
// restore). Silent: never logs, safe to call from validation.
bool MovieHdResolve(const MovieRequest& req, MovieHdProbe& out, MovieHdPick pick = MovieHdPick::Auto);

// Deduplicated log helpers (called on real opens / fallbacks, never from validation).
void MovieHdLogRedirect(const MovieRequest& req, const MovieHdProbe& probe);
void MovieHdLogFallback(const MovieRequest& req, const MovieHdProbe& probe);
void MovieHdLogOpenError(const MovieRequest& req, const MovieHdProbe& probe);

}  // namespace kernel
