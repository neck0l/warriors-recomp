#pragma once
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

// Versioned, chunked, little-endian snapshot container. M0 defines the on-disk/in-memory format and its strict
// validation only: it has no dependency on the kernel, CPU or GPU runtime, so a controller can validate a whole
// snapshot (magic, version, checksums, XBE identity, generated-code ABI) before mutating any live state.
namespace state {

constexpr uint32_t kSnapshotVersion = 3;
constexpr uint8_t kSnapshotMagic[8] = {'W', 'R', 'S', 'S', 'N', 'A', 'P', '1'};
constexpr uint32_t kSnapshotHeaderBytes = 80;
constexpr uint32_t kChunkHeaderBytes = 16;
constexpr uint32_t kChunkTrailerBytes = 4;
constexpr uint32_t kSnapshotAbiVersion = 2;

// Chunk ids are stored on disk in readable tag order: SnapshotChunkId('M','E','M',' ') is the four bytes
// 'M','E','M',' ' in the file (little-endian u32).
constexpr uint32_t SnapshotChunkId(char a, char b, char c, char d) {
    return uint32_t(uint8_t(a)) | (uint32_t(uint8_t(b)) << 8) | (uint32_t(uint8_t(c)) << 16) |
           (uint32_t(uint8_t(d)) << 24);
}

inline constexpr uint32_t kChunkIdentity = SnapshotChunkId('I', 'D', 'N', 'T');
inline constexpr uint32_t kChunkAbi = SnapshotChunkId('A', 'B', 'I', 'F');
// Reserved identifiers for later milestones (threads, guest memory, kernel objects, GPU, audio).
inline constexpr uint32_t kChunkThreads = SnapshotChunkId('T', 'H', 'R', 'D');
inline constexpr uint32_t kChunkMemory = SnapshotChunkId('M', 'E', 'M', ' ');
inline constexpr uint32_t kChunkKernel = SnapshotChunkId('K', 'R', 'N', 'L');
inline constexpr uint32_t kChunkGpu = SnapshotChunkId('G', 'P', 'U', ' ');
inline constexpr uint32_t kChunkAudio = SnapshotChunkId('A', 'U', 'D', ' ');
inline constexpr uint32_t kChunkUdata = SnapshotChunkId('U', 'D', 'A', 'T');
inline constexpr uint32_t kChunkClock = SnapshotChunkId('C', 'L', 'C', 'K');
inline constexpr uint32_t kChunkHost = SnapshotChunkId('H', 'O', 'S', 'T');

class SnapshotError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

struct SnapshotLimits {
    uint64_t max_chunk_bytes = 512ull << 20;
    uint64_t max_payload_bytes = 1ull << 30;
    uint32_t max_chunks = 65536;
    uint32_t max_string_bytes = 1u << 20;
};

struct Identity {
    std::string xbe_sha1;   // lower-case hex sha1 of the loaded XBE (EUR and USA differ; app::SnapshotIdentity)
    std::string xbe_name;   // file name, e.g. "default.xbe"
    uint32_t title_id = 0;  // optional title id; 0 when not known by the caller
    bool operator==(const Identity&) const = default;
};

// Identity of the generated code DLL and the X86Context layout it was compiled against.
struct AbiFingerprint {
    uint32_t abi_version = kSnapshotAbiVersion;
    uint32_t context_size = 0;
    uint32_t context_pc_offset = 0;
    uint32_t context_last_ret_offset = 0;
    uint32_t context_resume_pc_offset = 0;
    uint32_t context_host_offset = 0;
    uint32_t resume_range_count = 0;
    uint32_t function_count = 0;
    uint32_t continuation_count = 0;
    uint32_t code_base = 0, code_end = 0;
    uint32_t image_base = 0, image_end = 0;
    uint32_t entry_point = 0, kernel_thunk = 0;
    uint32_t build_stamp = 0;
    bool operator==(const AbiFingerprint&) const = default;
};

struct SnapshotChunk {
    uint32_t id = 0;
    uint32_t flags = 0;
    std::vector<uint8_t> data;
};

struct Snapshot {
    uint32_t version = kSnapshotVersion;
    uint32_t flags = 0;
    uint64_t created_ms = 0;
    Identity identity;
    AbiFingerprint abi;
    std::vector<SnapshotChunk> chunks;  // caller chunks; identity/ABI are encoded around them

    const SnapshotChunk* Find(uint32_t id) const;
    SnapshotChunk* Find(uint32_t id);
    std::vector<uint8_t> Serialize(const SnapshotLimits& limits = {}) const;
    // Strict validation: format version, XBE identity and generated-code ABI must all match.
    bool Validate(const Identity& expected_identity, const AbiFingerprint& expected_abi, std::string* error = nullptr) const;
    bool WriteFileAtomic(const std::filesystem::path& path, std::string* error = nullptr,
                         const SnapshotLimits& limits = {}) const;

    static bool Parse(const uint8_t* data, size_t size, Snapshot& out, std::string* error = nullptr,
                      const SnapshotLimits& limits = {});
    static bool ReadFile(const std::filesystem::path& path, Snapshot& out, std::string* error = nullptr,
                         const SnapshotLimits& limits = {});
};

class SnapshotWriter {
public:
    explicit SnapshotWriter(uint32_t flags = 0, SnapshotLimits limits = {});
    void BeginChunk(uint32_t id, uint32_t flags = 0);
    void EndChunk();
    void U8(uint8_t v);
    void U16(uint16_t v);
    void U32(uint32_t v);
    void U64(uint64_t v);
    void I32(int32_t v) { U32(uint32_t(v)); }
    void Raw(const void* data, size_t bytes);
    void Str(std::string_view s);
    Snapshot Finish(const Identity& identity, const AbiFingerprint& abi, uint64_t created_ms = 0);

private:
    void Append(const uint8_t* p, size_t n);
    SnapshotLimits limits_;
    uint32_t flags_;
    std::vector<SnapshotChunk> chunks_;
    bool in_chunk_ = false;
    uint32_t current_id_ = 0, current_flags_ = 0;
    std::vector<uint8_t> current_;
};

class SnapshotReader {
public:
    SnapshotReader() = default;
    SnapshotReader(const uint8_t* data, size_t size, SnapshotLimits limits = {});
    explicit SnapshotReader(const std::vector<uint8_t>& data, SnapshotLimits limits = {});
    uint8_t U8();
    uint16_t U16();
    uint32_t U32();
    uint64_t U64();
    int32_t I32() { return int32_t(U32()); }
    void Raw(void* out, size_t bytes);
    std::string Str();
    size_t Remaining() const { return size_ - pos_; }
    size_t Size() const { return size_; }
    size_t Position() const { return pos_; }
    bool AtEnd() const { return pos_ == size_; }
    void Skip(size_t bytes);
    const uint8_t* Bytes(size_t bytes);
    SnapshotReader Sub(size_t bytes);

private:
    void Require(size_t n) const;
    const uint8_t* p_ = nullptr;
    size_t size_ = 0, pos_ = 0;
    SnapshotLimits limits_;
};

uint64_t NowUnixMs();
uint32_t Crc32(const void* data, size_t bytes, uint32_t seed = 0);
bool WriteFileAtomic(const std::filesystem::path& path, const std::vector<uint8_t>& bytes, std::string* error = nullptr);

}  // namespace state
