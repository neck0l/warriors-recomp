// On-screen PC control prompts drawn as an ImGui overlay. It shows mouse-look/gameplay
// controls while captured, menu controls while the cursor is free, and highlights the keys
// currently held. It is shown for pc_overlay_seconds at startup, then auto-hides; F4 toggles
// it at any time.
#include <imgui.h>
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <string>
#include <vector>

#include "app/app.h"
#include "common/pc_context.h"
#include "core/input.h"
#include "core/log.h"
#include "state/controller.h"

namespace warriors {
namespace {

struct Chip {
    const char* key;
    const char* label;
    bool active;
};

bool Held(int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; }

float TextW(ImFont* f, float size, const char* s) { return f->CalcTextSizeA(size, FLT_MAX, 0.0f, s).x; }

bool g_auto_armed = true;   // first overlay call sets the startup timer
bool g_auto_hidden = false; // auto-hidden once; F4 clears this
double g_auto_hide_at = -1.0;

}  // namespace

void PcOverlay(double fps) {
    (void)fps;
    app::Settings& st = app::Get();
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    ImFont* font = ImGui::GetFont();
    ImVec2 ds = ImGui::GetIO().DisplaySize;
    const double now = ImGui::GetTime();
    static bool logged = false;
    if (!logged) {
        logged = true;
        LOGR("pc overlay: first call font=%p dl=%p display=%.0fx%.0f hints=%d kb=%d auto_hide=%.1fs", (void*)font,
             (void*)dl, ds.x, ds.y, st.pc_hints ? 1 : 0, st.keyboard_controls ? 1 : 0, st.pc_overlay_seconds);
    }
    if (g_auto_armed) {
        g_auto_armed = false;
        if (st.pc_hints && st.pc_overlay_seconds > 0.0f) g_auto_hide_at = now + st.pc_overlay_seconds;
    }
    if (!g_auto_hidden && g_auto_hide_at > 0.0 && now >= g_auto_hide_at) {
        g_auto_hidden = true;
        LOGR("pc overlay: auto-hidden after %.1f s (F4 shows it again)", st.pc_overlay_seconds);
    }
    if (!dl || !font) return;
    if (ds.x < 320.0f || ds.y < 200.0f) return;

    const float s = std::clamp(ds.y / 900.0f, 0.8f, 2.6f);
    const float fs = std::max(13.0f, 15.0f * s);

    // Savestate status toast: independent of pc_hints/auto-hide so F5/F6 feedback is always visible briefly.
    {
        const state::controller::Status status = state::controller::GetStatus();
        if (state::controller::StatusIsRecent(status, state::controller::NowMs())) {
            const std::string line = state::controller::FormatStatusLine(status);
            if (!line.empty()) {
                const float text_sz = fs * 0.95f;
                const float pad_x = 12.0f * s, pad_y = 7.0f * s;
                const float text_w = TextW(font, text_sz, line.c_str());
                const float text_h = font->CalcTextSizeA(text_sz, FLT_MAX, 0.0f, line.c_str()).y;
                const float w = text_w + 2.0f * pad_x;
                const float h = text_h + 2.0f * pad_y;
                const float x0 = (ds.x - w) * 0.5f;
                const float y0 = 16.0f * s;
                const ImU32 bg = IM_COL32(9, 10, 13, 210);
                const ImU32 border = status.phase == state::controller::Phase::Error
                                         ? IM_COL32(190, 44, 34, 230)
                                         : (status.phase == state::controller::Phase::Saved ||
                                            status.phase == state::controller::Phase::Loaded)
                                               ? IM_COL32(120, 170, 110, 230)
                                               : IM_COL32(236, 186, 64, 230);
                dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x0 + w, y0 + h), bg, 6.0f * s);
                dl->AddRect(ImVec2(x0, y0), ImVec2(x0 + w, y0 + h), border, 6.0f * s, 0, 1.2f * s);
                dl->AddText(font, text_sz, ImVec2(x0 + pad_x, y0 + pad_y), IM_COL32(240, 236, 226, 255), line.c_str());
            }
        }
    }
    if (!st.keyboard_controls || !st.pc_hints || g_auto_hidden) return;
    const bool captured = input::MouseCaptured();
    const bool lock_on = captured && Held(VK_RBUTTON);
    const bool any_move = Held('W') || Held('A') || Held('S') || Held('D');
    const bool e_action = pcx::EActionContextActive();

    std::vector<Chip> chips;
    std::string title;
    if (captured) {
        title = lock_on ? "PC GAMEPLAY  -  LOCK-ON / AIM" : "PC GAMEPLAY  -  MOUSE LOOK";
        chips = {
            {"LMB", "Attack", Held(VK_LBUTTON)},
            {"RMB", "Lock-on / Aim", Held(VK_RBUTTON)},
            {"WASD", "Move", any_move},
            {"Mouse", "Look", false},
            {"Space", "Action / Jump", Held(VK_SPACE)},
            {"E", e_action ? "Pickup / Steal / Buy" : "Grab / Throw", Held('E')},
            {"R", "Heavy / Charge", Held('R') || Held(VK_MBUTTON)},
            {"Shift", "Sprint / Release", Held(VK_LSHIFT) || Held(VK_RSHIFT)},
            {"F", "Block", Held('F')},
            {"Q", "White", Held('Q')},
            {"Z", "Rage", Held('Z')},
            {"C", "Commands", Held('C')},
            {"V", "Camera Centre", Held('V')},
            {"Enter", "Pause", Held(VK_RETURN)},
            {"Tab", "Back", Held(VK_TAB)},
            {"F1", "Free Cursor", false},
            {"F4", "Hints", false},
            {"F5", "Quick Save", false},
            {"F6", "Quick Load", false},
        };
    } else {
        title = "PC MENUS  -  cursor free  -  F1: capture mouse for gameplay";
        chips = {
            {"Enter", "Confirm / OK", Held(VK_RETURN)},
            {"Backspace", "Back", Held(VK_BACK)},
            {"Wheel", "Scroll", false},
            {"Arrows", "Navigate", Held(VK_UP) || Held(VK_DOWN) || Held(VK_LEFT) || Held(VK_RIGHT)},
            {"Space", "Confirm", Held(VK_SPACE)},
            {"F1", "Mouse Look / Play", false},
            {"F4", "Hints", false},
            {"F5", "Quick Save", false},
            {"F6", "Quick Load", false},
        };
    }

    const float pad = 11.0f * s;
    const float gapx = 14.0f * s;
    const float gapy = 8.0f * s;
    const float key_pad_x = 6.0f * s;
    const float key_gap = 6.0f * s;
    const float key_size = fs * 0.88f;
    const float label_size = fs * 0.90f;
    const float row_h = fs * 1.62f;
    const float header_h = fs * 1.72f;
    const float max_content = std::min(ds.x - 48.0f * s, std::max(450.0f * s, ds.x * 0.42f));

    struct Placed {
        Chip chip;
        float x, w, key_w;
    };
    std::vector<std::vector<Placed>> rows;
    std::vector<Placed> row;
    float row_w = 0.0f, max_row_w = 0.0f;
    for (const Chip& c : chips) {
        const float kw = TextW(font, key_size, c.key) + 2.0f * key_pad_x;
        const float lw = TextW(font, label_size, c.label);
        const float w = kw + key_gap + lw;
        if (!row.empty() && row_w + gapx + w > max_content) {
            rows.push_back(row);
            max_row_w = std::max(max_row_w, row_w);
            row.clear();
            row_w = 0.0f;
        }
        const float x = row.empty() ? 0.0f : row_w + gapx;
        row.push_back({c, x, w, kw});
        row_w = x + w;
    }
    if (!row.empty()) {
        rows.push_back(row);
        max_row_w = std::max(max_row_w, row_w);
    }

    const std::string suffix = captured ? "   |   F1 / Esc: free cursor   |   F4: hints"
                                        : "   |   F4: hints";
    const float header_w = TextW(font, label_size, title.c_str()) + TextW(font, label_size * 0.86f, suffix.c_str());
    const float content_w = std::max(max_row_w, header_w);
    const float panel_w = std::min(ds.x - 16.0f * s, content_w + 2.0f * pad);
    const float rows_h = float(rows.size()) * row_h + (rows.empty() ? 0.0f : float(rows.size() - 1) * gapy);
    const float panel_h = pad + header_h + fs * 0.45f + rows_h + pad;

    const float x1 = ds.x - 14.0f * s;
    const float y1 = ds.y - 14.0f * s;
    const float x0 = x1 - panel_w;
    const float y0 = y1 - panel_h;

    const ImU32 col_bg = IM_COL32(9, 10, 13, 198);
    const ImU32 col_border = lock_on ? IM_COL32(236, 186, 64, 230) : IM_COL32(170, 44, 34, 220);
    const ImU32 col_bar = lock_on ? IM_COL32(244, 196, 72, 255) : IM_COL32(190, 44, 34, 255);
    const float radius = 8.0f * s;
    dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x1, y1), col_bg, radius);
    dl->AddRect(ImVec2(x0 + 2.0f * s, y0 + 2.0f * s), ImVec2(x1 - 2.0f * s, y1 - 2.0f * s), IM_COL32(0, 0, 0, 160),
                6.0f * s, 0, 1.0f * s);
    dl->AddRect(ImVec2(x0, y0), ImVec2(x1, y1), col_border, radius, 0, 1.4f * s);
    dl->AddRectFilled(ImVec2(x0 + 2.0f * s, y0 + 2.0f * s), ImVec2(x0 + 6.0f * s, y1 - 2.0f * s), col_bar, 3.0f * s);

    const float tx = x0 + pad + 3.0f * s;
    float y = y0 + pad;
    const float title_sz = label_size;
    const float ts = font->CalcTextSizeA(title_sz, FLT_MAX, 0.0f, title.c_str()).y;
    const ImU32 title_col = lock_on ? IM_COL32(248, 208, 88, 255) : IM_COL32(240, 232, 218, 255);
    dl->AddText(font, title_sz, ImVec2(tx, y + (header_h - ts) * 0.5f - 1.0f * s), title_col, title.c_str());
    const float sx = tx + TextW(font, title_sz, title.c_str());
    dl->AddText(font, title_sz * 0.86f, ImVec2(sx, y + (header_h - ts) * 0.5f + 1.0f * s),
                IM_COL32(168, 170, 174, 255), suffix.c_str());
    y += header_h + fs * 0.45f;

    for (const auto& r : rows) {
        float x = tx;
        for (const Placed& p : r) {
            const float kh = fs * 1.28f;
            const float ky = y + (row_h - kh) * 0.5f;
            const ImU32 key_bg = p.chip.active ? IM_COL32(242, 196, 72, 255) : IM_COL32(36, 38, 45, 245);
            const ImU32 key_bd = p.chip.active ? IM_COL32(255, 232, 146, 255) : IM_COL32(112, 116, 124, 255);
            const ImU32 key_fg = p.chip.active ? IM_COL32(16, 14, 10, 255) : IM_COL32(240, 240, 234, 255);
            dl->AddRectFilled(ImVec2(x, ky), ImVec2(x + p.key_w, ky + kh), key_bg, 4.0f * s);
            dl->AddRect(ImVec2(x, ky), ImVec2(x + p.key_w, ky + kh), key_bd, 4.0f * s, 0, 1.0f * s);
            const ImVec2 kts = font->CalcTextSizeA(key_size, FLT_MAX, 0.0f, p.chip.key);
            dl->AddText(font, key_size, ImVec2(x + (p.key_w - kts.x) * 0.5f, ky + (kh - kts.y) * 0.5f), key_fg,
                        p.chip.key);
            const float lx = x + p.key_w + key_gap;
            const float lts = font->CalcTextSizeA(label_size, FLT_MAX, 0.0f, p.chip.label).y;
            const ImU32 label_col = p.chip.active ? IM_COL32(255, 224, 132, 255) : IM_COL32(226, 224, 216, 255);
            dl->AddText(font, label_size, ImVec2(lx, y + (row_h - lts) * 0.5f), label_col, p.chip.label);
            x += p.w + gapx;
        }
        y += row_h + gapy;
    }
}

}  // namespace warriors

namespace app {

bool PcOverlayShown() {
    const Settings& st = Get();
    return st.keyboard_controls && st.pc_hints && !warriors::g_auto_hidden;
}

void TogglePcOverlay() {
    const bool shown = PcOverlayShown();
    warriors::g_auto_armed = false;
    warriors::g_auto_hidden = false;
    warriors::g_auto_hide_at = 0.0;
    Get().pc_hints = !shown;
    Save();
}

}  // namespace app
