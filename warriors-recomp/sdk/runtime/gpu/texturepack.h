#pragma once
// Pure helpers for the hi-res texture pack pipeline (no I/O, no D3D12, no WIC): sRGB + premultiplied-alpha box mip
// downsampling, DDS header/format/mip-chain validation (including BC5), pack byte-budget LRU policy, pack file name
// key parsing and the dump manifest JSON. Header-only so the runtime and focused unit tests share the exact code.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include <dxgiformat.h>

namespace gpu::texpack {

// ---- mip generation ---------------------------------------------------------------------------------------------
// Replacement images are uploaded as UNORM (no _SRGB view format): the bytes are authored/displayed as sRGB, so mip
// generation linearises the 8-bit colour channels with the piecewise sRGB EOTF before averaging, averages alpha
// linearly, and weights colour by alpha (premultiplied) so fully transparent texels never bleed colour into their
// neighbours (no dark halos on cutout edges). The result is encoded back to sRGB. The top level is never touched.

inline float SrgbToLinear(uint8_t v) {
    float c = v * (1.0f / 255.0f);
    return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
}

inline uint8_t LinearToSrgb8(float v) {
    if (!(v > 0.0f)) return 0;
    if (v >= 1.0f) return 255;
    float s = v <= 0.0031308f ? v * 12.92f : 1.055f * std::pow(v, 1.0f / 2.4f) - 0.055f;
    int i = int(s * 255.0f + 0.5f);
    return uint8_t(i < 0 ? 0 : i > 255 ? 255 : i);
}

inline const std::array<float, 256>& SrgbLut() {
    static const std::array<float, 256> lut = [] {
        std::array<float, 256> a{};
        for (int i = 0; i < 256; i++) a[size_t(i)] = SrgbToLinear(uint8_t(i));
        return a;
    }();
    return lut;
}

struct BoxTap {
    uint32_t index = 0;
    float weight = 0.0f;
};

// Area-exact box filter taps for destination pixel dst (of dst_n) from src_n source samples: the destination covers
// [dst*src_n/dst_n, (dst+1)*src_n/dst_n) and each overlapped source pixel contributes its fractional overlap,
// normalised so the weights sum to 1. For the mip chain dst_n = max(src_n/2, 1), so at most 3 taps per axis
// (odd sizes such as 5 -> 2 use weights 0.4/0.4/0.2 and 0.2/0.4/0.4; 3 -> 1 averages all three evenly).
inline uint32_t BoxTaps(uint32_t dst, uint32_t dst_n, uint32_t src_n, BoxTap* taps) {
    double a = double(dst) * src_n / dst_n;
    double b = double(dst + 1) * src_n / dst_n;
    double len = b - a;
    uint32_t n = 0;
    uint32_t i0 = uint32_t(std::floor(a));
    uint32_t i1 = std::min(src_n, uint32_t(std::ceil(b)));
    for (uint32_t i = i0; i < i1 && n < 4; i++) {
        double overlap = std::min(b, double(i + 1)) - std::max(a, double(i));
        if (overlap > 0.0) taps[n++] = BoxTap{i, float(overlap / len)};
    }
    return n;
}

// One level of 8-bit colour+alpha pixels (bytes 0..2 colour in B,G,R or R,G,B order, byte 3 alpha; both layouts are
// handled identically because channels stay in place).
struct Level {
    std::vector<uint8_t> px;
    uint32_t pitch = 0;
};

// Exact area box downsample from w x h to dw x dh. Colour channels are linearised from sRGB, weighted by linear
// alpha and averaged (premultiplied), then divided by the averaged alpha and re-encoded to sRGB; alpha is averaged
// linearly. A fully transparent destination texel (alpha 0) becomes (0, 0, 0, 0).
inline void DownsampleMip(const uint8_t* src, uint32_t src_pitch, uint32_t w, uint32_t h, uint8_t* dst,
                          uint32_t dst_pitch, uint32_t dw, uint32_t dh) {
    const auto& lut = SrgbLut();
    std::array<BoxTap, 4> xt{}, yt{};
    for (uint32_t y = 0; y < dh; y++) {
        uint32_t ny = BoxTaps(y, dh, h, yt.data());
        for (uint32_t x = 0; x < dw; x++) {
            uint32_t nx = BoxTaps(x, dw, w, xt.data());
            float sum[3] = {0.0f, 0.0f, 0.0f};
            float alpha = 0.0f;
            for (uint32_t j = 0; j < ny; j++) {
                const uint8_t* row = src + size_t(yt[j].index) * src_pitch;
                float wy = yt[j].weight;
                for (uint32_t i = 0; i < nx; i++) {
                    const uint8_t* p = row + size_t(xt[i].index) * 4;
                    float wt = xt[i].weight * wy;
                    float a = p[3] * (1.0f / 255.0f);
                    float wa = wt * a;
                    sum[0] += lut[p[0]] * wa;
                    sum[1] += lut[p[1]] * wa;
                    sum[2] += lut[p[2]] * wa;
                    alpha += wa;
                }
            }
            uint8_t* o = dst + size_t(y) * dst_pitch + size_t(x) * 4;
            for (uint32_t c = 0; c < 3; c++) o[c] = alpha > 0.0f ? LinearToSrgb8(sum[c] / alpha) : 0;
            int a8 = int(alpha * 255.0f + 0.5f);
            o[3] = uint8_t(a8 < 0 ? 0 : a8 > 255 ? 255 : a8);
        }
    }
}

// Appends the rest of the mip chain after levels.back() (which must be w x h) down to 1x1, level by level, using
// DownsampleMip between consecutive levels. The number of appended levels matches FullChain(w, h) - 1.
inline void AppendMipChain(std::vector<Level>& levels, uint32_t w, uint32_t h) {
    while (w > 1 || h > 1) {
        uint32_t hw = std::max(w / 2, 1u);
        uint32_t hh = std::max(h / 2, 1u);
        Level next;
        next.pitch = hw * 4;
        next.px.resize(size_t(hw) * hh * 4);
        const Level& src = levels.back();
        DownsampleMip(src.px.data(), src.pitch, w, h, next.px.data(), next.pitch, hw, hh);
        levels.push_back(std::move(next));
        w = hw;
        h = hh;
    }
}

// ---- pack file names --------------------------------------------------------------------------------------------

constexpr size_t kKeyDigits = 16;

// the 16 hex digit underscore-separated part of a name such as 256x256_0123456789abcdef_DXT1; 0 without one
inline uint64_t KeyInName(const std::wstring& stem) {
    size_t start = 0;
    while (start < stem.size()) {
        size_t end = std::min(stem.find(L'_', start), stem.size());
        std::wstring part = stem.substr(start, end - start);
        if (part.size() == kKeyDigits && part.find_first_not_of(L"0123456789abcdefABCDEF") == std::wstring::npos) {
            return std::wcstoull(part.c_str(), nullptr, 16);
        }
        start = end + 1;
    }
    return 0;
}

// ---- formats and DDS validation --------------------------------------------------------------------------------

constexpr uint32_t kMaxSide = 16384;  // D3D12's 2D texture limit
constexpr uint32_t kDumpDds = 1;      // texture_dump_format

constexpr uint32_t FourCC(const char (&s)[5]) {
    return uint32_t(uint8_t(s[0])) | uint32_t(uint8_t(s[1])) << 8 | uint32_t(uint8_t(s[2])) << 16 |
           uint32_t(uint8_t(s[3])) << 24;
}

// "DDS " then DDS_HEADER, byte offsets from the file start; DDS_HEADER_DXT10 follows when the FourCC is DX10
constexpr uint32_t kDdsMagic = FourCC("DDS ");
constexpr size_t kDdsSize = 4;
constexpr size_t kDdsFlags = 8;
constexpr size_t kDdsHeight = 12;
constexpr size_t kDdsWidth = 16;
constexpr size_t kDdsPitch = 20;
constexpr size_t kDdsDepth = 24;
constexpr size_t kDdsMipCount = 28;
constexpr size_t kDdsPixelSize = 76;
constexpr size_t kDdsPixelFlags = 80;
constexpr size_t kDdsFourCC = 84;
constexpr size_t kDdsBitCount = 88;
constexpr size_t kDdsRedMask = 92;
constexpr size_t kDdsGreenMask = 96;
constexpr size_t kDdsBlueMask = 100;
constexpr size_t kDdsAlphaMask = 104;
constexpr size_t kDdsCaps = 108;
constexpr size_t kDdsCaps2 = 112;
constexpr size_t kDdsHeaderBytes = 128;
constexpr size_t kDx10Format = 128;
constexpr size_t kDx10Dimension = 132;
constexpr size_t kDx10Misc = 136;
constexpr size_t kDx10ArraySize = 140;
constexpr size_t kDx10HeaderBytes = 148;

// DDS_HEADER field values
constexpr uint32_t kDdsHeaderSize = 124;
constexpr uint32_t kDdsPixelFormatSize = 32;
constexpr uint32_t kDdsdRequired = 0x1007;  // caps, height, width, pixel format
constexpr uint32_t kDdsdPitch = 0x8;
constexpr uint32_t kDdsdMipCount = 0x20000;
constexpr uint32_t kDdsdLinearSize = 0x80000;
constexpr uint32_t kDdsdDepth = 0x800000;  // legacy volume/depth texture flag
constexpr uint32_t kDdpfAlphaPixels = 0x1;
constexpr uint32_t kDdpfFourCC = 0x4;
constexpr uint32_t kDdpfRgb = 0x40;
constexpr uint32_t kDdpfKnown = kDdpfAlphaPixels | kDdpfFourCC | kDdpfRgb;
constexpr uint32_t kCapsComplex = 0x8;
constexpr uint32_t kCapsTexture = 0x1000;
constexpr uint32_t kCapsMipmap = 0x400000;
constexpr uint32_t kCaps2Cube = 0x200;          // DDSCAPS2_CUBEMAP
constexpr uint32_t kCaps2CubeFaces = 0xFC00;    // the six DDSCAPS2_CUBEMAP_*FACE bits
constexpr uint32_t kCaps2Volume = 0x200000;     // DDSCAPS2_VOLUME
constexpr uint32_t kRedOfBgra = 0x00FF0000;
constexpr uint32_t kGreenMask = 0x0000FF00;
constexpr uint32_t kBlueOfBgra = 0x000000FF;
constexpr uint32_t kRedOfRgba = 0x000000FF;
constexpr uint32_t kBlueOfRgba = 0x00FF0000;
constexpr uint32_t kAlphaMask = 0xFF000000;
constexpr uint32_t kDx10Texture2D = 3;  // D3D10_RESOURCE_DIMENSION_TEXTURE2D
constexpr uint32_t kDx10MiscTextureCube = 0x4;

inline uint32_t Read32(const uint8_t* b, size_t at) {
    uint32_t v;
    std::memcpy(&v, b + at, 4);
    return v;
}

inline bool IsUncompressed(DXGI_FORMAT f) {
    return f == DXGI_FORMAT_B8G8R8A8_UNORM || f == DXGI_FORMAT_R8G8B8A8_UNORM;
}

inline bool IsBlockCompressed(DXGI_FORMAT f) {
    switch (f) {
        case DXGI_FORMAT_BC1_UNORM:
        case DXGI_FORMAT_BC2_UNORM:
        case DXGI_FORMAT_BC3_UNORM:
        case DXGI_FORMAT_BC5_UNORM:
        case DXGI_FORMAT_BC7_UNORM: return true;
        default: return false;
    }
}

// tightly packed level pitch and row/block-row count; false for a format packs cannot use
inline bool LevelShape(DXGI_FORMAT f, uint32_t w, uint32_t h, uint32_t& pitch, uint32_t& rows) {
    uint32_t blocks_x = std::max(1u, (w + 3) / 4);
    uint32_t blocks_y = std::max(1u, (h + 3) / 4);
    switch (f) {
        case DXGI_FORMAT_BC1_UNORM: pitch = blocks_x * 8; rows = blocks_y; return true;
        case DXGI_FORMAT_BC2_UNORM:
        case DXGI_FORMAT_BC3_UNORM:
        case DXGI_FORMAT_BC5_UNORM:
        case DXGI_FORMAT_BC7_UNORM: pitch = blocks_x * 16; rows = blocks_y; return true;
        case DXGI_FORMAT_B8G8R8A8_UNORM:
        case DXGI_FORMAT_R8G8B8A8_UNORM: pitch = w * 4; rows = h; return true;
        default: return false;
    }
}

// number of mip levels in a complete chain (level 0 down to 1x1)
inline uint32_t FullChain(uint32_t w, uint32_t h) {
    uint32_t n = 1;
    while ((std::max(w, h) >> n) > 0) n++;
    return n;
}

// bytes of a complete or partial resource: sum over levels of that level's tightly packed rows
inline uint64_t SurfaceBytes(DXGI_FORMAT f, uint32_t w, uint32_t h, uint32_t levels) {
    uint64_t total = 0;
    for (uint32_t l = 0; l < levels; l++) {
        uint32_t pitch = 0, rows = 0;
        if (!LevelShape(f, std::max(w >> l, 1u), std::max(h >> l, 1u), pitch, rows)) return 0;
        total += uint64_t(pitch) * rows;
    }
    return total;
}

inline const char* DxgiShortName(DXGI_FORMAT f) {
    switch (f) {
        case DXGI_FORMAT_BC1_UNORM: return "BC1";
        case DXGI_FORMAT_BC2_UNORM: return "BC2";
        case DXGI_FORMAT_BC3_UNORM: return "BC3";
        case DXGI_FORMAT_BC5_UNORM: return "BC5";
        case DXGI_FORMAT_BC7_UNORM: return "BC7";
        case DXGI_FORMAT_B8G8R8A8_UNORM: return "BGRA8";
        case DXGI_FORMAT_R8G8B8A8_UNORM: return "RGBA8";
        default: return "unknown";
    }
}

// compact byte size for logs: MB with two decimals from 1 MiB, else KB with one decimal
inline std::string SizeText(uint64_t bytes) {
    char buf[32];
    if (bytes >= (1ull << 20)) {
        std::snprintf(buf, sizeof(buf), "%.2f MB", double(bytes) / 1048576.0);
    } else {
        std::snprintf(buf, sizeof(buf), "%.1f KB", double(bytes) / 1024.0);
    }
    return buf;
}

// What ValidateDds learns from a DDS file: format, dimensions, declared/validated mip chain and where the tightly
// packed level data starts.
struct DdsInfo {
    DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t levels = 0;       // mip levels the file declares (validated against the full chain)
    uint32_t chain = 0;        // full chain length for width x height
    size_t data_offset = 0;    // 128, or 148 with a DX10 header
    size_t data_bytes = 0;     // sum of every level's tightly packed bytes
    bool dx10 = false;
    bool compressed = false;
    bool opaque_alpha = false;  // legacy RGB without DDPF_ALPHAPIXELS: alpha bytes forced to 0xFF
    bool full_chain = false;    // levels == chain
    bool single_mip_bc = false; // valid BC image with one level only: loader generates no BC mips
};

// Strict header/format/dimension/mip-chain validation. `data` holds the first `have` bytes of a file whose total
// size is `file_size` (for a full read have == file_size; a header probe passes the first 128/148 bytes and the real
// file size). Returns false and a specific reason for malformed/unsupported/truncated files. Trailing bytes after
// the declared levels are allowed.
inline bool ValidateDds(const uint8_t* data, size_t have, size_t file_size, DdsInfo& out, std::string& reason) {
    out = {};
    char msg[192];
    auto fail = [&](std::string r) {
        reason = std::move(r);
        return false;
    };
    if (file_size < kDdsHeaderBytes) {
        std::snprintf(msg, sizeof(msg), "truncated DDS header (%zu bytes, need 128)", file_size);
        return fail(msg);
    }
    if (have < kDdsHeaderBytes) return fail("could not read the 128-byte DDS header");
    if (Read32(data, 0) != kDdsMagic) return fail("bad magic (not 'DDS ')");
    if (Read32(data, kDdsSize) != kDdsHeaderSize) {
        std::snprintf(msg, sizeof(msg), "bad DDS_HEADER size %u (need 124)", Read32(data, kDdsSize));
        return fail(msg);
    }
    uint32_t flags = Read32(data, kDdsFlags);
    if ((flags & kDdsdRequired) != kDdsdRequired) {
        std::snprintf(msg, sizeof(msg), "header flags 0x%x miss required caps|height|width|pixelformat (0x1007)", flags);
        return fail(msg);
    }
    uint32_t w = Read32(data, kDdsWidth);
    uint32_t h = Read32(data, kDdsHeight);
    if (!w || !h) {
        std::snprintf(msg, sizeof(msg), "invalid dimensions %ux%u (must be at least 1x1)", w, h);
        return fail(msg);
    }
    if (w > kMaxSide || h > kMaxSide) {
        std::snprintf(msg, sizeof(msg), "dimensions %ux%u exceed the %u limit", w, h, kMaxSide);
        return fail(msg);
    }
    // legacy (non-DX10) cube/volume markers in dwDepth and dwCaps2: packs are 2D only, so reject explicitly rather than
    // silently loading face 0 / slice 0 as a 2D image
    uint32_t depth = Read32(data, kDdsDepth);
    uint32_t caps2 = Read32(data, kDdsCaps2);
    uint32_t face_bits = caps2 & kCaps2CubeFaces;
    if ((caps2 & kCaps2Cube) || face_bits) {
        uint32_t faces = 0;
        for (uint32_t b = face_bits; b; b &= b - 1) faces++;
        if ((caps2 & kCaps2Cube) && face_bits == kCaps2CubeFaces) {
            return fail("cubemaps are not supported (all 6 cube faces set with DDSCAPS2_CUBEMAP)");
        }
        if (caps2 & kCaps2Cube) {
            std::snprintf(msg, sizeof(msg),
                          "cubemaps are not supported (partial/mixed cubemap: %u of 6 face flags with DDSCAPS2_CUBEMAP)",
                          faces);
            return fail(msg);
        }
        std::snprintf(msg, sizeof(msg),
                      "cubemaps are not supported (%u of 6 cube face flags set without DDSCAPS2_CUBEMAP)", faces);
        return fail(msg);
    }
    if ((flags & kDdsdDepth) || depth > 1 || (caps2 & kCaps2Volume)) {
        std::string detail = "dwDepth=" + std::to_string(depth);
        if (flags & kDdsdDepth) detail += ", DDSD_DEPTH";
        if (caps2 & kCaps2Volume) detail += ", DDSCAPS2_VOLUME";
        std::snprintf(msg, sizeof(msg), "volume/depth textures are not supported (%s)", detail.c_str());
        return fail(msg);
    }
    if (Read32(data, kDdsPixelSize) != kDdsPixelFormatSize) {
        std::snprintf(msg, sizeof(msg), "bad DDS_PIXELFORMAT size %u (need 32)", Read32(data, kDdsPixelSize));
        return fail(msg);
    }
    uint32_t pf = Read32(data, kDdsPixelFlags);
    uint32_t cc = Read32(data, kDdsFourCC);
    DXGI_FORMAT fmt = DXGI_FORMAT_UNKNOWN;
    size_t data_offset = kDdsHeaderBytes;
    bool dx10 = false;
    bool opaque = false;
    if (pf & ~kDdpfKnown) {
        std::snprintf(msg, sizeof(msg), "unsupported pixel format flags 0x%x", pf);
        return fail(msg);
    }
    if ((pf & kDdpfFourCC) && (pf & kDdpfRgb)) return fail("pixel format sets both FourCC and RGB flags");
    if (pf & kDdpfFourCC) {
        if (cc == FourCC("DXT1")) {
            fmt = DXGI_FORMAT_BC1_UNORM;
        } else if (cc == FourCC("DXT3")) {
            fmt = DXGI_FORMAT_BC2_UNORM;
        } else if (cc == FourCC("DXT5")) {
            fmt = DXGI_FORMAT_BC3_UNORM;
        } else if (cc == FourCC("DX10")) {
            if (file_size < kDx10HeaderBytes) {
                std::snprintf(msg, sizeof(msg), "truncated DX10 header (%zu bytes, need 148)", file_size);
                return fail(msg);
            }
            if (have < kDx10HeaderBytes) return fail("could not read the 20-byte DX10 header");
            uint32_t df = Read32(data, kDx10Format);
            DXGI_FORMAT cand = DXGI_FORMAT(df);
            uint32_t p = 0, r = 0;
            if (!LevelShape(cand, 1, 1, p, r)) {
                std::snprintf(msg, sizeof(msg), "unsupported DX10 DXGI format %u", df);
                return fail(msg);
            }
            uint32_t dim = Read32(data, kDx10Dimension);
            uint32_t misc = Read32(data, kDx10Misc);
            uint32_t array = Read32(data, kDx10ArraySize);
            if (dim != kDx10Texture2D) {
                std::snprintf(msg, sizeof(msg), "DX10 resource dimension %u is not TEXTURE2D", dim);
                return fail(msg);
            }
            if (misc != 0) {
                std::snprintf(msg, sizeof(msg), "unsupported DX10 misc flag 0x%x%s", misc,
                              (misc & kDx10MiscTextureCube) ? " (cubemaps are not supported)" : "");
                return fail(msg);
            }
            if (array != 1) {
                std::snprintf(msg, sizeof(msg), "unsupported DX10 array size %u (must be 1)", array);
                return fail(msg);
            }
            fmt = cand;
            dx10 = true;
            data_offset = kDx10HeaderBytes;
        } else {
            char text[5] = {char(cc & 0xFF), char((cc >> 8) & 0xFF), char((cc >> 16) & 0xFF), char((cc >> 24) & 0xFF), 0};
            std::snprintf(msg, sizeof(msg), "unsupported FourCC '%s'", text);
            return fail(msg);
        }
    } else if (pf & kDdpfRgb) {
        uint32_t bits = Read32(data, kDdsBitCount);
        if (bits != 32) {
            std::snprintf(msg, sizeof(msg), "unsupported RGB bit count %u (only 32-bit BGRA8/RGBA8)", bits);
            return fail(msg);
        }
        uint32_t rm = Read32(data, kDdsRedMask);
        uint32_t gm = Read32(data, kDdsGreenMask);
        uint32_t bm = Read32(data, kDdsBlueMask);
        uint32_t am = Read32(data, kDdsAlphaMask);
        if (rm == kRedOfBgra && gm == kGreenMask && bm == kBlueOfBgra) {
            fmt = DXGI_FORMAT_B8G8R8A8_UNORM;
        } else if (rm == kRedOfRgba && gm == kGreenMask && bm == kBlueOfRgba) {
            fmt = DXGI_FORMAT_R8G8B8A8_UNORM;
        } else {
            std::snprintf(msg, sizeof(msg), "unsupported RGB channel masks (R=0x%08x G=0x%08x B=0x%08x)", rm, gm, bm);
            return fail(msg);
        }
        if (pf & kDdpfAlphaPixels) {
            if (am != kAlphaMask) {
                std::snprintf(msg, sizeof(msg), "DDPF_ALPHAPIXELS with alpha mask 0x%08x (need 0xFF000000)", am);
                return fail(msg);
            }
        } else {
            opaque = true;
        }
    } else {
        std::snprintf(msg, sizeof(msg), "unsupported pixel format flags 0x%x (need FourCC or RGB)", pf);
        return fail(msg);
    }

    bool compressed = IsBlockCompressed(fmt);
    if (compressed && ((w | h) & 3)) {
        std::snprintf(msg, sizeof(msg), "BC image dimensions %ux%u are not multiples of 4", w, h);
        return fail(msg);
    }
    uint32_t chain = FullChain(w, h);
    uint32_t declared = Read32(data, kDdsMipCount);
    uint32_t levels = 1;
    if (flags & kDdsdMipCount) {
        if (declared == 0) return fail("DDSD_MIPMAPCOUNT is set but the mip count is 0");
        if (declared > chain) {
            std::snprintf(msg, sizeof(msg), "mip count %u exceeds the full chain of %u for %ux%u", declared, chain, w, h);
            return fail(msg);
        }
        levels = declared;
    } else if (declared > 1) {
        std::snprintf(msg, sizeof(msg), "mip count %u is set without DDSD_MIPMAPCOUNT", declared);
        return fail(msg);
    }
    size_t total = 0;
    for (uint32_t l = 0; l < levels; l++) {
        uint32_t pitch = 0, rows = 0;
        LevelShape(fmt, std::max(w >> l, 1u), std::max(h >> l, 1u), pitch, rows);
        total += size_t(pitch) * rows;
    }
    if (data_offset > file_size || total > file_size - data_offset) {
        size_t payload_have = data_offset <= file_size ? file_size - data_offset : 0;
        std::snprintf(msg, sizeof(msg),
                      "truncated pixel data: payload has %zu bytes, needs %zu bytes for %u levels (file has %zu bytes "
                      "total including the %zu-byte header)",
                      payload_have, total, levels, file_size, data_offset);
        return fail(msg);
    }
    out.format = fmt;
    out.width = w;
    out.height = h;
    out.levels = levels;
    out.chain = chain;
    out.data_offset = data_offset;
    out.data_bytes = total;
    out.dx10 = dx10;
    out.compressed = compressed;
    out.opaque_alpha = opaque;
    out.full_chain = levels == chain;
    out.single_mip_bc = compressed && levels == 1 && chain > 1;
    reason.clear();
    return true;
}

// ---- pack texture LRU byte budget ------------------------------------------------------------------------------

// Tracks GPU bytes of cached pack images with least-recently-used eviction. Limit 0 means unlimited. Callers pass
// monotonically increasing ticks (Touch/Insert); ties sort by key for deterministic eviction. PlanEvictions never
// proposes `protect_key` (the image being uploaded/used) so a single image bigger than the whole budget is kept
// until another image replaces it; victims are returned least recently used first until the cache fits the budget.
class PackBudget {
  public:
    struct Entry {
        uint64_t bytes = 0;
        uint64_t used = 0;
    };

    void SetLimit(uint64_t bytes) { limit_ = bytes; }
    uint64_t Limit() const { return limit_; }
    uint64_t Bytes() const { return bytes_; }
    size_t Count() const { return entries_.size(); }
    bool Contains(uint64_t key) const { return entries_.find(key) != entries_.end(); }
    uint64_t BytesOf(uint64_t key) const {
        auto it = entries_.find(key);
        return it == entries_.end() ? 0 : it->second.bytes;
    }
    void Clear() {
        entries_.clear();
        bytes_ = 0;
    }

    // false when the key is already cached (use Touch); otherwise adds it and returns true
    bool Insert(uint64_t key, uint64_t bytes, uint64_t tick) {
        auto [it, added] = entries_.emplace(key, Entry{bytes, tick});
        if (!added) return false;
        bytes_ += bytes;
        return true;
    }

    bool Touch(uint64_t key, uint64_t tick) {
        auto it = entries_.find(key);
        if (it == entries_.end()) return false;
        it->second.used = tick;
        return true;
    }

    bool Remove(uint64_t key) {
        auto it = entries_.find(key);
        if (it == entries_.end()) return false;
        bytes_ -= it->second.bytes;
        entries_.erase(it);
        return true;
    }

    std::vector<uint64_t> PlanEvictions(uint64_t protect_key) const {
        std::vector<uint64_t> victims;
        if (limit_ == 0 || bytes_ <= limit_) return victims;
        std::vector<std::pair<uint64_t, uint64_t>> order;  // (last use, key)
        order.reserve(entries_.size());
        for (const auto& [key, e] : entries_)
            if (key != protect_key) order.emplace_back(e.used, key);
        std::sort(order.begin(), order.end());
        uint64_t over = bytes_ - limit_;
        uint64_t freed = 0;
        for (const auto& [used, key] : order) {
            victims.push_back(key);
            freed += entries_.at(key).bytes;
            if (freed >= over) break;
        }
        return victims;
    }

  private:
    std::unordered_map<uint64_t, Entry> entries_;
    uint64_t limit_ = 0;
    uint64_t bytes_ = 0;
};

// ---- dump manifest ---------------------------------------------------------------------------------------------

struct ManifestEntry {
    uint64_t key = 0;
    std::string file;  // dump file name beside manifest.json
    std::string format;  // guest format name (Format(d.format).name)
    uint32_t format_id = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t levels = 0;
    bool cube = false;
    bool linear = false;
    bool depth = false;
    bool p8 = false;
    bool palette = false;
    uint64_t uses = 0;
};

inline std::string JsonString(const std::string& s) {
    std::string out = "\"";
    for (unsigned char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                    out += buf;
                } else {
                    out += char(c);
                }
        }
    }
    out += "\"";
    return out;
}

inline std::string ManifestJson(std::vector<ManifestEntry> entries) {
    std::sort(entries.begin(), entries.end(), [](const ManifestEntry& a, const ManifestEntry& b) {
        return a.key != b.key ? a.key < b.key : a.file < b.file;
    });
    std::string out = "{\n  \"version\": 1,\n  \"textures\": [";
    char buf[64];
    for (size_t i = 0; i < entries.size(); i++) {
        const ManifestEntry& e = entries[i];
        out += i ? ",\n    {\n" : "\n    {\n";
        std::snprintf(buf, sizeof(buf), "%016llx", static_cast<unsigned long long>(e.key));
        out += "      \"key\": \"" + std::string(buf) + "\",\n";
        out += "      \"file\": " + JsonString(e.file) + ",\n";
        out += "      \"format\": " + JsonString(e.format) + ",\n";
        std::snprintf(buf, sizeof(buf), "%u", e.format_id);
        out += "      \"format_id\": " + std::string(buf) + ",\n";
        std::snprintf(buf, sizeof(buf), "%u", e.width);
        out += "      \"width\": " + std::string(buf) + ",\n";
        std::snprintf(buf, sizeof(buf), "%u", e.height);
        out += "      \"height\": " + std::string(buf) + ",\n";
        std::snprintf(buf, sizeof(buf), "%u", e.levels);
        out += "      \"levels\": " + std::string(buf) + ",\n";
        out += std::string("      \"cube\": ") + (e.cube ? "true" : "false") + ",\n";
        out += std::string("      \"linear\": ") + (e.linear ? "true" : "false") + ",\n";
        out += std::string("      \"depth\": ") + (e.depth ? "true" : "false") + ",\n";
        out += std::string("      \"p8\": ") + (e.p8 ? "true" : "false") + ",\n";
        out += std::string("      \"palette\": ") + (e.palette ? "true" : "false") + ",\n";
        std::snprintf(buf, sizeof(buf), "%llu", static_cast<unsigned long long>(e.uses));
        out += "      \"uses\": " + std::string(buf) + "\n";
        out += "    }";
    }
    out += entries.empty() ? "]\n}\n" : "\n  ]\n}\n";
    return out;
}

}  // namespace gpu::texpack
