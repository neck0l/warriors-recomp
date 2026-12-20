#pragma once
// CPU-side present-path planning: output viewport, box-filter tap counts and look-variant selection.
// Pure helpers (no device or COM dependencies) so they can be unit tested without a D3D12 device.
#include <algorithm>
#include <cmath>
#include <cstdint>

#include "app/app.h"

namespace present {

// Upper bound on box taps per axis for a present/readback downscale. render_percent is clamped to 400, so the
// vertical ratio is at most 4x and the anamorphic 16:9 horizontal ratio at most 3x, inside this bound.
inline constexpr uint32_t kMaxBlitTaps = 8;

// A resample ratio a hair over a whole number counts as that whole number (shared by present::TapsFor and
// CopyByDraw), so e.g. 2001 -> 1000 uses 2 taps rather than 3.
inline constexpr float kTapsSlack = 1e-3f;

// Centered 16:9 (widescreen) or 4:3 output viewport inside the swap chain, in whole pixels.
struct Viewport {
    uint32_t x = 0, y = 0, w = 0, h = 0;
};

inline Viewport FitViewport(uint32_t bb_w, uint32_t bb_h, bool wide) {
    Viewport v;
    const uint32_t aw = wide ? 16u : 4u;
    const uint32_t ah = wide ? 9u : 3u;
    // Fit (aw:ah) inside bb_w x bb_h rounded to the nearest pixel, then center.
    uint32_t w = uint32_t((uint64_t(bb_h) * aw + ah / 2) / ah);
    uint32_t h = bb_h;
    if (w > bb_w) {
        w = bb_w;
        h = uint32_t((uint64_t(bb_w) * ah + aw / 2) / aw);
    }
    v.w = w ? w : 1;
    v.h = h ? h : 1;
    v.x = (bb_w - v.w) / 2;
    v.y = (bb_h - v.h) / 2;
    return v;
}

// Box taps per axis for resampling src texels to dst texels: 1 when not downscaling, else ceil(src/dst) with
// kTapsSlack, capped at kMaxBlitTaps.
inline uint32_t TapsFor(uint32_t src, uint32_t dst) {
    if (!src || !dst || src <= dst) return 1;
    const float ratio = float(src) / float(dst);
    uint32_t taps = uint32_t(std::ceil(std::max(ratio, 1.0f) - kTapsSlack));
    if (taps < 1) taps = 1;
    if (taps > kMaxBlitTaps) taps = kMaxBlitTaps;
    return taps;
}

// How the front buffer (src_w x src_h) reaches the viewport-sized output (vw x vh).
struct ScalePlan {
    bool fsr = false;     // FSR1 chain selected: scale into the viewport-sized intermediate, then RCAS
    bool easu = false;    // pure upscale: EASU does the scaling; else a Blit box filter does
    uint32_t taps_x = 1;  // box taps per axis for the Blit (plain path, or the box + RCAS path)
    uint32_t taps_y = 1;
};

inline ScalePlan PlanScale(uint32_t src_w, uint32_t src_h, uint32_t vw, uint32_t vh, bool fsr_on) {
    ScalePlan p;
    const bool down = src_w > vw || src_h > vh;
    p.fsr = fsr_on;
    // EASU is a pure upscaler (1x..4x; either axis may stay 1x for the 16:9 anamorphic stretch). 1:1, mixed-axis
    // and larger-than-viewport cases go through the per-axis box (1x1 at 1:1) first, then RCAS sharpens the
    // viewport-sized result.
    p.easu = fsr_on && !down && (src_w < vw || src_h < vh);
    if (!p.easu) {
        p.taps_x = TapsFor(src_w, vw);
        p.taps_y = TapsFor(src_h, vh);
    }
    return p;
}

// Whether the look shader needs its 8-tap neighbourhood: filmic always uses the neighbourhood luma as its
// highlight-headroom gate; vivid only when scene_glow adds the warm glow. Off never runs the look shader.
inline bool LookNeedsNeighbourhood(app::PresentLook look, bool scene_glow) {
    return look == app::PresentLook::Filmic || (look == app::PresentLook::Vivid && scene_glow);
}

}  // namespace present
