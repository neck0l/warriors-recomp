#include "app/app.h"

namespace warriors {
void StartApuClock();
void TimingTouch();
void PcOverlay(double fps);
}

// The Warriors retail dumps this single executable runs. Both XBEs are the same program (Title ID 0x5454009B, entry
// 0x347897, XDK 5849, every section byte-identical: raw section digest 84b36964...); only the XBE header/certificate
// (hash, cert version/ratings/keys) and the disc's movie folder differ. The XBE SHA-1 is the identity key and the
// certificate game region plus the section digest are cross-checked when FindGame picks a dump (game_files.cpp).
//
//   EUR: PAL-I (AV 0x00400300), game region 4, DVD region 2, 50 Hz guest clock, movies D:\bik_pal\*_pal.bik.
//   USA: NTSC-M (AV 0x00400100), game region 1, DVD region 1, 60 Hz guest clock, movies D:\bik\*.bik (+ _w, _hd).
//
// EUR keeps the original runtime file names (settings.toml, hdd/, savestate/quick.wrs, logs/warriors.log); USA uses
// its own so neither region reads the other's 50/60 Hz settings, profile saves or quick slot.
const std::vector<app::Region> kRegions = {
    {"eur",
     "EUR",
     "1126266f440762d00303760c23990c3278025797",  // EUR default.xbe
     4,                                            // cert game region: rest of world
     "84b36964928866c489f152d1351a050557ac3066",  // shared raw section digest
     0x5454009Bu,
     50,
     0x00400300,  // AV_STANDARD_PAL_I | component pack
     4,
     2,
     L"settings.toml",
     L"hdd",
     L"savestate/quick.wrs",
     "warriors",
     L"Warriors"},
    {"usa",
     "USA",
     "fe246a74501cd10d2ce89ca5dbda5080d2b2edcc",  // USA default.xbe
     1,                                            // cert game region: North America
     "84b36964928866c489f152d1351a050557ac3066",  // same code/data sections as EUR
     0x5454009Bu,
     60,
     0x00400100,  // AV_STANDARD_NTSC_M | component pack
     1,
     1,
     L"settings_usa.toml",
     L"hdd_usa",
     L"savestate/quick_usa.wrs",
     "warriors-usa",
     L"Warriors_usa"},
};

// EUR or USA retail — APU sample clock required before XACT touches FE80200C.
const app::GameInfo app::kGame = {
    .title = L"The Warriors",
    .short_title = L"The Warriors",
    .name = L"Warriors",
    .log = "warriors",
    .settings = "settings.toml",
    .splash = L"splash",
    .missing = L"Put the EUR or USA game in the assets folder: its disc image (.iso), or default.xbe with its folders beside it.",
    .images = {{"default.xbe", "Warriors"}},
    .regions = kRegions,
    .options = {},
    .load = nullptr,
    .save = nullptr,
    .init = nullptr,
    .loaded =
        [] {
            warriors::StartApuClock();
            warriors::TimingTouch();
        },
    .window = nullptr,
    .message = nullptr,
    .ui = warriors::PcOverlay,
    .pad = nullptr,
    .rumble = nullptr,
};
