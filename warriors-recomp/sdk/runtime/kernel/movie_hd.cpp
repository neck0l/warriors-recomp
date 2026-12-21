#include "kernel/movie_hd.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <system_error>
#include <unordered_set>

#include "core/log.h"
#include "kernel/crypto.h"
#include "kernel/disc.h"

namespace kernel {

namespace {

namespace fs = std::filesystem;

constexpr uint32_t kMinBikWidth = 320, kMaxBikWidth = 4096;
constexpr uint32_t kMinBikHeight = 240, kMaxBikHeight = 2304;
constexpr size_t kMaxBaseLen = 64;

std::string Upper(std::string s) {
    for (char& c : s) c = char(std::toupper(static_cast<unsigned char>(c)));
    return s;
}

std::string Lower(std::string s) {
    for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string PathToUtf8(const fs::path& p) {
    auto u8 = p.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

fs::path PathFromUtf8(const std::string& s) {
    std::u8string u8(reinterpret_cast<const char8_t*>(s.data()), s.size());
    return fs::path(u8);
}

bool ValidBase(const std::string& b) {
    if (b.empty() || b.size() > kMaxBaseLen) return false;
    for (char c : b) {
        unsigned char u = static_cast<unsigned char>(c);
        if (!std::isalnum(u) && c != '_' && c != '-') return false;
    }
    return true;
}

uint32_t Le32(const uint8_t* p) {
    return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24;
}

struct MovieHdSource {
    MovieHdKind kind = MovieHdKind::None;
    std::string label;  // privacy-safe: basename only, never a full user path
    fs::path root;      // folder source
    std::shared_ptr<Disc> disc;  // disc source
};

std::mutex g_source_mutex;
std::shared_ptr<const MovieHdSource> g_source;
std::mutex g_log_mutex;
std::unordered_set<std::string> g_logged_redirect, g_logged_fallback, g_logged_open_error;

std::shared_ptr<const MovieHdSource> Source() {
    std::lock_guard<std::mutex> lock(g_source_mutex);
    return g_source;
}

void InstallSource(const std::shared_ptr<const MovieHdSource>& source) {
    std::lock_guard<std::mutex> lock(g_source_mutex);
    g_source = source && source->kind != MovieHdKind::None ? source : nullptr;
}

std::string Sha1Hex(const std::vector<uint8_t>& data) {
    uint8_t digest[20];
    alignas(8) uint8_t ctx[128];
    crypto::ShaInit(ctx);
    crypto::ShaUpdate(ctx, data.data(), data.size());
    crypto::ShaFinal(ctx, digest);
    std::string hex;
    for (uint8_t b : digest) {
        hex += "0123456789abcdef"[b >> 4];
        hex += "0123456789abcdef"[b & 15];
    }
    return hex;
}

bool IsHdFileName(std::string_view name) {
    std::string l = Lower(std::string(name));
    return l.size() > 7 && l.compare(l.size() - 7, 7, "_hd.bik") == 0;
}

bool HeaderFromDisc(const Disc& disc, const Disc::Entry& e, uint8_t hdr[32], uint32_t& got) {
    got = disc.Read(e, 0, hdr, 32);
    return got >= 28;
}

bool HeaderFromFile(const fs::path& p, uint8_t hdr[32], uint32_t& got) {
    FILE* f = nullptr;
#ifdef _WIN32
    f = _wfopen(p.c_str(), L"rb");
#else
    f = std::fopen(p.string().c_str(), "rb");
#endif
    if (!f) return false;
    got = uint32_t(std::fread(hdr, 1, 32, f));
    std::fclose(f);
    return got >= 28;
}

// case-insensitive walk of a fixed relative path under a folder root; no "..", no recursion
fs::path FindInFolder(const fs::path& root, const std::vector<std::string>& parts) {
    fs::path cur = root;
    std::error_code ec;
    for (const std::string& part : parts) {
        if (part.empty() || part == "." || part == ".." || part.find_first_of(":\\") != std::string::npos) return {};
        fs::path direct = cur / part;
        if (fs::exists(direct, ec)) {
            cur = direct;
            continue;
        }
        bool found = false;
        std::string want = Upper(part);
        for (auto& e : fs::directory_iterator(cur, ec)) {
            if (Upper(e.path().filename().string()) == want) {
                cur = e.path();
                found = true;
                break;
            }
        }
        if (!found) return {};
    }
    return cur;
}

std::vector<std::string> SplitPath(const std::string& rel) {
    std::vector<std::string> parts;
    size_t s = 0;
    while (s <= rel.size()) {
        size_t e = rel.find('/', s);
        if (e == std::string::npos) e = rel.size();
        if (e > s) parts.push_back(rel.substr(s, e - s));
        s = e + 1;
    }
    return parts;
}

bool FolderDirHasValidHd(const fs::path& dir) {
    std::error_code ec;
    if (!fs::is_directory(dir, ec)) return false;
    for (auto& e : fs::directory_iterator(dir, ec)) {
        if (!e.is_regular_file(ec) || !IsHdFileName(e.path().filename().string())) continue;
        uint8_t hdr[32] = {};
        uint32_t got = 0, w = 0, h = 0;
        if (HeaderFromFile(e.path(), hdr, got) && MovieBikHeader(hdr, got, w, h) && MovieBikIsHd(w, h)) return true;
    }
    return false;
}

bool FolderHasValidHdLayouts(const fs::path& root) {
    return FolderDirHasValidHd(root / "bik") || FolderDirHasValidHd(root) || FolderDirHasValidHd(root / "bik_pal");
}

bool DiscHasValidHd(const Disc& disc) {
    for (const char* folder : {"bik", "bik_pal"}) {
        const Disc::Entry* d = disc.Find(folder);
        if (!d || !d->dir) continue;
        for (const Disc::Entry& c : d->children) {
            if (c.dir || !IsHdFileName(c.name)) continue;
            uint8_t hdr[32] = {};
            uint32_t got = 0, w = 0, h = 0;
            if (HeaderFromDisc(disc, c, hdr, got) && MovieBikHeader(hdr, got, w, h) && MovieBikIsHd(w, h)) return true;
        }
    }
    return false;
}

// Probes the HD candidate (<base>_hd.bik) or the widescreen fallback (<base>_w.bik) in a folder or disc source.
// Returns true and fills out (found=true, pick, header info, identity) for the first valid candidate. When an HD
// candidate exists but is rejected, hd_candidate_* records it for the fallback log.
bool ProbeFolder(const MovieHdSource& src, const MovieRequest& req, bool hd_candidate, MovieHdProbe& out) {
    out = MovieHdProbe{};
    const char* tag = hd_candidate ? "_hd.bik" : "_w.bik";
    const std::vector<std::string> rels = {
        "bik/" + req.base + tag,
        req.base + tag,
        "bik_pal/" + req.base + tag,
    };
    for (const std::string& rel : rels) {
        fs::path p = FindInFolder(src.root, SplitPath(rel));
        std::error_code ec;
        if (p.empty() || !fs::is_regular_file(p, ec)) continue;
        uint8_t hdr[32] = {};
        uint32_t got = 0, w = 0, h = 0;
        bool sane = HeaderFromFile(p, hdr, got) && MovieBikHeader(hdr, got, w, h);
        std::string entry = rel;
        fs::path rp = p.lexically_relative(src.root);
        if (!rp.empty()) {
            auto u8 = rp.generic_u8string();
            entry.assign(reinterpret_cast<const char*>(u8.data()), u8.size());
        }
        for (char& c : entry)
            if (c == '\\') c = '/';
        if (hd_candidate) {
            if (sane) {
                if (!MovieBikIsHd(w, h)) {
                    if (!out.hd_candidate_seen) {
                        out.hd_candidate_seen = true;
                        out.hd_candidate_name = entry;
                        out.hd_candidate_w = w;
                        out.hd_candidate_h = h;
                    }
                    continue;
                }
            } else {
                if (!out.hd_candidate_seen) {
                    out.hd_candidate_seen = true;
                    out.hd_candidate_name = entry;
                }
                continue;
            }
        } else if (!sane) {
            continue;
        }
        out.found = true;
        out.pick = hd_candidate ? MovieHdPick::HdOnly : MovieHdPick::WOnly;
        out.host_backed = true;
        out.hd = MovieBikIsHd(w, h);
        out.width = w;
        out.height = h;
        out.entry_name = entry;
        out.host_path = p;
        out.size = fs::file_size(p, ec);
        out.hd_candidate_seen = false;  // not a miss
        return true;
    }
    return false;
}

bool ProbeDisc(const MovieHdSource& src, const MovieRequest& req, bool hd_candidate, MovieHdProbe& out) {
    out = MovieHdProbe{};
    if (!src.disc) return false;
    const char* tag = hd_candidate ? "_hd.bik" : "_w.bik";
    struct Layout {
        const char* folder;
        const char* log_dir;
    };
    const Layout layouts[] = {{"bik", "bik"}, {"bik_pal", "bik_pal"}};
    for (const Layout& l : layouts) {
        std::string rel = std::string(l.folder) + "\\" + req.base + tag;
        const Disc::Entry* e = src.disc->Find(rel);
        if (!e || e->dir) continue;
        uint8_t hdr[32] = {};
        uint32_t got = 0, w = 0, h = 0;
        bool sane = HeaderFromDisc(*src.disc, *e, hdr, got) && MovieBikHeader(hdr, got, w, h);
        std::string entry = std::string(l.log_dir) + "/" + e->name;
        if (hd_candidate) {
            if (!sane || !MovieBikIsHd(w, h)) {
                if (!out.hd_candidate_seen) {
                    out.hd_candidate_seen = true;
                    out.hd_candidate_name = entry;
                    if (sane) {
                        out.hd_candidate_w = w;
                        out.hd_candidate_h = h;
                    }
                }
                continue;
            }
        } else if (!sane) {
            continue;
        }
        out.found = true;
        out.pick = hd_candidate ? MovieHdPick::HdOnly : MovieHdPick::WOnly;
        out.host_backed = false;
        out.hd = MovieBikIsHd(w, h);
        out.width = w;
        out.height = h;
        out.entry_name = entry;
        out.size = e->size;
        out.disc_entry = e;
        out.hd_candidate_seen = false;
        return true;
    }
    return false;
}

bool ProbeAny(const MovieHdSource& src, const MovieRequest& req, bool hd_candidate, MovieHdProbe& out) {
    return src.kind == MovieHdKind::Disc ? ProbeDisc(src, req, hd_candidate, out) : ProbeFolder(src, req, hd_candidate, out);
}

}  // namespace

bool MovieHdMapRequest(std::string_view raw, MovieRequest& out) {
    std::string n;
    n.reserve(raw.size());
    for (char c : raw) {
        if (c == '/') c = '\\';
        if (c == '\\' && !n.empty() && n.back() == '\\') continue;
        n += c;
    }
    std::string up = Upper(n);
    static const std::string kDevicePrefix = "\\??\\D:\\BIK_PAL\\";
    static const std::string kPlainPrefix = "D:\\BIK_PAL\\";
    size_t skip = 0;
    if (up.rfind(kDevicePrefix, 0) == 0)
        skip = kDevicePrefix.size();
    else if (up.rfind(kPlainPrefix, 0) == 0)
        skip = kPlainPrefix.size();
    else
        return false;
    std::string file = n.substr(skip);
    if (file.empty() || file.find('\\') != std::string::npos || file.find('/') != std::string::npos) return false;
    std::string lf = Lower(file);
    if (lf.size() < 6 || lf.compare(lf.size() - 4, 4, ".bik") != 0) return false;
    std::string stem = lf.substr(0, lf.size() - 4);
    MovieRequest r;
    if (stem.size() > 6 && stem.compare(stem.size() - 6, 6, "_w_pal") == 0) {
        r.base = stem.substr(0, stem.size() - 6);
        r.kind = MovieRequestKind::WPal;
        r.suffix = "_w_pal";
    } else if (stem.size() > 4 && stem.compare(stem.size() - 4, 4, "_pal") == 0) {
        r.base = stem.substr(0, stem.size() - 4);
        r.kind = MovieRequestKind::Pal;
        r.suffix = "_pal";
    } else {
        return false;
    }
    if (!ValidBase(r.base)) return false;
    r.canonical = "\\??\\D:\\bik_pal\\" + r.base + r.suffix + ".bik";
    out = std::move(r);
    return true;
}

bool MovieBikHeader(const uint8_t* hdr, size_t len, uint32_t& width, uint32_t& height) {
    if (!hdr || len < 28) return false;
    if (hdr[0] != 'B' || hdr[1] != 'I' || hdr[2] != 'K') return false;
    uint32_t w = Le32(hdr + 20), h = Le32(hdr + 24);
    if (w < kMinBikWidth || w > kMaxBikWidth || h < kMinBikHeight || h > kMaxBikHeight) return false;
    width = w;
    height = h;
    return true;
}

bool MovieBikIsHd(uint32_t width, uint32_t height) {
    return width > 640 && width <= kMaxBikWidth && height >= 360 && height <= kMaxBikHeight &&
           uint64_t(width) * 9 == uint64_t(height) * 16;
}

bool MovieQuadFit(uint32_t rt_w, uint32_t rt_h, uint32_t movie_w, uint32_t movie_h, bool widescreen_output,
                  MovieRect& out) {
    if (!rt_w || !rt_h || !movie_w || !movie_h) return false;
    if (uint64_t(movie_w) * 9 != uint64_t(movie_h) * 16) return false;
    if (widescreen_output) {
        out = {0.0f, 0.0f, float(rt_w), float(rt_h)};
        return true;
    }
    // fit 16:9 inside the target: 640x480 -> 640x360 centered at y=60
    float fw = float(rt_w), fh = float(rt_w) * 9.0f / 16.0f;
    if (fh > float(rt_h)) {
        fh = float(rt_h);
        fw = float(rt_h) * 16.0f / 9.0f;
    }
    out = {(float(rt_w) - fw) * 0.5f, (float(rt_h) - fh) * 0.5f, fw, fh};
    return true;
}

bool MovieQuadNeedsFit(const MovieQuadDraw& d, MovieRect& old_rect, MovieRect& fit_rect) {
    if (d.prim != 8 || d.count != 4 || d.stride != 0x24) return false;  // QUADLIST, 4 vertices, XYZRHW+DIFFUSE+TEX2
    if ((d.fvf_handle & 0xFFFFu) != 0x244u || (d.fvf_handle & 1u) != 0) return false;  // FVF, not a vertex shader
    if (!d.vertices || !d.rt_w || !d.rt_h) return false;
    const MoviePlane& y = d.stages[0];
    const MoviePlane& u = d.stages[1];
    const MoviePlane& v = d.stages[2];
    if (!y.valid || !u.valid || !v.valid) return false;
    auto is_l8 = [](uint32_t f) { return f == 0x00 || f == 0x13; };  // L8 or LIN_L8
    if (!is_l8(y.format) || !is_l8(u.format) || !is_l8(v.format)) return false;
    // Bink planes: 16:9 HD luma plane wider than 640 plus half-size chroma planes
    if (y.width <= 640 || y.width > kMaxBikWidth || y.height > kMaxBikHeight) return false;
    if (uint64_t(y.width) * 9 != uint64_t(y.height) * 16 || (y.width & 1) || (y.height & 1)) return false;
    if (u.width != y.width / 2 || u.height != y.height / 2 || v.width != y.width / 2 || v.height != y.height / 2)
        return false;
    if (y.width <= d.rt_w && y.height <= d.rt_h) return false;  // already fits inside the target
    float minx = 1e30f, miny = 1e30f, maxx = -1e30f, maxy = -1e30f;
    for (uint32_t i = 0; i < 4; i++) {
        float x = 0, yy = 0;
        std::memcpy(&x, d.vertices + i * d.stride, 4);
        std::memcpy(&yy, d.vertices + i * d.stride + 4, 4);
        minx = std::min(minx, x);
        maxx = std::max(maxx, x);
        miny = std::min(miny, yy);
        maxy = std::max(maxy, yy);
    }
    // the guest centers the quad at the movie's own pixel size on the render target
    float ex = (float(d.rt_w) - float(y.width)) * 0.5f;
    float ey = (float(d.rt_h) - float(y.height)) * 0.5f;
    auto near = [](float a, float b) { return std::fabs(a - b) <= 1.0f; };
    if (!near(minx, ex) || !near(miny, ey) || !near(maxx, ex + float(y.width)) || !near(maxy, ey + float(y.height)))
        return false;
    MovieRect fit;
    if (!MovieQuadFit(d.rt_w, d.rt_h, y.width, y.height, d.widescreen_output, fit)) return false;
    MovieRect old{ex, ey, float(y.width), float(y.height)};
    if (near(fit.x, old.x) && near(fit.y, old.y) && near(fit.w, old.w) && near(fit.h, old.h)) return false;
    old_rect = old;
    fit_rect = fit;
    return true;
}

void ResetMovieHd() {
    {
        std::lock_guard<std::mutex> lock(g_source_mutex);
        g_source.reset();
    }
    std::lock_guard<std::mutex> lock(g_log_mutex);
    g_logged_redirect.clear();
    g_logged_fallback.clear();
    g_logged_open_error.clear();
}

void InitMovieHd(const MovieHdOptions& o) {
    ResetMovieHd();
    auto src = std::make_shared<MovieHdSource>();
    if (o.active_region != "eur") {
        if (o.active_region == "usa") {
            LOGR("movie hd: not used on a USA dump (the title plays its own bik\\ movies natively)");
            if (!o.explicit_source.empty()) LOGR("movie hd: movie_hd_source is ignored on a USA dump");
        } else {
            LOGR("movie hd: disabled (region %s does not use bik_pal movies)", o.active_region.c_str());
        }
        return;
    }
    if (!o.movie_hd) {
        LOGR("movie hd: disabled (movie_hd=false)");
        return;
    }
    std::error_code ec;
    if (!o.explicit_source.empty()) {
        fs::path p = PathFromUtf8(o.explicit_source);
        if (p.is_relative()) p = o.exe_dir / p;
        std::string base_name = PathToUtf8(p.filename());
        if (base_name.empty()) base_name = "folder";
        if (fs::is_regular_file(p, ec)) {
            auto disc = std::make_shared<Disc>();
            std::string err;
            if (disc->Open(p, err) && DiscHasValidHd(*disc)) {
                src->kind = MovieHdKind::Disc;
                src->disc = std::move(disc);
                src->label = "movie_hd_source (" + base_name + ")";
            } else {
                LOGR("movie hd: movie_hd_source not usable (%s is not a disc image with a valid 1280x720 _hd.bik); using the disc's movies",
                     base_name.c_str());
            }
        } else if (fs::is_directory(p, ec)) {
            if (FolderHasValidHdLayouts(p)) {
                src->kind = MovieHdKind::Folder;
                src->root = p;
                src->label = "movie_hd_source (" + base_name + ")";
            } else {
                LOGR("movie hd: movie_hd_source not usable (no valid 1280x720 _hd.bik in %s); using the disc's movies",
                     base_name.c_str());
            }
        } else {
            LOGR("movie hd: movie_hd_source not usable (%s does not exist); using the disc's movies", base_name.c_str());
        }
        InstallSource(src);
        if (src->kind != MovieHdKind::None) LOGR("movie hd: enabled, source %s", src->label.c_str());
        return;
    }
    // auto: folder layouts under assets
    if (!o.assets_dir.empty()) {
        struct Layout {
            fs::path dir;
            const char* label;
        };
        const Layout layouts[] = {{o.assets_dir / "bik", "assets\\bik"}, {o.assets_dir, "assets"}, {o.assets_dir / "bik_pal", "assets\\bik_pal"}};
        for (const Layout& l : layouts) {
            if (!FolderDirHasValidHd(l.dir)) continue;
            src->kind = MovieHdKind::Folder;
            src->root = o.assets_dir;
            src->label = l.label;
            InstallSource(src);
            LOGR("movie hd: enabled, source %s", src->label.c_str());
            return;
        }
    }
    // auto: another ISO in assets (USA XBE hash preferred, then sorted order)
    std::vector<fs::path> isos = o.other_isos;
    std::sort(isos.begin(), isos.end());
    std::string usa_sha1 = Lower(o.usa_xbe_sha1);
    struct DiscCandidate {
        fs::path path;
        std::shared_ptr<Disc> disc;
        bool usa = false;
    };
    std::vector<DiscCandidate> valid;
    for (const fs::path& p : isos) {
        if (!fs::is_regular_file(p, ec)) continue;
        auto disc = std::make_shared<Disc>();
        std::string err;
        if (!disc->Open(p, err) || !DiscHasValidHd(*disc)) continue;
        bool usa = false;
        if (!usa_sha1.empty()) {
            std::vector<uint8_t> xbe;
            if (disc->Load("default.xbe", xbe) && Sha1Hex(xbe) == usa_sha1) usa = true;
        }
        valid.push_back({p, std::move(disc), usa});
    }
    if (!valid.empty()) {
        size_t pick = 0;
        for (size_t i = 0; i < valid.size(); i++)
            if (valid[i].usa) {
                pick = i;
                break;
            }
        src->kind = MovieHdKind::Disc;
        src->disc = valid[pick].disc;
        src->label = "assets\\" + PathToUtf8(valid[pick].path.filename()) + (valid[pick].usa ? " (USA disc)" : " (HD movie disc)");
        const size_t ignored = valid.size() - 1;
        InstallSource(src);
        LOGR("movie hd: enabled, source %s", src->label.c_str());
        if (ignored) LOGR("movie hd: %zu other ISO candidate(s) with valid _hd movies ignored", ignored);
        return;
    }
    LOGR("movie hd: no HD source found; using the disc's movies");
}

MovieHdStatus CurrentMovieHdStatus() {
    auto s = Source();
    if (!s) return {};
    return {s->kind, s->label};
}

bool MovieHdEnabled() { return Source() != nullptr; }

std::shared_ptr<const Disc> MovieHdDisc() {
    auto s = Source();
    return s ? s->disc : nullptr;
}

bool MovieHdResolve(const MovieRequest& req, MovieHdProbe& out, MovieHdPick pick) {
    out = MovieHdProbe{};
    auto src = Source();
    if (!src || src->kind == MovieHdKind::None) return false;
    const bool want_hd = pick != MovieHdPick::WOnly;
    const bool want_w = req.kind == MovieRequestKind::WPal && pick != MovieHdPick::HdOnly;
    MovieHdProbe diag;
    if (want_hd) {
        MovieHdProbe hd;
        if (ProbeAny(*src, req, true, hd)) {
            out = std::move(hd);
            return true;
        }
        diag.hd_candidate_seen = hd.hd_candidate_seen;
        diag.hd_candidate_name = std::move(hd.hd_candidate_name);
        diag.hd_candidate_w = hd.hd_candidate_w;
        diag.hd_candidate_h = hd.hd_candidate_h;
    }
    if (want_w) {
        MovieHdProbe w;
        if (ProbeAny(*src, req, false, w)) {
            out = std::move(w);
            out.hd_candidate_seen = diag.hd_candidate_seen;
            out.hd_candidate_name = std::move(diag.hd_candidate_name);
            out.hd_candidate_w = diag.hd_candidate_w;
            out.hd_candidate_h = diag.hd_candidate_h;
            return true;
        }
    }
    out = std::move(diag);
    return false;
}

void MovieHdLogRedirect(const MovieRequest& req, const MovieHdProbe& probe) {
    std::string key = Upper(req.canonical) + "|" + Upper(probe.entry_name);
    {
        std::lock_guard<std::mutex> lock(g_log_mutex);
        if (!g_logged_redirect.insert(key).second) return;
    }
    if (probe.pick == MovieHdPick::WOnly)
        LOGR("movie hd: %s -> %s (%ux%u, widescreen fallback)", req.canonical.c_str(), probe.entry_name.c_str(),
             probe.width, probe.height);
    else
        LOGR("movie hd: %s -> %s (%ux%u)", req.canonical.c_str(), probe.entry_name.c_str(), probe.width, probe.height);
}

void MovieHdLogFallback(const MovieRequest& req, const MovieHdProbe& probe) {
    std::string key = Upper(req.canonical) + "|miss";
    {
        std::lock_guard<std::mutex> lock(g_log_mutex);
        if (!g_logged_fallback.insert(key).second) return;
    }
    if (probe.hd_candidate_seen) {
        if (probe.hd_candidate_w && probe.hd_candidate_h)
            LOGR("movie hd: %s rejected (%ux%u, not 16:9 HD); using the disc movie", probe.hd_candidate_name.c_str(),
                 probe.hd_candidate_w, probe.hd_candidate_h);
        else
            LOGR("movie hd: %s rejected (invalid Bink header); using the disc movie", probe.hd_candidate_name.c_str());
    } else {
        LOGR("movie hd: no %s_hd.bik in source; using the disc movie", req.base.c_str());
    }
}

void MovieHdLogOpenError(const MovieRequest& req, const MovieHdProbe& probe) {
    std::string key = Upper(req.canonical) + "|open";
    {
        std::lock_guard<std::mutex> lock(g_log_mutex);
        if (!g_logged_open_error.insert(key).second) return;
    }
    LOGE("movie hd: cannot open %s for %s; using the disc movie", probe.entry_name.c_str(), req.canonical.c_str());
}

}  // namespace kernel
