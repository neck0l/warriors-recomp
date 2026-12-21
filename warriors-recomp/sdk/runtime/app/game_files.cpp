// The game in assets: its files, or a disc image (.iso) with this executable's xbe on it. One executable runs both
// accepted retail dumps (EUR and USA; the app::Region table comes from the game repo). Both XBEs are the same program
// with different headers, so a dump is accepted only when its SHA-1 is in the table, its certificate game region and
// title id match that entry, and its sections hash to the shared code digest. Another release keeps the warning
// fallback: it would run its own code under this recompiled image.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>

#include <algorithm>
#include <cstdio>
#include <cwctype>
#include <fstream>
#include <memory>
#include <string>

#include "app/app.h"
#include "core/log.h"
#include "image_symbols.h"
#include "kernel/crypto.h"
#include "kernel/disc.h"
#include "kernel/movie_hd.h"
#include "xbe/xbe.h"

namespace app {

namespace {

namespace fs = std::filesystem;

// Prefer the WPF launcher when the dump is not installed yet (FIRST SETUP).
bool TryOpenLauncher() {
    fs::path launcher = ExeDir() / L"WarriorsLauncher.exe";
    std::error_code ec;
    if (!fs::is_regular_file(launcher, ec)) return false;
    HINSTANCE r = ShellExecuteW(nullptr, L"open", launcher.c_str(), nullptr, ExeDir().c_str(), SW_SHOWNORMAL);
    auto code = reinterpret_cast<intptr_t>(r);
    if (code <= 32) {
        LOGW("game: could not open launcher (%lld): %s", static_cast<long long>(code), launcher.string().c_str());
        return false;
    }
    LOGR("game: no dump yet — opened %s", launcher.string().c_str());
    return true;
}

// assets beside the exe or in any folder above it (the build output)
fs::path FindAssets() {
    auto dir = ExeDir();
    std::error_code ec;
    for (int i = 0; i < 6; i++) {
        if (fs::is_directory(dir / "assets", ec)) return dir / "assets";
        if (!dir.has_parent_path() || dir.parent_path() == dir) break;
        dir = dir.parent_path();
    }
    return {};
}

bool ReadHostFile(const fs::path& path, std::vector<uint8_t>& out) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    out.assign(std::istreambuf_iterator<char>(f), {});
    return true;
}

std::wstring Widen(const std::string& s) { return std::wstring(s.begin(), s.end()); }

std::string Hex32(uint32_t v) {
    char text[16];
    std::snprintf(text, sizeof text, "%08X", v);
    return text;
}

// a candidate XBE read from the assets folder: the extracted default.xbe or one disc image's copy of it
struct Candidate {
    fs::path name;  // the assets folder itself for the extracted file, otherwise the disc image path
    std::vector<uint8_t> xbe;
    std::unique_ptr<kernel::Disc> disc;
    std::string error;  // why this image has no XBE (logged by FindGame)
};

// the extracted default.xbe first, then every .iso in sorted path order
std::vector<Candidate> CollectCandidates(const fs::path& assets) {
    std::vector<Candidate> out;
    if (assets.empty()) return out;
    std::vector<fs::path> isos;
    std::error_code ec;
    for (auto& e : fs::directory_iterator(assets, ec)) {
        std::wstring ext = e.path().extension().wstring();
        std::transform(ext.begin(), ext.end(), ext.begin(), [](wchar_t c) { return wchar_t(std::towlower(c)); });
        if (ext == L".iso" && e.is_regular_file(ec)) isos.push_back(e.path());
    }
    std::sort(isos.begin(), isos.end());
    std::vector<uint8_t> xbe;
    if (ReadHostFile(assets / IMAGE_XBE, xbe)) out.push_back({assets, std::move(xbe), nullptr, {}});
    for (const fs::path& iso : isos) {
        Candidate c;
        c.name = iso;
        auto disc = std::make_unique<kernel::Disc>();
        if (!disc->Open(iso, c.error)) {
            out.push_back(std::move(c));
            continue;
        }
        if (!disc->Load(IMAGE_XBE, xbe)) {
            c.error = std::string("no ") + IMAGE_XBE;
            out.push_back(std::move(c));
            continue;
        }
        c.xbe = std::move(xbe);
        c.disc = std::move(disc);
        out.push_back(std::move(c));
    }
    return out;
}

// SHA-1 over the raw bytes of every section in table order: both accepted dumps carry identical sections, so their
// code/data/rdata hash to the same digest (the shared-code equivalence guard of the region table).
std::string SectionsSha1(const xbe::Image& img) {
    std::vector<uint8_t> bytes;
    size_t total = 0;
    for (const auto& s : img.sections)
        if (s.raw < img.file.size()) total += std::min<size_t>(s.rsize, img.file.size() - s.raw);
    bytes.reserve(total);
    for (const auto& s : img.sections) {
        if (s.raw >= img.file.size()) continue;
        size_t n = std::min<size_t>(s.rsize, img.file.size() - s.raw);
        bytes.insert(bytes.end(), img.file.begin() + s.raw, img.file.begin() + s.raw + n);
    }
    return Sha1(bytes);
}

struct Checked {
    std::string sha1;
    int region = -1;    // accepted region index, -1 when not one of the accepted dumps
    std::string note;   // why it was not accepted, for the log
};

// Recognises a candidate XBE: SHA-1 allow-list, then the certificate and section-digest cross-checks that tie the
// hash to the profile the recompiled code was built for.
Checked CheckXbe(const std::vector<uint8_t>& xbe) {
    Checked out;
    out.sha1 = Sha1(xbe);
    int index = FindRegionBySha1(out.sha1);
    if (index < 0) {
        out.note = "another release";
        return out;
    }
    const Region& region = RegionAt(index);
    xbe::Image img;
    std::string error;
    if (!img.Parse(xbe, error)) {
        out.note = "unreadable XBE (" + error + "), another release";
        return out;
    }
    if (img.title_id != region.title_id || img.cert_game_region != region.cert_game_region) {
        out.note = "certificate mismatch (title " + Hex32(img.title_id) + ", game region " +
                   std::to_string(img.cert_game_region) + "; expected title " + Hex32(region.title_id) +
                   ", game region " + std::to_string(region.cert_game_region) + "), another release";
        return out;
    }
    if (region.code_sha1 && SectionsSha1(img) != region.code_sha1) {
        out.note = "sections differ from the shared code image, rejected";
        return out;
    }
    out.region = index;
    return out;
}

}  // namespace

std::string Sha1(const std::vector<uint8_t>& data) {
    alignas(8) uint8_t ctx[128];
    uint8_t digest[20];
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

int PeekRegion(const RegionArg& region) {
    int forced = region.given ? FindRegionById(region.value) : -1;
    if (region.given && forced < 0) return -1;
    fs::path assets = FindAssets();
    if (assets.empty()) return -1;
    std::vector<Candidate> candidates = CollectCandidates(assets);
    std::vector<RegionCandidate> regions(candidates.size());
    for (size_t i = 0; i < candidates.size(); i++) {
        regions[i].extracted = candidates[i].name == assets;
        if (candidates[i].xbe.empty()) continue;
        regions[i].region = CheckXbe(candidates[i].xbe).region;
    }
    int pick = ChooseRegionCandidate(regions, forced);
    return pick >= 0 ? regions[size_t(pick)].region : -1;
}

bool FindGame(GameFiles& game, const RegionArg& region) {
    int forced = region.given ? FindRegionById(region.value) : -1;
    if (region.given && forced < 0) {
        // --region with no value (bare, --region= or --region "") or an unknown id is an error, never silently ignored
        std::string text = region.value.empty() ? "Missing region value for --region (use "
                                                : "Unknown region '" + region.value + "' for --region (use ";
        int count = RegionCount();
        for (int i = 0; i < count; i++) text += std::string(i ? " or " : "") + RegionAt(i).id;
        text += count ? ")." : "eur or usa).";
        LOGE("Game: %s", text.c_str());
        MessageBoxW(nullptr, Widen(text).c_str(), kGame.short_title, MB_ICONERROR);
        return false;
    }
    fs::path assets = FindAssets();
    std::vector<Candidate> candidates = CollectCandidates(assets);
    std::vector<Checked> checks(candidates.size());
    std::vector<RegionCandidate> regions(candidates.size());
    for (size_t i = 0; i < candidates.size(); i++) {
        const Candidate& c = candidates[i];
        regions[i].extracted = c.name == assets;
        if (c.xbe.empty()) {
            LOGW("game: %s: %s", c.name.string().c_str(), c.error.c_str());
            continue;
        }
        checks[i] = CheckXbe(c.xbe);
        regions[i].region = checks[i].region;
        if (checks[i].region >= 0)
            LOGR("Game: %s in %s, sha1 %s, region %s", IMAGE_XBE, c.name.string().c_str(), checks[i].sha1.c_str(),
                 RegionAt(checks[i].region).label);
        else
            LOGR("Game: %s in %s, sha1 %s, %s", IMAGE_XBE, c.name.string().c_str(), checks[i].sha1.c_str(),
                 checks[i].note.c_str());
    }

    // readable disc images other than the one selected: candidate movie HD sources (kernel/movie_hd.h)
    auto other_isos_for = [&](int selected) {
        std::vector<fs::path> out;
        for (size_t i = 0; i < candidates.size(); i++)
            if (int(i) != selected && candidates[i].disc) out.push_back(candidates[i].name);
        return out;
    };

    // the first accepted copy wins: extracted files before any image; with both disc images present the primary
    // region (EUR) wins unless --region names the other
    int pick = ChooseRegionCandidate(regions, forced);
    if (pick >= 0) {
        const Region& region = RegionAt(regions[size_t(pick)].region);
        SetActiveDump(regions[size_t(pick)].region, checks[size_t(pick)].sha1);
        GameFiles chosen{assets, std::move(candidates[size_t(pick)].xbe), other_isos_for(pick)};
        game = std::move(chosen);
        kernel::MountDisc(std::move(candidates[size_t(pick)].disc));
        LOGR("Game: running %s dump%s", region.label, forced >= 0 ? " (--region)" : "");
        return true;
    }

    if (forced >= 0 && !candidates.empty()) {
        const Region& want = RegionAt(forced);
        std::string text = "No " + std::string(want.label) + " game dump was found in the assets folder for --region " +
                           want.id + ".";
        LOGE("Game: %s", text.c_str());
        MessageBoxW(nullptr, Widen(text).c_str(), kGame.short_title, MB_ICONERROR);
        return false;
    }

    // another release is kept to offer; unreadable images (no XBE) cannot be started
    int other = -1;
    for (size_t i = 0; i < candidates.size(); i++)
        if (!candidates[i].xbe.empty()) {
            other = int(i);
            break;
        }
    if (other < 0) {
        // Before FIRST SETUP: hand off to the launcher instead of a dead-end error box.
        if (TryOpenLauncher()) return false;
        MessageBoxW(nullptr, kGame.missing, kGame.short_title, MB_ICONERROR);
        return false;
    }
    std::wstring text = candidates[size_t(other)].name.filename().wstring() +
                        L" is a different release of the game than this build accepts (EUR or USA), and will most "
                        L"likely crash.\n\nStart it anyway?";
    if (MessageBoxW(nullptr, text.c_str(), kGame.short_title, MB_ICONWARNING | MB_YESNO | MB_DEFBUTTON2) != IDYES) return false;
    SetActiveDump(0, checks[size_t(other)].sha1);
    GameFiles chosen{assets, std::move(candidates[size_t(other)].xbe), other_isos_for(other)};
    game = std::move(chosen);
    kernel::MountDisc(std::move(candidates[size_t(other)].disc));
    LOGR("Game: starting unverified dump with %s region defaults", RegionAt(0).label);
    return true;
}

void InitMovieHd(const GameFiles& game) {
    kernel::MovieHdOptions options;
    const Region& region = ActiveRegion();
    const Settings& settings = Get();
    options.active_region = region.id ? region.id : "";
    options.movie_hd = settings.movie_hd;
    options.explicit_source = settings.movie_hd_source;
    options.exe_dir = ExeDir();
    options.assets_dir = game.dir;
    options.other_isos = game.other_isos;
    const int usa = FindRegionById("usa");
    if (usa >= 0) options.usa_xbe_sha1 = RegionAt(usa).xbe_sha1;
    kernel::InitMovieHd(options);
}

}  // namespace app
