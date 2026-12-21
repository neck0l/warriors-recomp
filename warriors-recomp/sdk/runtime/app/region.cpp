// Active dump region (app.h Region): lookup, selection and the guest refresh rate that follows it. The region table
// itself belongs to the game repo (src/common/game_info.cpp); this file only holds which entry is active.
#include "app/app.h"

#include <cctype>
#include <utility>

namespace app {

namespace {

// Used when the game's region table is absent (partial unit/headless harnesses that link only some runtime files):
// the primary PAL profile with no accepted XBE hash.
const Region kPrimaryDefault = {"eur",  "EUR",          "",   4, "", 0, 50, 0x00400300, 4, 2,
                                L"settings.toml", L"hdd", L"savestate/quick.wrs", "warriors", L"Warriors"};

int g_active = 0;
std::string g_loaded_sha1;  // SHA-1 of the XBE FindGame actually accepted (may differ from the table entry)

std::string Lower(std::string s) {
    for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

int ClampIndex(int index) {
    int count = int(kGame.regions.size());
    if (count <= 0) return 0;
    return index >= 0 && index < count ? index : 0;
}

}  // namespace

int RegionCount() { return int(kGame.regions.size()); }

const Region& RegionAt(int index) {
    int count = int(kGame.regions.size());
    if (count <= 0) return kPrimaryDefault;
    return kGame.regions[size_t(ClampIndex(index))];
}

int FindRegionBySha1(const std::string& sha1) {
    std::string key = Lower(sha1);
    for (size_t i = 0; i < kGame.regions.size(); i++)
        if (Lower(kGame.regions[i].xbe_sha1) == key) return int(i);
    return -1;
}

int FindRegionById(const std::string& id) {
    std::string key = Lower(id);
    for (size_t i = 0; i < kGame.regions.size(); i++)
        if (Lower(kGame.regions[i].id) == key || Lower(kGame.regions[i].label) == key) return int(i);
    return -1;
}

int ActiveRegionIndex() { return ClampIndex(g_active); }

void SelectRegion(int index) {
    g_active = ClampIndex(index);
    g_loaded_sha1.clear();
}

const Region& ActiveRegion() {
    if (kGame.regions.empty()) return kPrimaryDefault;
    return kGame.regions[size_t(ActiveRegionIndex())];
}

void SetActiveDump(int region_index, std::string xbe_sha1) {
    SelectRegion(region_index);
    g_loaded_sha1 = Lower(std::move(xbe_sha1));
}

std::string ActiveXbeSha1() {
    if (!g_loaded_sha1.empty()) return g_loaded_sha1;
    const Region& region = ActiveRegion();
    return region.xbe_sha1 ? region.xbe_sha1 : "";
}

int ChooseRegionCandidate(const std::vector<RegionCandidate>& candidates, int forced_region) {
    // an accepted extracted default.xbe wins before any disc image
    for (size_t i = 0; i < candidates.size(); i++) {
        const RegionCandidate& c = candidates[i];
        if (c.extracted && c.region >= 0 && (forced_region < 0 || c.region == forced_region)) return int(i);
    }
    // disc images: the primary region (lowest index) wins, then the first one in sorted path order
    int best = -1;
    for (size_t i = 0; i < candidates.size(); i++) {
        const RegionCandidate& c = candidates[i];
        if (c.extracted || c.region < 0) continue;
        if (forced_region >= 0 && c.region != forced_region) continue;
        if (best < 0 || c.region < candidates[size_t(best)].region) best = int(i);
    }
    return best;
}

uint32_t GuestRefreshHz() { return ActiveRegion().guest_refresh_hz; }

}  // namespace app
