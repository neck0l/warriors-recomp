#include "gpu/texturedumper.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "app/app.h"
#include "core/log.h"
#include "gpu/shaders.h"
#include "gpu/texturepack.h"

using Microsoft::WRL::ComPtr;
namespace tp = gpu::texpack;

namespace gpu::texturedumper {

namespace {

namespace fs = std::filesystem;

using tp::ManifestEntry;
constexpr uint32_t kDumpDds = tp::kDumpDds;
constexpr size_t kPaletteBytes = 256 * 4;
constexpr uint32_t kFmtP8 = 0x0B;  // D3DFMT_P8
constexpr auto kSettle = std::chrono::milliseconds(500);  // files still being copied in
constexpr auto kManifestEvery = std::chrono::seconds(1);  // manifest rewrite throttle while dumping
constexpr uint32_t kWatchRetry = 120;  // presents between tries while the pack folder is missing
constexpr DWORD kPackChanges = FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME |
                               FILE_NOTIFY_CHANGE_LAST_WRITE | FILE_NOTIFY_CHANGE_SIZE;

using Clock = std::chrono::steady_clock;

// the settings as Update latched them, the render thread's
struct Latched {
    bool replacing = false;
    bool dumping = false;
    bool manifest = true;
    uint32_t format = 0;
    uint32_t budget_mb = 0;
    bool operator==(const Latched&) const = default;
};

// a keyed replacement file as listed: path plus size and modification time, to tell a real edit from a spurious
// change notification (re-listing identical files keeps the GPU cache and decoded images rather than reloading)
struct FileSig {
    fs::path path;
    uintmax_t size = 0;
    fs::file_time_type mtime{};
    bool operator==(const FileSig&) const = default;
};

struct Pack {
    Latched set;
    uint32_t generation = 1;
    fs::path pack_dir;
    fs::path dump_dir;
    std::unordered_map<uint64_t, fs::path> files;  // by the key in their names; written by Update alone
    std::map<uint64_t, FileSig> listing;           // the keyed files of the last accepted listing
    bool listed = false;                           // listing holds a completed scan
    HANDLE watch = INVALID_HANDLE_VALUE;           // changes under pack_dir
    uint32_t watch_tries = 0;
    std::optional<Clock::time_point> changed;      // earliest pending relist time (epoch = relist at once)
    bool latched_once = false;                     // settings have been latched at least once
    std::once_flag worker;
    std::mutex lock;                               // everything below
    uint32_t revision = 0;                         // a load started before the pack was listed again is dropped
    std::condition_variable wake;
    std::deque<std::function<void()>> jobs;
    std::unordered_set<uint64_t> asked;
    std::unordered_map<uint64_t, std::optional<Image>> loaded;  // empty: the file did not load
    std::unordered_set<uint64_t> dumped;
    std::unordered_map<uint64_t, ManifestEntry> manifest;  // by key; manifest entries are in-memory + manifest.json
    bool manifest_dirty = false;
    bool manifest_queued = false;
    Clock::time_point manifest_queued_at{};
};

Pack g;

// Worker
// M3 savestate: this worker only reads/writes host files and decodes copies made on the render thread; it never
// touches guest memory or GPU state. It is intentionally not a pause-barrier participant and its queued jobs/caches
// are host-side only (not part of the snapshot).

void Work() {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    for (;;) {
        std::function<void()> job;
        {
            std::unique_lock l(g.lock);
            g.wake.wait(l, [] { return !g.jobs.empty(); });
            job = std::move(g.jobs.front());
            g.jobs.pop_front();
        }
        job();
    }
}

void Post(std::function<void()> job) {
    std::call_once(g.worker, [] { std::thread(Work).detach(); });
    {
        std::lock_guard l(g.lock);
        g.jobs.push_back(std::move(job));
    }
    g.wake.notify_one();
}

// Formats

DXGI_FORMAT UploadFormat(Host h) {
    switch (h) {
        case Host::BGRA8: return DXGI_FORMAT_B8G8R8A8_UNORM;
        case Host::BC1: return DXGI_FORMAT_BC1_UNORM;
        case Host::BC2: return DXGI_FORMAT_BC2_UNORM;
        case Host::BC3: return DXGI_FORMAT_BC3_UNORM;
        default: return DXGI_FORMAT_UNKNOWN;
    }
}

// Names

std::string DumpName(uint64_t key, const TextureDesc& d, const char* extension) {
    char name[112];
    std::snprintf(name, sizeof(name), "%ux%u_%016llx_%s.%s", d.width, d.height, static_cast<unsigned long long>(key),
                  Format(d.format).name, extension);
    return name;
}

std::string Utf8(const fs::path& p) {
    std::u8string s = p.u8string();
    return std::string(s.begin(), s.end());
}

std::string RelName(const fs::path& dir, const fs::path& p) {
    std::error_code ec;
    fs::path rel = p.lexically_relative(dir);
    return Utf8(rel.empty() ? p : rel);
}

// Pack listing

bool ProbeDds(const fs::path& path, tp::DdsInfo& info, std::string& reason) {
    std::error_code ec;
    uintmax_t size = fs::file_size(path, ec);
    if (ec) {
        reason = "cannot read file size";
        return false;
    }
    if (size > uintmax_t(SIZE_MAX)) {
        reason = "file is too large";
        return false;
    }
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        reason = "cannot open file";
        return false;
    }
    std::array<uint8_t, tp::kDx10HeaderBytes> head{};
    in.read(reinterpret_cast<char*>(head.data()), std::streamsize(head.size()));
    size_t got = size_t(in.gcount());
    return tp::ValidateDds(head.data(), got, size_t(size), info, reason);
}

// a PNG larger than 1x1 gets a generated mip chain at load; scan stats read IHDR dimensions for that count only
// (unreadable or non-IHDR files stay counted and are rejected by WIC at load as before)
bool PngGetsMips(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return true;
    uint8_t head[24]{};
    in.read(reinterpret_cast<char*>(head), std::streamsize(sizeof(head)));
    if (in.gcount() < std::streamsize(sizeof(head))) return true;
    static const uint8_t kSig[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    if (std::memcmp(head, kSig, 8) != 0 || std::memcmp(head + 12, "IHDR", 4) != 0) return true;
    uint32_t w = uint32_t(head[16]) << 24 | uint32_t(head[17]) << 16 | uint32_t(head[18]) << 8 | uint32_t(head[19]);
    uint32_t h = uint32_t(head[20]) << 24 | uint32_t(head[21]) << 16 | uint32_t(head[22]) << 8 | uint32_t(head[23]);
    return w > 1 || h > 1;
}

// keyed PNG/DDS files in sorted path order (first file wins a duplicate key), each with its size and write time
std::map<uint64_t, FileSig> BuildListing(const fs::path& dir) {
    std::map<uint64_t, FileSig> out;
    std::error_code ec;
    std::vector<fs::path> paths;
    fs::recursive_directory_iterator it(dir, ec), end;
    for (; !ec && it != end; it.increment(ec)) {
        std::error_code fec;
        if (it->is_regular_file(fec)) paths.push_back(it->path());
    }
    std::sort(paths.begin(), paths.end());
    for (const fs::path& p : paths) {
        if (_wcsicmp(p.extension().c_str(), L".dds") != 0 && _wcsicmp(p.extension().c_str(), L".png") != 0) continue;
        uint64_t key = tp::KeyInName(p.stem().wstring());
        if (!key) continue;
        FileSig sig;
        sig.path = p;
        std::error_code sec, mec;
        sig.size = fs::file_size(p, sec);
        sig.mtime = fs::last_write_time(p, mec);
        if (sec || mec) {
            sig.size = 0;
            sig.mtime = fs::file_time_type{};
        }
        out.emplace(key, std::move(sig));
    }
    return out;
}

void ListPack(const fs::path& dir) {
    g.files.clear();
    std::error_code ec;
    std::vector<fs::path> paths;
    fs::recursive_directory_iterator it(dir, ec), end;
    for (; !ec && it != end; it.increment(ec)) {
        std::error_code fec;
        if (it->is_regular_file(fec)) paths.push_back(it->path());
    }
    // deterministic order: duplicates keep the first file in sorted path order (first wins, as before, but stable)
    std::sort(paths.begin(), paths.end());
    size_t unsupported = 0, no_key = 0, duplicates = 0, accepted = 0, rejected = 0, generated = 0;
    size_t full = 0, partial = 0, single_bc = 0;
    std::map<std::string, size_t> formats;
    for (const fs::path& p : paths) {
        bool dds = _wcsicmp(p.extension().c_str(), L".dds") == 0;
        bool png = _wcsicmp(p.extension().c_str(), L".png") == 0;
        if (!dds && !png) {
            unsupported++;
            continue;
        }
        uint64_t key = tp::KeyInName(p.stem().wstring());
        if (!key) {
            no_key++;
            LOGR("texture pack: %s ignored (no 16-hex key in the file name)", RelName(dir, p).c_str());
            continue;
        }
        auto [slot, inserted] = g.files.emplace(key, p);
        if (!inserted) {
            duplicates++;
            LOGR("texture pack: duplicate key %016llx: keeping %s, ignoring %s", static_cast<unsigned long long>(key),
                 RelName(dir, slot->second).c_str(), RelName(dir, p).c_str());
            continue;
        }
        if (png) {
            if (PngGetsMips(p)) generated++;
            accepted++;
            formats["PNG"]++;
            continue;
        }
        tp::DdsInfo info;
        std::string reason;
        if (!ProbeDds(p, info, reason)) {
            rejected++;
            LOGR("texture pack: %s rejected: %s", RelName(dir, p).c_str(), reason.c_str());
            continue;
        }
        accepted++;
        formats[tp::DxgiShortName(info.format)]++;
        if (info.full_chain) {
            full++;
        } else if (info.single_mip_bc) {
            partial++;
            single_bc++;
            LOGR("texture pack: %s: single-mip BC DDS (%s %ux%u) - no BC mips are generated; add a full %u-level chain "
                 "to avoid shimmer",
                 RelName(dir, p).c_str(), tp::DxgiShortName(info.format), info.width, info.height, info.chain);
        } else if (!info.compressed && info.levels == 1) {
            if (info.chain > 1) generated++;  // single-level BGRA8/RGBA8 DDS gets the PNG chain; 1x1 has none
        } else {
            partial++;
            LOGR("texture pack: %s: incomplete mip chain (%u of %u levels) - only the stored levels are drawn",
                 RelName(dir, p).c_str(), info.levels, info.chain);
        }
    }
    std::string hist;
    for (const auto& [name, n] : formats) {
        if (!hist.empty()) hist += ", ";
        hist += name + "=" + std::to_string(n);
    }
    if (hist.empty()) hist = "none";
    // g.files holds every unique keyed file, accepted and rejected (a rejected one stays listed so a bind logs its
    // did-not-load reason and falls back to the guest texture)
    LOGR("texture pack: %zu images in %s: %zu files seen, %zu accepted, %zu rejected, %zu duplicate keys, %zu ignored "
         "(no key), %zu unsupported; formats: %s",
         g.files.size(), Utf8(dir).c_str(), paths.size(), accepted, rejected, duplicates, no_key, unsupported,
         hist.c_str());
    LOGR("texture pack: mip chains: %zu full, %zu incomplete (%zu single-mip BC), %zu generated at load "
         "(PNG or single-level uncompressed DDS)",
         full, partial, single_bc, generated);
}

// DDS files

void Write32(std::vector<uint8_t>& b, size_t at, uint32_t v) { std::memcpy(&b[at], &v, 4); }

// X8R8G8B8 and the like: alpha bytes left undefined
void MakeOpaque(Image& img) {
    for (Level& l : img.levels) {
        for (size_t i = 3; i < l.px.size(); i += 4) l.px[i] = 0xFF;
    }
}

bool ReadDds(const fs::path& path, Image& img, std::string& reason) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        reason = "cannot open file";
        return false;
    }
    std::vector<uint8_t> f{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    if (in.bad()) {
        reason = "read error";
        return false;
    }
    tp::DdsInfo info;
    if (!tp::ValidateDds(f.data(), f.size(), f.size(), info, reason)) return false;
    img.format = info.format;
    img.width = info.width;
    img.height = info.height;
    size_t at = info.data_offset;
    for (uint32_t l = 0; l < info.levels; l++) {
        uint32_t lw = std::max(info.width >> l, 1u);
        uint32_t lh = std::max(info.height >> l, 1u);
        uint32_t pitch = 0, rows = 0;
        tp::LevelShape(info.format, lw, lh, pitch, rows);
        size_t bytes = size_t(pitch) * rows;
        img.levels.push_back({std::vector<uint8_t>(f.begin() + std::ptrdiff_t(at), f.begin() + std::ptrdiff_t(at + bytes)),
                              pitch});
        at += bytes;
    }
    if (info.opaque_alpha) MakeOpaque(img);
    return true;
}

// Dump writer: guest textures are BC1/BC2/BC3 or BGRA8, all representable with the legacy DXT1/3/5 or BGRA masks.
std::vector<uint8_t> DdsHeader(const Image& img) {
    std::vector<uint8_t> h(tp::kDdsHeaderBytes);
    bool bc = !tp::IsUncompressed(img.format);
    uint32_t levels = uint32_t(img.levels.size());
    const Level& top = img.levels[0];
    Write32(h, 0, tp::kDdsMagic);
    Write32(h, tp::kDdsSize, tp::kDdsHeaderSize);
    Write32(h, tp::kDdsFlags, tp::kDdsdRequired | tp::kDdsdMipCount | (bc ? tp::kDdsdLinearSize : tp::kDdsdPitch));
    Write32(h, tp::kDdsHeight, img.height);
    Write32(h, tp::kDdsWidth, img.width);
    Write32(h, tp::kDdsPitch, bc ? uint32_t(top.px.size()) : top.pitch);
    Write32(h, tp::kDdsMipCount, levels);
    Write32(h, tp::kDdsPixelSize, tp::kDdsPixelFormatSize);
    Write32(h, tp::kDdsCaps, tp::kCapsTexture | (levels > 1 ? tp::kCapsComplex | tp::kCapsMipmap : 0));
    if (bc) {
        uint32_t cc = tp::FourCC("DXT1");
        if (img.format == DXGI_FORMAT_BC2_UNORM) cc = tp::FourCC("DXT3");
        if (img.format == DXGI_FORMAT_BC3_UNORM) cc = tp::FourCC("DXT5");
        Write32(h, tp::kDdsPixelFlags, tp::kDdpfFourCC);
        Write32(h, tp::kDdsFourCC, cc);
        return h;
    }
    Write32(h, tp::kDdsPixelFlags, tp::kDdpfRgb | tp::kDdpfAlphaPixels);
    Write32(h, tp::kDdsBitCount, 32);
    Write32(h, tp::kDdsRedMask, tp::kRedOfBgra);
    Write32(h, tp::kDdsGreenMask, tp::kGreenMask);
    Write32(h, tp::kDdsBlueMask, tp::kBlueOfBgra);
    Write32(h, tp::kDdsAlphaMask, tp::kAlphaMask);
    return h;
}

void WriteDds(const fs::path& path, const Image& img) {
    std::error_code ec;
    if (fs::exists(path, ec)) return;
    std::ofstream out(path, std::ios::binary);
    std::vector<uint8_t> header = DdsHeader(img);
    out.write(reinterpret_cast<const char*>(header.data()), std::streamsize(header.size()));
    for (const Level& l : img.levels) {
        out.write(reinterpret_cast<const char*>(l.px.data()), std::streamsize(l.px.size()));
    }
    if (!out) LOGR("texture dump: %s not written", Utf8(path).c_str());
}

// PNG and other WIC files

IWICImagingFactory* Wic() {
    static ComPtr<IWICImagingFactory> wic;  // the worker's
    if (!wic) CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic));
    return wic.Get();
}

// level 0 as BGRA: WIC's DDS decoder unpacks the BC formats
HRESULT LevelZeroBitmap(IWICImagingFactory* wic, const Image& img, std::vector<uint8_t>& dds,
                        ComPtr<IWICBitmapSource>& out) {
    const Level& top = img.levels[0];
    if (tp::IsUncompressed(img.format)) {
        ComPtr<IWICBitmap> bitmap;
        HRESULT hr = wic->CreateBitmapFromMemory(img.width, img.height, GUID_WICPixelFormat32bppBGRA, top.pitch,
                                                 UINT(top.px.size()), const_cast<BYTE*>(top.px.data()), &bitmap);
        out = bitmap;
        return hr;
    }
    Image first{img.format, img.width, img.height, {top}};
    dds = DdsHeader(first);
    dds.insert(dds.end(), top.px.begin(), top.px.end());
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    HRESULT hr = wic->CreateStream(&stream);
    if (SUCCEEDED(hr)) hr = stream->InitializeFromMemory(dds.data(), DWORD(dds.size()));
    if (SUCCEEDED(hr)) {
        hr = wic->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &decoder);
    }
    if (SUCCEEDED(hr)) hr = decoder->GetFrame(0, &frame);
    if (SUCCEEDED(hr)) hr = WICConvertBitmapSource(GUID_WICPixelFormat32bppBGRA, frame.Get(), &out);
    return hr;
}

void WritePng(const fs::path& path, const Image& img) {
    std::error_code ec;
    if (fs::exists(path, ec)) return;
    IWICImagingFactory* wic = Wic();
    std::vector<uint8_t> dds;  // the source reads it until the frame is written
    ComPtr<IWICBitmapSource> bgra;
    ComPtr<IWICStream> file;
    ComPtr<IWICBitmapEncoder> encoder;
    ComPtr<IWICBitmapFrameEncode> frame;
    WICPixelFormatGUID format = GUID_WICPixelFormat32bppBGRA;
    HRESULT hr = wic ? LevelZeroBitmap(wic, img, dds, bgra) : E_FAIL;
    if (SUCCEEDED(hr)) hr = wic->CreateStream(&file);
    if (SUCCEEDED(hr)) hr = file->InitializeFromFilename(path.c_str(), GENERIC_WRITE);
    if (SUCCEEDED(hr)) hr = wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder);
    if (SUCCEEDED(hr)) hr = encoder->Initialize(file.Get(), WICBitmapEncoderNoCache);
    if (SUCCEEDED(hr)) hr = encoder->CreateNewFrame(&frame, nullptr);
    if (SUCCEEDED(hr)) hr = frame->Initialize(nullptr);
    if (SUCCEEDED(hr)) hr = frame->SetSize(img.width, img.height);
    if (SUCCEEDED(hr)) hr = frame->SetPixelFormat(&format);
    if (SUCCEEDED(hr)) hr = frame->WriteSource(bgra.Get(), nullptr);
    if (SUCCEEDED(hr)) hr = frame->Commit();
    if (SUCCEEDED(hr)) hr = encoder->Commit();
    if (FAILED(hr)) LOGR("texture dump: %s not written (0x%08lx)", Utf8(path).c_str(), static_cast<unsigned long>(hr));
}

bool ReadPng(const fs::path& path, Image& img, std::string& reason) {
    IWICImagingFactory* wic = Wic();
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    ComPtr<IWICBitmapSource> bgra;
    HRESULT hr = wic ? S_OK : E_FAIL;
    if (SUCCEEDED(hr)) {
        hr = wic->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand,
                                            &decoder);
    }
    if (SUCCEEDED(hr)) hr = decoder->GetFrame(0, &frame);
    if (SUCCEEDED(hr)) hr = WICConvertBitmapSource(GUID_WICPixelFormat32bppBGRA, frame.Get(), &bgra);
    UINT w = 0;
    UINT h = 0;
    if (SUCCEEDED(hr)) hr = bgra->GetSize(&w, &h);
    if (FAILED(hr)) {
        char msg[96];
        std::snprintf(msg, sizeof(msg), "WIC could not decode image (0x%08lx)", static_cast<unsigned long>(hr));
        reason = msg;
        return false;
    }
    if (!w || !h || w > tp::kMaxSide || h > tp::kMaxSide) {
        char msg[96];
        std::snprintf(msg, sizeof(msg), "invalid dimensions %ux%u (must be 1..%u)", w, h, tp::kMaxSide);
        reason = msg;
        return false;
    }
    Level top{std::vector<uint8_t>(size_t(w) * h * 4), w * 4};
    hr = bgra->CopyPixels(nullptr, top.pitch, UINT(top.px.size()), top.px.data());
    if (FAILED(hr)) {
        char msg[96];
        std::snprintf(msg, sizeof(msg), "WIC pixel copy failed (0x%08lx)", static_cast<unsigned long>(hr));
        reason = msg;
        return false;
    }
    img.format = DXGI_FORMAT_B8G8R8A8_UNORM;
    img.width = w;
    img.height = h;
    img.levels.push_back(std::move(top));
    return true;
}

// Mipmaps

// a single-level BGRA8/RGBA8 image gets a full chain (to 1x1): exact area box downsample with sRGB linearisation
// and alpha-premultiplied colour, so transparent edges do not darken and gradients do not shift (see texturepack.h)
void AddMipmaps(Image& img) {
    if (img.levels.size() != 1 || !tp::IsUncompressed(img.format)) return;
    tp::AppendMipChain(img.levels, img.width, img.height);
}

// Loading

void Load(uint64_t key, const fs::path& path, uint32_t revision) {
    Image img;
    std::string reason;
    bool dds = _wcsicmp(path.extension().c_str(), L".dds") == 0;
    bool ok = dds ? ReadDds(path, img, reason) : ReadPng(path, img, reason);
    bool generated = false;
    if (ok) {
        // strict DDS validation already rejects non-multiple-of-4 BC dimensions; keep the invariant for every source
        if (!tp::IsUncompressed(img.format) && ((img.width | img.height) & 3)) {
            ok = false;
            reason = "BC image dimensions are not multiples of 4";
        } else if (img.levels.size() == 1 && tp::IsUncompressed(img.format)) {
            AddMipmaps(img);
            generated = img.levels.size() > 1;
        }
    }
    if (ok) {
        uint64_t bytes = 0;
        for (const Level& l : img.levels) bytes += l.px.size();
        LOGR("texture pack: loaded %s: %s %ux%u, %zu levels%s, %s", Utf8(path.filename()).c_str(),
             tp::DxgiShortName(img.format), img.width, img.height, img.levels.size(),
             generated ? " (generated)" : "", tp::SizeText(bytes).c_str());
    } else {
        LOGR("texture pack: %s did not load: %s", Utf8(path.filename()).c_str(),
             reason.empty() ? "unsupported file" : reason.c_str());
    }
    std::lock_guard l(g.lock);
    if (revision != g.revision) return;
    if (ok) {
        g.loaded[key] = std::move(img);
    } else {
        g.loaded[key] = std::nullopt;
    }
}

Image Decode(const TextureDesc& d, const uint8_t* guest, const uint32_t* palette) {
    Image img;
    img.format = UploadFormat(Format(d.format).host);
    img.width = d.width;
    img.height = d.height;
    img.levels.resize(d.levels);
    for (uint32_t l = 0; l < d.levels; l++) {
        Level& level = img.levels[l];
        DecodeLevel(d, l, 0, guest, palette, level.px, level.pitch);
    }
    return img;
}

// Dump manifest

void WriteManifest(const fs::path& path, const std::vector<ManifestEntry>& entries) {
    std::string text = tp::ManifestJson(entries);
    fs::path tmp = path;
    tmp += L".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        out.write(text.data(), std::streamsize(text.size()));
        if (!out) {
            LOGR("texture dump: manifest %s not written", Utf8(path).c_str());
            return;
        }
    }
    bool moved = false;
    for (int attempt = 0; attempt < 10 && !moved; attempt++) {
        if (MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            moved = true;
        } else {
            std::this_thread::sleep_for(std::chrono::milliseconds(15));
        }
    }
    if (!moved) {
        // a reader holding manifest.json open without delete sharing can block the atomic replace: fall back to an
        // in-place rewrite so the manifest still updates
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out.write(text.data(), std::streamsize(text.size()));
        std::error_code ec;
        fs::remove(tmp, ec);
        if (!out) LOGR("texture dump: manifest %s not written", Utf8(path).c_str());
    }
}

// queues a manifest.json rewrite at most once a second while entries or use counts changed
void MaybeQueueManifest(Clock::time_point now) {
    if (!g.set.dumping || !g.set.manifest) return;
    std::vector<ManifestEntry> entries;
    {
        std::lock_guard l(g.lock);
        if (!g.manifest_dirty) return;
        if (g.manifest_queued && now - g.manifest_queued_at < kManifestEvery) return;
        entries.reserve(g.manifest.size());
        for (const auto& [key, e] : g.manifest) entries.push_back(e);
        g.manifest_dirty = false;
        g.manifest_queued = true;
        g.manifest_queued_at = now;
    }
    fs::path path = g.dump_dir / "manifest.json";
    Post([path, entries = std::move(entries)] { WriteManifest(path, entries); });
}

// the settings into g.set; false when none changed
bool LatchSettings() {
    const app::Settings& s = app::Get();
    Latched now{s.custom_textures, s.dump_textures, s.texture_dump_manifest, s.texture_dump_format,
                s.texture_pack_budget_mb};
    if (now == g.set) return false;
    bool budget_changed = !g.latched_once || now.budget_mb != g.set.budget_mb;
    g.set = now;
    g.latched_once = true;
    fs::path root = app::ExeDir() / "textures";
    g.pack_dir = root / "replacement";
    if (now.dumping) {
        g.dump_dir = root / "dumps";
        std::error_code ec;
        fs::create_directories(g.dump_dir, ec);
        fs::create_directories(g.pack_dir, ec);  // ready for the edited images
        LOGR("texture dump: %s into %s (manifest.json %s)", now.format == kDumpDds ? "DDS" : "PNG",
             Utf8(g.dump_dir).c_str(), now.manifest ? "on" : "off");
    }
    if (budget_changed) {
        if (now.budget_mb) {
            LOGR("texture pack: cache budget %u MB (LRU eviction; evicted images reload when drawn again)",
                 now.budget_mb);
        } else {
            LOGR("texture pack: cache budget unlimited (0)");
        }
    }
    // a texture dumped in the other format is dumped again; a new dump run starts a fresh manifest
    std::lock_guard l(g.lock);
    g.dumped.clear();
    g.manifest.clear();
    g.manifest_dirty = now.dumping && now.manifest;
    // settings changed: any in-flight or cached pack decode belongs to the old configuration, and the pack is
    // listed (and logged) again. An existing watch would otherwise wait for a folder notification; an epoch stamp
    // makes UpdatePackFiles relist on this Update (a missing folder is still left to EnsureWatch).
    g.files.clear();
    g.listing.clear();
    g.listed = false;
    if (g.watch != INVALID_HANDLE_VALUE) g.changed = Clock::time_point{};
    g.revision++;
    g.asked.clear();
    g.loaded.clear();
    return true;
}

// the pack folder's change handle, tried again now and then while the folder is missing; once made the pack is
// listed at once
void EnsureWatch() {
    if (g.watch != INVALID_HANDLE_VALUE || g.watch_tries++ % kWatchRetry) return;
    g.watch = FindFirstChangeNotificationW(g.pack_dir.c_str(), TRUE, kPackChanges);
    if (g.watch != INVALID_HANDLE_VALUE) g.changed = Clock::time_point{};
}

void NoteFolderChange(Clock::time_point now) {
    if (g.watch == INVALID_HANDLE_VALUE || WaitForSingleObject(g.watch, 0) != WAIT_OBJECT_0) return;
    if (!g.changed || now < *g.changed) g.changed = now;  // keep an earlier pending change (or a forced relist)
    if (FindNextChangeNotification(g.watch)) return;
    FindCloseChangeNotification(g.watch);  // the folder went away
    g.watch = INVALID_HANDLE_VALUE;
}

// lists the pack once its folder is watched, then again once its files changed and settled; true when the listing
// really changed (a notification that leaves every keyed file's path, size and write time the same is ignored)
bool UpdatePackFiles() {
    Clock::time_point now = Clock::now();
    EnsureWatch();
    NoteFolderChange(now);
    if (!g.changed || now - *g.changed < kSettle) return false;
    g.changed.reset();
    std::map<uint64_t, FileSig> listing = BuildListing(g.pack_dir);
    if (g.listed && listing == g.listing) return false;
    ListPack(g.pack_dir);
    g.listing = std::move(listing);
    g.listed = true;
    std::lock_guard l(g.lock);
    g.revision++;
    g.asked.clear();
    g.loaded.clear();
    return true;
}

}  // namespace

bool Update() {
    bool changed = LatchSettings();
    bool reloaded = g.set.replacing && UpdatePackFiles();
    if (changed || reloaded) g.generation++;
    MaybeQueueManifest(Clock::now());
    return changed || reloaded;
}

uint32_t Generation() { return g.generation; }

bool Replacing() { return g.set.replacing && !g.files.empty(); }

uint64_t Key(const TextureDesc& d, const FormatInfo& fi, const uint8_t* guest, const uint32_t* palette) {
    if (!Replacing() && !g.set.dumping) return 0;
    // cube maps, volumes and depth stay the console's; linear ones are movie frames and the game's own copies
    if (d.cube || d.depth > 1 || d.linear || UploadFormat(fi.host) == DXGI_FORMAT_UNKNOWN) return 0;
    uint32_t shape[] = {d.format, d.width, d.height};
    uint64_t key = Hash(guest, LevelSize(d, 0), Hash(shape, sizeof(shape)));
    if (palette) key = Hash(palette, kPaletteBytes, key);
    return key ? key : 1;
}

void Dump(uint64_t key, const TextureDesc& d, const uint8_t* guest, const uint32_t* palette) {
    if (!key || !g.set.dumping || g.files.count(key)) return;
    bool dds = g.set.format == kDumpDds;
    fs::path path = g.dump_dir / DumpName(key, d, dds ? "dds" : "png");
    {
        std::lock_guard l(g.lock);
        if (!g.dumped.insert(key).second) return;
        if (g.set.manifest) {
            ManifestEntry& e = g.manifest[key];
            e.key = key;
            e.file = Utf8(path.filename());
            e.format = Format(d.format).name;
            e.format_id = d.format;
            e.width = d.width;
            e.height = d.height;
            e.levels = d.levels;
            e.cube = d.cube;
            e.linear = d.linear;
            e.depth = d.depth > 1 || Format(d.format).depth;
            e.p8 = d.format == kFmtP8;
            e.palette = palette != nullptr;
            e.uses = 0;
            g.manifest_dirty = true;
        }
    }
    Post([path, dds, img = Decode(d, guest, palette)] {
        if (dds) {
            WriteDds(path, img);
        } else {
            WritePng(path, img);
        }
    });
}

void Use(uint64_t key) {
    if (!key || !g.set.dumping || !g.set.manifest) return;
    std::lock_guard l(g.lock);
    auto it = g.manifest.find(key);
    if (it == g.manifest.end()) return;
    it->second.uses++;
    g.manifest_dirty = true;
}

Lookup Take(uint64_t key, Image& out) {
    auto file = g.files.find(key);
    if (!g.set.replacing || file == g.files.end()) return Lookup::None;
    uint32_t revision = 0;
    {
        std::lock_guard l(g.lock);
        auto it = g.loaded.find(key);
        if (it != g.loaded.end()) {
            if (!it->second) return Lookup::None;
            out = std::move(*it->second);
            g.loaded.erase(it);
            return Lookup::Ready;
        }
        if (!g.asked.insert(key).second) return Lookup::Loading;
        revision = g.revision;
    }
    Post([key, path = file->second, revision] { Load(key, path, revision); });
    return Lookup::Loading;
}

void Forget(uint64_t key) {
    if (!key) return;
    std::lock_guard l(g.lock);
    g.asked.erase(key);
    g.loaded.erase(key);
}

void Invalidate() {
    std::lock_guard l(g.lock);
    g.revision++;
    g.asked.clear();
    g.loaded.clear();
}

}  // namespace gpu::texturedumper
