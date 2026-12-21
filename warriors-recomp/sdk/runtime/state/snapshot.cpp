#include "state/snapshot.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <system_error>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <io.h>
#include <windows.h>
#endif

#include "kernel/crypto.h"

namespace state {

namespace {

void SetError(std::string* error, const std::string& s) {
    if (error) *error = s;
}

void PutU32(std::vector<uint8_t>& out, uint32_t v) {
    out.push_back(uint8_t(v));
    out.push_back(uint8_t(v >> 8));
    out.push_back(uint8_t(v >> 16));
    out.push_back(uint8_t(v >> 24));
}

void PutU64(std::vector<uint8_t>& out, uint64_t v) {
    for (int i = 0; i < 8; i++) out.push_back(uint8_t(v >> (i * 8)));
}

uint32_t GetU32(const uint8_t* p) {
    return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24;
}

uint64_t GetU64(const uint8_t* p) {
    uint64_t v = 0;
    for (int i = 0; i < 8; i++) v |= uint64_t(p[i]) << (i * 8);
    return v;
}

void Sha1(const uint8_t* data, size_t bytes, uint8_t digest[20]) {
    alignas(8) uint8_t ctx[128];
    crypto::ShaInit(ctx);
    if (bytes) crypto::ShaUpdate(ctx, data, bytes);
    crypto::ShaFinal(ctx, digest);
}

bool ValidSha1Hex(std::string_view s) {
    if (s.size() != 40) return false;
    for (char c : s)
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    return true;
}

bool ValidIdentity(const Identity& id, std::string* error) {
    if (!ValidSha1Hex(id.xbe_sha1)) {
        SetError(error, "identity has an invalid XBE sha1 (expected 40 lower-case hex digits)");
        return false;
    }
    if (id.xbe_name.empty()) {
        SetError(error, "identity has an empty XBE name");
        return false;
    }
    if (id.xbe_name.find('\0') != std::string::npos) {
        SetError(error, "identity XBE name contains a NUL byte");
        return false;
    }
    return true;
}

#ifdef _WIN32
FILE* OpenPath(const std::filesystem::path& path, const wchar_t* mode) { return _wfopen(path.c_str(), mode); }
#else
FILE* OpenPath(const std::filesystem::path& path, const char* mode) { return std::fopen(path.string().c_str(), mode); }
#endif

std::vector<uint8_t> EncodeIdentity(const Identity& id, const SnapshotLimits& limits) {
    SnapshotWriter w(0, limits);
    w.BeginChunk(kChunkIdentity);
    w.Str(id.xbe_sha1);
    w.Str(id.xbe_name);
    w.U32(id.title_id);
    w.EndChunk();
    Snapshot tmp = w.Finish(Identity{}, AbiFingerprint{}, 1);
    return std::move(tmp.chunks.front().data);
}

std::vector<uint8_t> EncodeAbi(const AbiFingerprint& abi, const SnapshotLimits& limits) {
    SnapshotWriter w(0, limits);
    w.BeginChunk(kChunkAbi);
    w.U32(abi.abi_version);
    w.U32(abi.context_size);
    w.U32(abi.context_pc_offset);
    w.U32(abi.context_last_ret_offset);
    w.U32(abi.context_resume_pc_offset);
    w.U32(abi.context_host_offset);
    w.U32(abi.resume_range_count);
    w.U32(abi.function_count);
    w.U32(abi.continuation_count);
    w.U32(abi.code_base);
    w.U32(abi.code_end);
    w.U32(abi.image_base);
    w.U32(abi.image_end);
    w.U32(abi.entry_point);
    w.U32(abi.kernel_thunk);
    w.U32(abi.build_stamp);
    w.EndChunk();
    Snapshot tmp = w.Finish(Identity{}, AbiFingerprint{}, 1);
    return std::move(tmp.chunks.front().data);
}

bool DecodeIdentity(const std::vector<uint8_t>& data, Identity& out, const SnapshotLimits& limits, std::string* error) {
    try {
        SnapshotReader r(data, limits);
        out.xbe_sha1 = r.Str();
        out.xbe_name = r.Str();
        out.title_id = r.U32();
        if (!r.AtEnd()) {
            SetError(error, "identity chunk has trailing bytes");
            return false;
        }
        return ValidIdentity(out, error);
    } catch (const SnapshotError& e) {
        SetError(error, std::string("identity chunk: ") + e.what());
        return false;
    }
}

bool DecodeAbi(const std::vector<uint8_t>& data, AbiFingerprint& out, const SnapshotLimits& limits, std::string* error) {
    try {
        SnapshotReader r(data, limits);
        out.abi_version = r.U32();
        out.context_size = r.U32();
        out.context_pc_offset = r.U32();
        out.context_last_ret_offset = r.U32();
        out.context_resume_pc_offset = r.U32();
        out.context_host_offset = r.U32();
        out.resume_range_count = r.U32();
        out.function_count = r.U32();
        out.continuation_count = r.U32();
        out.code_base = r.U32();
        out.code_end = r.U32();
        out.image_base = r.U32();
        out.image_end = r.U32();
        out.entry_point = r.U32();
        out.kernel_thunk = r.U32();
        out.build_stamp = r.U32();
        if (!r.AtEnd()) {
            SetError(error, "ABI chunk has trailing bytes");
            return false;
        }
        return true;
    } catch (const SnapshotError& e) {
        SetError(error, std::string("ABI chunk: ") + e.what());
        return false;
    }
}

void WriteChunk(std::vector<uint8_t>& payload, uint32_t id, uint32_t flags, const std::vector<uint8_t>& data) {
    size_t start = payload.size();
    PutU32(payload, id);
    PutU32(payload, flags);
    PutU64(payload, uint64_t(data.size()));
    payload.insert(payload.end(), data.begin(), data.end());
    uint32_t crc = Crc32(payload.data() + start, payload.size() - start);
    PutU32(payload, crc);
}

}  // namespace

uint64_t NowUnixMs() {
    using namespace std::chrono;
    return uint64_t(duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count());
}

uint32_t Crc32(const void* data, size_t bytes, uint32_t seed) {
    static const std::array<uint32_t, 256> table = [] {
        std::array<uint32_t, 256> t{};
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t c = i;
            for (int k = 0; k < 8; k++) c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            t[i] = c;
        }
        return t;
    }();
    uint32_t c = ~seed;
    const auto* p = static_cast<const uint8_t*>(data);
    for (size_t i = 0; i < bytes; i++) c = table[(c ^ p[i]) & 0xFF] ^ (c >> 8);
    return ~c;
}

const SnapshotChunk* Snapshot::Find(uint32_t id) const {
    for (const auto& c : chunks)
        if (c.id == id) return &c;
    return nullptr;
}

SnapshotChunk* Snapshot::Find(uint32_t id) {
    for (auto& c : chunks)
        if (c.id == id) return &c;
    return nullptr;
}

SnapshotWriter::SnapshotWriter(uint32_t flags, SnapshotLimits limits) : limits_(limits), flags_(flags) {}

void SnapshotWriter::Append(const uint8_t* p, size_t n) {
    if (!in_chunk_) throw SnapshotError("snapshot write outside a chunk");
    if (uint64_t(current_.size()) + n > limits_.max_chunk_bytes)
        throw SnapshotError("snapshot chunk exceeds size limit");
    if (n) current_.insert(current_.end(), p, p + n);
}

void SnapshotWriter::BeginChunk(uint32_t id, uint32_t flags) {
    if (in_chunk_) throw SnapshotError("snapshot chunk already open");
    if (chunks_.size() >= limits_.max_chunks) throw SnapshotError("snapshot chunk count exceeds limit");
    in_chunk_ = true;
    current_id_ = id;
    current_flags_ = flags;
    current_.clear();
}

void SnapshotWriter::EndChunk() {
    if (!in_chunk_) throw SnapshotError("snapshot chunk not open");
    chunks_.push_back(SnapshotChunk{current_id_, current_flags_, std::move(current_)});
    current_.clear();
    current_id_ = current_flags_ = 0;
    in_chunk_ = false;
}

void SnapshotWriter::U8(uint8_t v) { Append(&v, 1); }
void SnapshotWriter::U16(uint16_t v) {
    uint8_t b[2] = {uint8_t(v), uint8_t(v >> 8)};
    Append(b, 2);
}
void SnapshotWriter::U32(uint32_t v) {
    uint8_t b[4] = {uint8_t(v), uint8_t(v >> 8), uint8_t(v >> 16), uint8_t(v >> 24)};
    Append(b, 4);
}
void SnapshotWriter::U64(uint64_t v) {
    uint8_t b[8];
    for (int i = 0; i < 8; i++) b[i] = uint8_t(v >> (i * 8));
    Append(b, 8);
}
void SnapshotWriter::Raw(const void* data, size_t bytes) { Append(static_cast<const uint8_t*>(data), bytes); }
void SnapshotWriter::Str(std::string_view s) {
    if (s.size() > limits_.max_string_bytes || s.size() > 0xFFFFFFFFull) throw SnapshotError("snapshot string too large");
    U32(uint32_t(s.size()));
    Append(reinterpret_cast<const uint8_t*>(s.data()), s.size());
}

Snapshot SnapshotWriter::Finish(const Identity& identity, const AbiFingerprint& abi, uint64_t created_ms) {
    if (in_chunk_) throw SnapshotError("snapshot chunk still open");
    Snapshot s;
    s.version = kSnapshotVersion;
    s.flags = flags_;
    s.created_ms = created_ms ? created_ms : NowUnixMs();
    s.identity = identity;
    s.abi = abi;
    s.chunks = std::move(chunks_);
    chunks_.clear();
    return s;
}

SnapshotReader::SnapshotReader(const uint8_t* data, size_t size, SnapshotLimits limits)
    : p_(data), size_(size), limits_(limits) {}

SnapshotReader::SnapshotReader(const std::vector<uint8_t>& data, SnapshotLimits limits)
    : p_(data.data()), size_(data.size()), limits_(limits) {}

void SnapshotReader::Require(size_t n) const {
    if (n > size_ - pos_) throw SnapshotError("snapshot read past end of chunk");
}

uint8_t SnapshotReader::U8() {
    Require(1);
    return p_[pos_++];
}
uint16_t SnapshotReader::U16() {
    Require(2);
    uint16_t v = uint16_t(p_[pos_]) | uint16_t(uint16_t(p_[pos_ + 1]) << 8);
    pos_ += 2;
    return v;
}
uint32_t SnapshotReader::U32() {
    Require(4);
    uint32_t v = GetU32(p_ + pos_);
    pos_ += 4;
    return v;
}
uint64_t SnapshotReader::U64() {
    Require(8);
    uint64_t v = GetU64(p_ + pos_);
    pos_ += 8;
    return v;
}
void SnapshotReader::Raw(void* out, size_t bytes) {
    Require(bytes);
    if (bytes) std::memcpy(out, p_ + pos_, bytes);
    pos_ += bytes;
}
std::string SnapshotReader::Str() {
    uint32_t n = U32();
    if (n > limits_.max_string_bytes) throw SnapshotError("snapshot string length exceeds limit");
    Require(n);
    std::string s(reinterpret_cast<const char*>(p_ + pos_), n);
    pos_ += n;
    return s;
}
void SnapshotReader::Skip(size_t bytes) {
    Require(bytes);
    pos_ += bytes;
}
const uint8_t* SnapshotReader::Bytes(size_t bytes) {
    Require(bytes);
    const uint8_t* p = p_ + pos_;
    pos_ += bytes;
    return p;
}
SnapshotReader SnapshotReader::Sub(size_t bytes) {
    Require(bytes);
    SnapshotReader r(p_ + pos_, bytes, limits_);
    pos_ += bytes;
    return r;
}

std::vector<uint8_t> Snapshot::Serialize(const SnapshotLimits& limits) const {
    std::string id_error;
    if (!ValidIdentity(identity, &id_error)) throw SnapshotError(id_error);
    if (chunks.size() + 2 > limits.max_chunks) throw SnapshotError("snapshot chunk count exceeds limit");
    std::vector<uint8_t> payload;
    try {
        WriteChunk(payload, kChunkIdentity, 0, EncodeIdentity(identity, limits));
        WriteChunk(payload, kChunkAbi, 0, EncodeAbi(abi, limits));
        for (const auto& c : chunks) {
            if (c.id == kChunkIdentity || c.id == kChunkAbi)
                throw SnapshotError("caller chunk uses a reserved identity/ABI chunk id");
            if (c.data.size() > limits.max_chunk_bytes) throw SnapshotError("snapshot chunk exceeds size limit");
            if (uint64_t(payload.size()) + kChunkHeaderBytes + c.data.size() + kChunkTrailerBytes > limits.max_payload_bytes)
                throw SnapshotError("snapshot payload exceeds size limit");
            WriteChunk(payload, c.id, c.flags, c.data);
        }
    } catch (const SnapshotError&) {
        throw;
    }
    if (payload.size() > limits.max_payload_bytes) throw SnapshotError("snapshot payload exceeds size limit");

    uint8_t digest[20];
    Sha1(payload.data(), payload.size(), digest);
    std::vector<uint8_t> out;
    out.reserve(kSnapshotHeaderBytes + payload.size());
    out.insert(out.end(), kSnapshotMagic, kSnapshotMagic + 8);
    PutU32(out, version);
    PutU32(out, kSnapshotHeaderBytes);
    PutU32(out, flags);
    PutU32(out, uint32_t(chunks.size() + 2));
    PutU64(out, created_ms);
    PutU64(out, uint64_t(payload.size()));
    PutU32(out, Crc32(payload.data(), payload.size()));
    PutU32(out, 0);  // header CRC32, filled below (covers the whole 80 byte header with this field zero)
    out.insert(out.end(), digest, digest + 20);
    // header is 8+4+4+4+4+8+8+4+4+20 = 68 bytes; pad to kSnapshotHeaderBytes
    while (out.size() < kSnapshotHeaderBytes) out.push_back(0);
    uint32_t header_crc = Crc32(out.data(), kSnapshotHeaderBytes);
    out[44] = uint8_t(header_crc);
    out[45] = uint8_t(header_crc >> 8);
    out[46] = uint8_t(header_crc >> 16);
    out[47] = uint8_t(header_crc >> 24);
    out.insert(out.end(), payload.begin(), payload.end());
    return out;
}

bool Snapshot::Parse(const uint8_t* data, size_t size, Snapshot& out, std::string* error, const SnapshotLimits& limits) {
    try {
        if (!data || size < kSnapshotHeaderBytes) {
            SetError(error, "snapshot is truncated (header)");
            return false;
        }
        if (std::memcmp(data, kSnapshotMagic, 8) != 0) {
            SetError(error, "bad snapshot magic");
            return false;
        }
        uint32_t version = GetU32(data + 8);
        if (version != kSnapshotVersion) {
            SetError(error, "unsupported snapshot version " + std::to_string(version));
            return false;
        }
        uint32_t header_bytes = GetU32(data + 12);
        if (header_bytes != kSnapshotHeaderBytes) {
            SetError(error, "bad snapshot header size");
            return false;
        }
        // The header CRC covers every header byte (magic, version, flags, created_ms, counts, digest, padding) with
        // the CRC field itself zeroed, so flags and created_ms cannot be altered without detection.
        {
            uint8_t header[kSnapshotHeaderBytes];
            std::memcpy(header, data, kSnapshotHeaderBytes);
            header[44] = header[45] = header[46] = header[47] = 0;
            if (Crc32(header, kSnapshotHeaderBytes) != GetU32(data + 44)) {
                SetError(error, "snapshot header CRC32 mismatch");
                return false;
            }
        }
        uint32_t flags = GetU32(data + 16);
        uint32_t chunk_count = GetU32(data + 20);
        uint64_t created_ms = GetU64(data + 24);
        uint64_t payload_bytes = GetU64(data + 32);
        uint32_t payload_crc = GetU32(data + 40);
        for (uint32_t i = 68; i < kSnapshotHeaderBytes; i++) {
            if (data[i] != 0) {
                SetError(error, "snapshot header padding is non-zero");
                return false;
            }
        }
        uint64_t actual = uint64_t(size) - kSnapshotHeaderBytes;
        if (payload_bytes != actual) {
            SetError(error, payload_bytes > actual ? "snapshot is truncated (payload)" : "snapshot has trailing bytes");
            return false;
        }
        if (payload_bytes > limits.max_payload_bytes) {
            SetError(error, "snapshot payload exceeds size limit");
            return false;
        }
        if (chunk_count < 2 || chunk_count > limits.max_chunks) {
            SetError(error, "bad snapshot chunk count");
            return false;
        }
        const uint8_t* payload = data + kSnapshotHeaderBytes;
        uint32_t crc = Crc32(payload, size_t(payload_bytes));
        if (crc != payload_crc) {
            SetError(error, "snapshot payload CRC32 mismatch");
            return false;
        }
        uint8_t digest[20];
        Sha1(payload, size_t(payload_bytes), digest);
        if (std::memcmp(digest, data + 48, 20) != 0) {
            SetError(error, "snapshot payload SHA-1 mismatch");
            return false;
        }

        Snapshot result;
        result.version = version;
        result.flags = flags;
        result.created_ms = created_ms;
        bool seen_identity = false, seen_abi = false;
        size_t pos = 0;
        for (uint32_t i = 0; i < chunk_count; i++) {
            if (size_t(payload_bytes) - pos < kChunkHeaderBytes + kChunkTrailerBytes) {
                SetError(error, "truncated chunk header");
                return false;
            }
            const uint8_t* h = payload + pos;
            uint32_t id = GetU32(h);
            uint32_t cflags = GetU32(h + 4);
            uint64_t len = GetU64(h + 8);
            if (len > limits.max_chunk_bytes) {
                SetError(error, "chunk length exceeds limit");
                return false;
            }
            if (len > size_t(payload_bytes) - pos - kChunkHeaderBytes - kChunkTrailerBytes) {
                SetError(error, "truncated chunk payload");
                return false;
            }
            size_t body = pos + kChunkHeaderBytes;
            uint32_t expect_crc = Crc32(h, size_t(kChunkHeaderBytes + len));
            uint32_t stored_crc = GetU32(payload + body + size_t(len));
            if (expect_crc != stored_crc) {
                SetError(error, "chunk CRC32 mismatch");
                return false;
            }
            std::vector<uint8_t> chunk_data(payload + body, payload + body + size_t(len));
            pos = body + size_t(len) + kChunkTrailerBytes;
            if (id == kChunkIdentity) {
                if (seen_identity) {
                    SetError(error, "duplicate identity chunk");
                    return false;
                }
                if (!DecodeIdentity(chunk_data, result.identity, limits, error)) return false;
                seen_identity = true;
            } else if (id == kChunkAbi) {
                if (seen_abi) {
                    SetError(error, "duplicate ABI chunk");
                    return false;
                }
                if (!DecodeAbi(chunk_data, result.abi, limits, error)) return false;
                seen_abi = true;
            } else {
                result.chunks.push_back(SnapshotChunk{id, cflags, std::move(chunk_data)});
            }
        }
        if (pos != payload_bytes) {
            SetError(error, "trailing bytes after chunks");
            return false;
        }
        if (!seen_identity || !seen_abi) {
            SetError(error, "snapshot is missing identity or ABI chunk");
            return false;
        }
        out = std::move(result);
        return true;
    } catch (const SnapshotError& e) {
        SetError(error, e.what());
        return false;
    } catch (const std::exception& e) {
        SetError(error, e.what());
        return false;
    }
}

bool Snapshot::ReadFile(const std::filesystem::path& path, Snapshot& out, std::string* error, const SnapshotLimits& limits) {
    std::error_code ec;
    uintmax_t size = std::filesystem::file_size(path, ec);
    if (ec) {
        SetError(error, "cannot stat snapshot file: " + ec.message());
        return false;
    }
    if (size < kSnapshotHeaderBytes) {
        SetError(error, "snapshot is truncated (header)");
        return false;
    }
    if (size - kSnapshotHeaderBytes > limits.max_payload_bytes) {
        SetError(error, "snapshot payload exceeds size limit");
        return false;
    }
    std::vector<uint8_t> bytes(static_cast<size_t>(size));
#ifdef _WIN32
    FILE* f = OpenPath(path, L"rb");
#else
    FILE* f = OpenPath(path, "rb");
#endif
    if (!f) {
        SetError(error, "cannot open snapshot file");
        return false;
    }
    size_t n = std::fread(bytes.data(), 1, bytes.size(), f);
    std::fclose(f);
    if (n != bytes.size()) {
        SetError(error, "cannot read snapshot file");
        return false;
    }
    return Parse(bytes.data(), bytes.size(), out, error, limits);
}

bool Snapshot::Validate(const Identity& expected_identity, const AbiFingerprint& expected_abi, std::string* error) const {
    if (version != kSnapshotVersion) {
        SetError(error, "snapshot format version mismatch");
        return false;
    }
    if (!(identity == expected_identity)) {
        SetError(error, "snapshot XBE identity mismatch (saved for a different region or dump)");
        return false;
    }
    if (!(abi == expected_abi)) {
        SetError(error, "snapshot generated-code ABI fingerprint mismatch");
        return false;
    }
    return true;
}

bool WriteFileAtomic(const std::filesystem::path& path, const std::vector<uint8_t>& bytes, std::string* error) {
    std::error_code ec;
    auto dir = path.parent_path();
    if (!dir.empty() && !std::filesystem::exists(dir, ec)) {
        SetError(error, "snapshot output directory does not exist");
        return false;
    }
    static std::atomic<uint64_t> counter{0};
    uint64_t seq = counter.fetch_add(1);
    auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    std::filesystem::path tmp = path;
    tmp += ".tmp." + std::to_string(seq) + "." + std::to_string(stamp);
    {
#ifdef _WIN32
        FILE* f = OpenPath(tmp, L"wb");
#else
        FILE* f = OpenPath(tmp, "wb");
#endif
        if (!f) {
            SetError(error, "cannot create snapshot temp file");
            return false;
        }
        size_t n = bytes.empty() ? 0 : std::fwrite(bytes.data(), 1, bytes.size(), f);
        bool ok = n == bytes.size();
        if (std::fflush(f) != 0) ok = false;
#ifdef _WIN32
        if (ok && _commit(_fileno(f)) != 0) ok = false;
#endif
        if (std::fclose(f) != 0) ok = false;
        if (!ok) {
            std::filesystem::remove(tmp, ec);
            SetError(error, "cannot write snapshot temp file");
            return false;
        }
    }
#ifdef _WIN32
    if (!MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        std::filesystem::remove(tmp, ec);
        SetError(error, "cannot atomically replace snapshot file");
        return false;
    }
#else
    std::filesystem::rename(tmp, path, ec);
    if (ec) {
        std::filesystem::remove(tmp, ec);
        SetError(error, "cannot atomically replace snapshot file: " + ec.message());
        return false;
    }
#endif
    return true;
}

bool Snapshot::WriteFileAtomic(const std::filesystem::path& path, std::string* error, const SnapshotLimits& limits) const {
    try {
        std::vector<uint8_t> bytes = Serialize(limits);
        return state::WriteFileAtomic(path, bytes, error);
    } catch (const SnapshotError& e) {
        SetError(error, e.what());
        return false;
    }
}

}  // namespace state
