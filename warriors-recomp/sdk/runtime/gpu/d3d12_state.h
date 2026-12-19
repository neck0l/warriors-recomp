#pragma once
// M3 GPU state DTOs for the D3D12 backend. No COM pointers cross the snapshot boundary; targets carry the exact
// resource description and raw copyable-footprint bytes (colour and depth alike). Kept free of device/COM
// dependencies so the DTO round trip and validation can be tested without a D3D12 device.
#include <d3d12.h>

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

#include "kernel/memory.h"
#include "state/snapshot.h"

namespace gpu {

constexpr uint32_t kD3d12StateFormat = 0x44333132u;  // "D312"
constexpr uint32_t kD3d12StateVersion = 1;
constexpr uint32_t kD3d12StateFrames = 3;  // present_fence_ has kFrames + 1 entries
constexpr uint32_t kD3d12StateQueries = 8192;
constexpr uint32_t kMaxSavedTargets = 4096;
constexpr uint32_t kMaxSavedQueries = 65536;
constexpr uint32_t kMaxSavedReports = 65536;
// Per-target raw bytes stay well below SnapshotLimits::max_chunk_bytes (512 MiB); the total raw+read bytes
// across all targets are capped so the GPU chunk cannot approach the container chunk limit.
constexpr uint64_t kMaxSavedRawBytes = 256ull << 20;
constexpr uint64_t kMaxSavedTotalRawBytes = 384ull << 20;
constexpr DXGI_FORMAT kD3d12StateDepthTypeless = DXGI_FORMAT_R32G8X24_TYPELESS;
constexpr DXGI_FORMAT kD3d12StateDepthFormat = DXGI_FORMAT_D32_FLOAT_S8X24_UINT;

// the last targets EnsureTarget and FindTarget marked used, so target_used_ is written once a frame each
struct UsedTarget {
    uint32_t data = 0;
    uint64_t frame = UINT64_MAX;
};

// The recent-target ring cursor is always stored as an index into the ring (0..size-1), so captures validate even
// after many distinct target uses or frames. Normalize on save/restore and advance modulo the ring size on use.
inline uint32_t D3d12NormalizeRecentCursor(uint32_t cursor, size_t count) {
    return count ? cursor % uint32_t(count) : 0;
}

// Returns false when the target was already recorded for this frame. Advances the cursor modulo the ring size.
inline bool D3d12RecordRecentTarget(std::array<UsedTarget, 4>& recent, uint32_t& cursor, uint32_t data, uint64_t frame) {
    for (const UsedTarget& u : recent)
        if (u.data == data && u.frame == frame) return false;
    cursor = D3d12NormalizeRecentCursor(cursor, recent.size());
    recent[cursor] = {data, frame};
    cursor = (cursor + 1) % uint32_t(recent.size());
    return true;
}

struct SavedTargetState {
    uint64_t key = 0;
    bool depth = false;
    uint32_t gw = 0, gh = 0, w = 0, h = 0;
    uint32_t fmt = 0;
    uint32_t data = 0, bytes = 0;
    uint32_t state = 0;
    bool drawn = false;
    float range = 1;
    uint64_t tag = ~0ull;
    uint64_t epoch = 0, sig = 0;
    std::vector<uint8_t> read;
    D3D12_RESOURCE_DESC desc{};
    std::vector<uint8_t> raw;
};

struct SavedQuery {
    uint32_t index = 0;
    float samples_per_pixel = 1;
};

struct SavedReport {
    uint32_t va = 0;
    std::vector<SavedQuery> queries;
    uint64_t fence = 0;
};

struct SavedD3d12State {
    uint32_t guest_w = 0, guest_h = 0;
    uint64_t frame = 0, presents = 0, fence_value = 0, query_next = 0;
    bool gamma = false, ramp_dirty = false;
    uint8_t ramp[768] = {};
    std::vector<std::pair<uint32_t, uint64_t>> target_used;
    std::array<UsedTarget, 4> recent_used{};
    uint32_t recent_used_next = 0;
    std::vector<SavedTargetState> targets;
    std::vector<SavedQuery> counted;
    std::vector<SavedReport> reports;
    std::array<uint64_t, kD3d12StateFrames + 1> present_fence{};
    uint64_t presents_seen = 0;
    std::vector<std::pair<uint32_t, uint64_t>> query_counts;
};

inline uint32_t D3d12GuestPitch(uint32_t width) { return (width * 4 + 63) & ~63u; }

// D3D12 copyable footprints for depth-stencil formats use the depth plane row size (4 bytes per texel for
// R32G8X24/D24S8) and align RowPitch to 512; colour formats use their texel size and 256-byte RowPitch alignment.
inline bool D3d12DepthStencilFormat(DXGI_FORMAT f) {
    return f == DXGI_FORMAT_R32G8X24_TYPELESS || f == DXGI_FORMAT_D32_FLOAT_S8X24_UINT ||
           f == DXGI_FORMAT_D24_UNORM_S8_UINT;
}

// bytes per texel used by GetCopyableFootprints row size; 0 for formats targets never use
inline uint32_t D3d12TargetBpp(DXGI_FORMAT f) {
    switch (f) {
        case DXGI_FORMAT_R32G32B32A32_TYPELESS:
        case DXGI_FORMAT_R32G32B32A32_FLOAT:
        case DXGI_FORMAT_R32G32B32A32_UINT:
        case DXGI_FORMAT_R32G32B32A32_SINT: return 16;
        case DXGI_FORMAT_R32G32B32_TYPELESS:
        case DXGI_FORMAT_R32G32B32_FLOAT:
        case DXGI_FORMAT_R32G32B32_UINT:
        case DXGI_FORMAT_R32G32B32_SINT: return 12;
        case DXGI_FORMAT_R16G16B16A16_TYPELESS:
        case DXGI_FORMAT_R16G16B16A16_FLOAT:
        case DXGI_FORMAT_R16G16B16A16_UNORM:
        case DXGI_FORMAT_R16G16B16A16_UINT:
        case DXGI_FORMAT_R16G16B16A16_SNORM:
        case DXGI_FORMAT_R16G16B16A16_SINT:
        case DXGI_FORMAT_R32G32_TYPELESS:
        case DXGI_FORMAT_R32G32_FLOAT:
        case DXGI_FORMAT_R32G32_UINT:
        case DXGI_FORMAT_R32G32_SINT: return 8;
        case DXGI_FORMAT_R10G10B10A2_TYPELESS:
        case DXGI_FORMAT_R10G10B10A2_UNORM:
        case DXGI_FORMAT_R10G10B10A2_UINT:
        case DXGI_FORMAT_R11G11B10_FLOAT:
        case DXGI_FORMAT_R8G8B8A8_TYPELESS:
        case DXGI_FORMAT_R8G8B8A8_UNORM:
        case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
        case DXGI_FORMAT_R8G8B8A8_UINT:
        case DXGI_FORMAT_R8G8B8A8_SNORM:
        case DXGI_FORMAT_R8G8B8A8_SINT:
        case DXGI_FORMAT_B8G8R8A8_TYPELESS:
        case DXGI_FORMAT_B8G8R8A8_UNORM:
        case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
        case DXGI_FORMAT_B8G8R8X8_TYPELESS:
        case DXGI_FORMAT_B8G8R8X8_UNORM:
        case DXGI_FORMAT_B8G8R8X8_UNORM_SRGB:
        case DXGI_FORMAT_R16G16_TYPELESS:
        case DXGI_FORMAT_R16G16_FLOAT:
        case DXGI_FORMAT_R16G16_UNORM:
        case DXGI_FORMAT_R16G16_UINT:
        case DXGI_FORMAT_R16G16_SNORM:
        case DXGI_FORMAT_R16G16_SINT:
        case DXGI_FORMAT_R32_TYPELESS:
        case DXGI_FORMAT_D32_FLOAT:
        case DXGI_FORMAT_R32_FLOAT:
        case DXGI_FORMAT_R32_UINT:
        case DXGI_FORMAT_R32_SINT:
        case DXGI_FORMAT_R32G8X24_TYPELESS:
        case DXGI_FORMAT_D32_FLOAT_S8X24_UINT:
        case DXGI_FORMAT_D24_UNORM_S8_UINT: return 4;
        case DXGI_FORMAT_R8G8_TYPELESS:
        case DXGI_FORMAT_R8G8_UNORM:
        case DXGI_FORMAT_R8G8_UINT:
        case DXGI_FORMAT_R8G8_SNORM:
        case DXGI_FORMAT_R8G8_SINT:
        case DXGI_FORMAT_R16_TYPELESS:
        case DXGI_FORMAT_R16_FLOAT:
        case DXGI_FORMAT_D16_UNORM:
        case DXGI_FORMAT_R16_UNORM:
        case DXGI_FORMAT_R16_UINT:
        case DXGI_FORMAT_R16_SNORM:
        case DXGI_FORMAT_R16_SINT: return 2;
        case DXGI_FORMAT_R8_TYPELESS:
        case DXGI_FORMAT_R8_UNORM:
        case DXGI_FORMAT_R8_UINT:
        case DXGI_FORMAT_R8_SNORM:
        case DXGI_FORMAT_R8_SINT:
        case DXGI_FORMAT_A8_UNORM: return 1;
        default: return 0;
    }
}

// D3D12 GetCopyableFootprints total for one mip of an uncompressed 2D texture:
//   RowSizeInBytes = Width * bpp, RowPitch = align(RowSizeInBytes, 256 or 512 for depth-stencil),
//   TotalBytes = RowPitch * (Height - 1) + RowSizeInBytes.
// 0 when unsupported or above the per-target cap.
inline uint32_t D3d12TargetRawBytes(const D3D12_RESOURCE_DESC& d) {
    uint32_t bpp = D3d12TargetBpp(d.Format);
    if (!bpp || !d.Width || !d.Height || d.Width > 16384 || d.Height > 16384) return 0;
    uint64_t row_size = uint64_t(d.Width) * bpp;
    uint64_t align = D3d12DepthStencilFormat(d.Format) ? 512ull : 256ull;
    uint64_t row_pitch = (row_size + align - 1) & ~(align - 1);
    uint64_t total = row_pitch * (uint64_t(d.Height) - 1) + row_size;
    if (!total || total > kMaxSavedRawBytes) return 0;
    return uint32_t(total);
}

// Ramp helpers shared by capture normalization and snapshot validation. A zero ramp is the never-set default;
// gamma=false with a stored non-identity ramp is the state after Present (kept for GetGammaRamp only).
inline bool D3d12RampIdentity(const uint8_t* ramp) {
    for (int i = 0; i < 256; i++)
        if (ramp[i] != i || ramp[256 + i] != i || ramp[512 + i] != i) return false;
    return true;
}
inline bool D3d12RampZero(const uint8_t* ramp) {
    for (int i = 0; i < 768; i++)
        if (ramp[i]) return false;
    return true;
}
inline void D3d12NormalizeRampForSave(bool gamma, const uint8_t* ramp, uint8_t* out, bool* out_gamma) {
    bool identity = D3d12RampIdentity(ramp);
    bool zero = D3d12RampZero(ramp);
    if (!gamma || identity || zero) {
        for (int i = 0; i < 256; i++) {
            out[i] = uint8_t(i);
            out[256 + i] = uint8_t(i);
            out[512 + i] = uint8_t(i);
        }
        *out_gamma = false;
    } else {
        std::memcpy(out, ramp, 768);
        *out_gamma = true;
    }
}

inline bool D3d12ValidTargetState(uint32_t state, bool depth) {
    if (state == D3D12_RESOURCE_STATE_COMMON) return true;
    if (state == D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE || state == D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE ||
        state == D3D12_RESOURCE_STATE_COPY_SOURCE || state == D3D12_RESOURCE_STATE_COPY_DEST)
        return true;
    if (depth) return state == D3D12_RESOURCE_STATE_DEPTH_WRITE || state == D3D12_RESOURCE_STATE_DEPTH_READ;
    return state == D3D12_RESOURCE_STATE_RENDER_TARGET;
}

inline void WriteTargetDesc(state::SnapshotWriter& w, const D3D12_RESOURCE_DESC& d) {
    w.U32(uint32_t(d.Dimension));
    w.U64(d.Width);
    w.U32(d.Height);
    w.U32(d.DepthOrArraySize);
    w.U32(d.MipLevels);
    w.U32(uint32_t(d.Format));
    w.U32(d.SampleDesc.Count);
    w.U32(d.SampleDesc.Quality);
    w.U32(uint32_t(d.Layout));
    w.U32(uint32_t(d.Flags));
}

inline void ReadTargetDesc(state::SnapshotReader& r, D3D12_RESOURCE_DESC& d) {
    d = D3D12_RESOURCE_DESC{};
    d.Dimension = D3D12_RESOURCE_DIMENSION(r.U32());
    d.Width = r.U64();
    d.Height = r.U32();
    d.DepthOrArraySize = UINT16(r.U32());
    d.MipLevels = UINT16(r.U32());
    d.Format = DXGI_FORMAT(r.U32());
    d.SampleDesc.Count = r.U32();
    d.SampleDesc.Quality = r.U32();
    d.Layout = D3D12_TEXTURE_LAYOUT(r.U32());
    d.Flags = D3D12_RESOURCE_FLAGS(r.U32());
}

inline bool WriteD3d12State(state::SnapshotWriter& w, const SavedD3d12State& s, std::string* error) {
    try {
        w.U32(kD3d12StateFormat);
        w.U32(kD3d12StateVersion);
        w.U32(s.guest_w);
        w.U32(s.guest_h);
        w.U64(s.frame);
        w.U64(s.presents);
        w.U64(s.fence_value);
        w.U64(s.query_next);
        w.U8(s.gamma ? 1 : 0);
        w.U8(s.ramp_dirty ? 1 : 0);
        w.Raw(s.ramp, sizeof(s.ramp));
        w.U32(uint32_t(s.target_used.size()));
        for (auto& [data, frame] : s.target_used) {
            w.U32(data);
            w.U64(frame);
        }
        w.U32(uint32_t(s.recent_used.size()));
        for (auto& u : s.recent_used) {
            w.U32(u.data);
            w.U64(u.frame);
        }
        w.U32(s.recent_used_next);
        w.U32(uint32_t(s.targets.size()));
        for (auto& t : s.targets) {
            w.U64(t.key);
            w.U8(t.depth ? 1 : 0);
            w.U32(t.gw);
            w.U32(t.gh);
            w.U32(t.w);
            w.U32(t.h);
            w.U32(t.fmt);
            w.U32(t.data);
            w.U32(t.bytes);
            w.U32(t.state);
            w.U8(t.drawn ? 1 : 0);
            uint32_t rb;
            std::memcpy(&rb, &t.range, 4);
            w.U32(rb);
            w.U64(t.tag);
            w.U64(t.epoch);
            w.U64(t.sig);
            w.U32(uint32_t(t.read.size()));
            if (!t.read.empty()) w.Raw(t.read.data(), t.read.size());
            WriteTargetDesc(w, t.desc);
            w.U32(uint32_t(t.raw.size()));
            if (!t.raw.empty()) w.Raw(t.raw.data(), t.raw.size());
        }
        w.U32(uint32_t(s.counted.size()));
        for (auto& q : s.counted) {
            w.U32(q.index);
            uint32_t sb;
            std::memcpy(&sb, &q.samples_per_pixel, 4);
            w.U32(sb);
        }
        w.U32(uint32_t(s.reports.size()));
        for (auto& rp : s.reports) {
            w.U32(rp.va);
            w.U32(uint32_t(rp.queries.size()));
            for (auto& q : rp.queries) {
                w.U32(q.index);
                uint32_t sb;
                std::memcpy(&sb, &q.samples_per_pixel, 4);
                w.U32(sb);
            }
            w.U64(rp.fence);
        }
        w.U32(uint32_t(s.present_fence.size()));
        for (uint64_t v : s.present_fence) w.U64(v);
        w.U64(s.presents_seen);
        w.U32(uint32_t(s.query_counts.size()));
        for (auto& [idx, count] : s.query_counts) {
            w.U32(idx);
            w.U64(count);
        }
        return true;
    } catch (const std::exception& e) {
        if (error) *error = e.what();
        return false;
    }
}

inline bool ReadD3d12State(state::SnapshotReader& r, SavedD3d12State& s, const mem::GuestMemoryMap* map,
                           std::string* error) {
    auto fail = [&](const std::string& msg) {
        if (error) *error = msg;
        return false;
    };
    auto committed = [&](uint32_t va, uint32_t size) { return !map || mem::IsRangeCommitted(*map, va, size); };
    try {
        if (r.U32() != kD3d12StateFormat) return fail("GPU state has an unsupported format");
        if (r.U32() != kD3d12StateVersion) return fail("GPU state has an unsupported version");
        s = SavedD3d12State{};
        s.guest_w = r.U32();
        s.guest_h = r.U32();
        if (!s.guest_w || !s.guest_h || s.guest_w > 16384 || s.guest_h > 16384)
            return fail("GPU state has invalid guest dimensions");
        s.frame = r.U64();
        s.presents = r.U64();
        s.fence_value = r.U64();
        s.query_next = r.U64();
        uint8_t gamma = r.U8(), ramp_dirty = r.U8();
        if (gamma > 1 || ramp_dirty > 1) return fail("GPU state has invalid gamma flags");
        s.gamma = gamma != 0;
        s.ramp_dirty = ramp_dirty != 0;
        r.Raw(s.ramp, sizeof(s.ramp));
        // gamma=true requires an active non-identity ramp. gamma=false accepts the zero default, an identity ramp,
        // or a stored non-identity ramp (Present clears gamma but keeps the ramp for GetGammaRamp).
        if (s.gamma && (D3d12RampIdentity(s.ramp) || D3d12RampZero(s.ramp)))
            return fail("GPU state gamma flag requires a non-identity ramp");
        uint32_t used_count = r.U32();
        if (used_count > kMaxSavedTargets) return fail("GPU state target-use count exceeds limit");
        s.target_used.reserve(used_count);
        std::unordered_set<uint32_t> used_seen;
        for (uint32_t i = 0; i < used_count; i++) {
            uint32_t data = r.U32();
            uint64_t frame = r.U64();
            if (!data) return fail("GPU state has a zero target-use address");
            if (!used_seen.insert(data).second) return fail("GPU state has a duplicate target-use address");
            if (frame > s.frame) return fail("GPU state target-use frame is ahead of the saved frame");
            if (!committed(data, 4)) return fail("GPU state target-use address is not committed in snapshot memory");
            s.target_used.emplace_back(data, frame);
        }
        uint32_t recent_count = r.U32();
        if (recent_count != s.recent_used.size()) return fail("GPU state recent-target count is invalid");
        for (auto& u : s.recent_used) {
            u.data = r.U32();
            u.frame = r.U64();
            if (!u.data) {
                if (u.frame != UINT64_MAX) return fail("GPU state empty recent-target entry is invalid");
            } else {
                if (u.frame == UINT64_MAX || u.frame > s.frame)
                    return fail("GPU state recent-target frame is ahead of the saved frame");
                if (!committed(u.data, 4))
                    return fail("GPU state recent-target address is not committed in snapshot memory");
            }
        }
        s.recent_used_next = r.U32();
        if (s.recent_used_next >= s.recent_used.size()) return fail("GPU state recent-target cursor is invalid");
        uint32_t target_count = r.U32();
        if (target_count > kMaxSavedTargets) return fail("GPU state target count exceeds limit");
        s.targets.reserve(target_count);
        std::unordered_set<uint64_t> keys;
        uint64_t total_raw = 0;
        for (uint32_t i = 0; i < target_count; i++) {
            SavedTargetState t;
            t.key = r.U64();
            if (!keys.insert(t.key).second) return fail("GPU state has a duplicate target key");
            uint8_t depth = r.U8();
            if (depth > 1) return fail("GPU state target has an invalid depth flag");
            t.depth = depth != 0;
            t.gw = r.U32();
            t.gh = r.U32();
            t.w = r.U32();
            t.h = r.U32();
            t.fmt = r.U32();
            t.data = r.U32();
            t.bytes = r.U32();
            t.state = r.U32();
            uint8_t drawn = r.U8();
            if (drawn > 1) return fail("GPU state target has an invalid drawn flag");
            t.drawn = drawn != 0;
            uint32_t rb = r.U32();
            std::memcpy(&t.range, &rb, 4);
            t.tag = r.U64();
            t.epoch = r.U64();
            t.sig = r.U64();
            uint32_t read_size = r.U32();
            if (!t.gw || !t.gh || !t.w || !t.h || t.gw > 16384 || t.gh > 16384 || t.w > 16384 || t.h > 16384)
                return fail("GPU state target dimensions are invalid");
            uint32_t expect_read = t.gw * t.gh * 4;
            if (read_size && (t.depth || read_size != expect_read)) return fail("GPU state target read size is invalid");
            if (read_size > (256u << 20)) return fail("GPU state target read size exceeds limit");
            if (read_size) {
                t.read.resize(read_size);
                r.Raw(t.read.data(), read_size);
            }
            ReadTargetDesc(r, t.desc);
            uint32_t raw_size = r.U32();
            if (!raw_size || raw_size > kMaxSavedRawBytes) return fail("GPU state target raw size is invalid");
            t.raw.resize(raw_size);
            r.Raw(t.raw.data(), raw_size);
            if (!t.data || !t.bytes) return fail("GPU state target has no guest memory range");
            uint32_t expect_bytes = t.depth ? t.gw * t.gh * 4 : D3d12GuestPitch(t.gw) * t.gh;
            if (t.bytes != expect_bytes) return fail("GPU state target guest byte size is invalid");
            if (!committed(t.data, t.bytes)) return fail("GPU state target guest range is not committed in snapshot memory");
            if (!std::isfinite(t.range) || t.range <= 0) return fail("GPU state target range is invalid");
            if (!D3d12ValidTargetState(t.state, t.depth)) return fail("GPU state target resource state is invalid");
            if (t.desc.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D || t.desc.Width != t.w || t.desc.Height != t.h ||
                t.desc.DepthOrArraySize != 1 || t.desc.MipLevels != 1 || t.desc.SampleDesc.Count != 1 ||
                t.desc.SampleDesc.Quality != 0 || t.desc.Layout != D3D12_TEXTURE_LAYOUT_UNKNOWN)
                return fail("GPU state target resource description is invalid");
            if (t.depth) {
                if (t.desc.Format != kD3d12StateDepthTypeless ||
                    t.desc.Flags != D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL)
                    return fail("GPU state depth target resource description is invalid");
            } else {
                if (t.desc.Format != DXGI_FORMAT(t.fmt) || t.desc.Format == DXGI_FORMAT_UNKNOWN ||
                    t.desc.Flags != D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET)
                    return fail("GPU state colour target resource description is invalid");
            }
            uint32_t expect_raw = D3d12TargetRawBytes(t.desc);
            if (!expect_raw || raw_size != expect_raw)
                return fail("GPU state target raw size does not match its resource footprint");
            total_raw += uint64_t(raw_size) + uint64_t(read_size);
            if (total_raw > kMaxSavedTotalRawBytes) return fail("GPU state target raw bytes exceed total limit");
            // The shipped title installs no GPU extension, so target keys carry no extension alt bits: the key must
            // be exactly the base (data, depth, small-depth size) key. If an extension is added later, extend the
            // GPU state format to carry its alt bits explicitly rather than accepting opaque keys.
            uint64_t expect_key = (uint64_t(t.data) << 1) | (t.depth ? 1ull : 0ull);
            if (t.depth && (t.gw != s.guest_w || t.gh != s.guest_h))
                expect_key |= (uint64_t(t.gw) << 34) | (uint64_t(t.gh) << 48);
            if (t.key != expect_key) return fail("GPU state target key does not match its data/depth/size");
            s.targets.push_back(std::move(t));
        }
        uint32_t counted_count = r.U32();
        if (counted_count > kMaxSavedQueries) return fail("GPU state counted-query count exceeds limit");
        s.counted.reserve(counted_count);
        for (uint32_t i = 0; i < counted_count; i++) {
            SavedQuery q;
            q.index = r.U32();
            uint32_t sb = r.U32();
            std::memcpy(&q.samples_per_pixel, &sb, 4);
            if (q.index >= kD3d12StateQueries || !std::isfinite(q.samples_per_pixel) || q.samples_per_pixel <= 0)
                return fail("GPU state has an invalid counted query");
            s.counted.push_back(q);
        }
        uint32_t report_count = r.U32();
        if (report_count > kMaxSavedReports) return fail("GPU state report count exceeds limit");
        s.reports.reserve(report_count);
        for (uint32_t i = 0; i < report_count; i++) {
            SavedReport rp;
            rp.va = r.U32();
            if (!rp.va || !committed(rp.va, 16))
                return fail("GPU state report address is not committed in snapshot memory");
            uint32_t qc = r.U32();
            if (qc > kMaxSavedQueries) return fail("GPU state report query count exceeds limit");
            rp.queries.reserve(qc);
            for (uint32_t k = 0; k < qc; k++) {
                SavedQuery q;
                q.index = r.U32();
                uint32_t sb = r.U32();
                std::memcpy(&q.samples_per_pixel, &sb, 4);
                if (q.index >= kD3d12StateQueries || !std::isfinite(q.samples_per_pixel) || q.samples_per_pixel <= 0)
                    return fail("GPU state report has an invalid query");
                rp.queries.push_back(q);
            }
            rp.fence = r.U64();
            if (rp.fence > s.fence_value) return fail("GPU state report fence is ahead of the saved fence");
            s.reports.push_back(std::move(rp));
        }
        uint32_t pf_count = r.U32();
        if (pf_count != s.present_fence.size()) return fail("GPU state present-fence count is invalid");
        for (uint64_t& v : s.present_fence) {
            v = r.U64();
            if (v > s.fence_value) return fail("GPU state present fence is ahead of the saved fence");
        }
        s.presents_seen = r.U64();
        if (s.presents_seen > s.presents) return fail("GPU state presents-seen count is invalid");
        uint32_t qc_count = r.U32();
        if (qc_count > kMaxSavedQueries) return fail("GPU state query-count table exceeds limit");
        std::unordered_set<uint32_t> qc_seen;
        s.query_counts.reserve(qc_count);
        for (uint32_t i = 0; i < qc_count; i++) {
            uint32_t idx = r.U32();
            uint64_t count = r.U64();
            if (idx >= kD3d12StateQueries || !qc_seen.insert(idx).second)
                return fail("GPU state query-count table is invalid");
            s.query_counts.emplace_back(idx, count);
        }
        // Every pending counted draw/report query must have its saved counter in the query-count table.
        for (const auto& q : s.counted)
            if (!qc_seen.count(q.index)) return fail("GPU state counted query has no saved counter");
        for (const auto& rp : s.reports)
            for (const auto& q : rp.queries)
                if (!qc_seen.count(q.index)) return fail("GPU state report query has no saved counter");
        if (!r.AtEnd()) return fail("GPU state has trailing bytes");
        return true;
    } catch (const state::SnapshotError& e) {
        return fail(std::string("GPU state: ") + e.what());
    }
}

}  // namespace gpu
