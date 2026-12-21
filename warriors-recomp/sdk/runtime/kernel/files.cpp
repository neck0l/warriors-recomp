#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <set>
#include <stdexcept>
#include <string>
#include <system_error>
#include <unordered_set>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <io.h>
#include <share.h>
#include <windows.h>
#endif

#include "kernel/disc.h"
#include "kernel/kernel.h"
#include "kernel/movie_hd.h"
#include "kernel/exports.h"

namespace fs = std::filesystem;

namespace kernel {

namespace {

std::mutex g_links_lock;
std::map<std::string, std::string> g_links;    // upper case "\??\D:" -> "\Device\CdRom0"
std::map<std::string, fs::path> g_devices;     // upper case device -> host directory
constexpr char kCdRom[] = "\\DEVICE\\CDROM0";

std::string Upper(std::string s) {
    for (char& c : s) c = char(std::toupper(uint8_t(c)));
    return s;
}

std::string TrimTrailingDotsSpaces(const std::string& s) {
    size_t n = s.size();
    while (n > 0 && (s[n - 1] == '.' || s[n - 1] == ' ')) n--;
    return s.substr(0, n);
}

bool IsDotDotAfterTrim(const std::string& part) {
    if (part == "..") return true;
    // Windows strips trailing dots/spaces before resolving a component, so ".. ", ".. ." and "..." normalize to the
    // parent / empty component and must not be accepted as ordinary names.
    size_t n = 0;
    while (n < part.size() && part[n] == '.') n++;
    if (n >= 2) {
        bool rest = true;
        for (size_t i = n; i < part.size(); i++)
            if (part[i] != '.' && part[i] != ' ') {
                rest = false;
                break;
            }
        if (rest) return true;
    }
    std::string t = part;
    while (!t.empty() && (t.back() == ' ' || t.back() == '.')) t.pop_back();
    return t == "..";
}

bool IsDotOrDotDotOrEmptyAfterTrim(const std::string& part) {
    std::string t = TrimTrailingDotsSpaces(part);
    return t.empty() || t == "." || t == "..";
}

#ifdef _WIN32
FILE* OpenHostFile(const fs::path& path, const char* mode) {
    wchar_t wmode[8] = {};
    size_t i = 0;
    for (; mode[i] && i < 7; i++) wmode[i] = wchar_t(uint8_t(mode[i]));
    wmode[i] = 0;
    // _SH_DENYNO lets a restored File open the same path while old live File handles are still open; old handles are
    // closed before the UDATA tree swap.
    return _wfsopen(path.c_str(), wmode, _SH_DENYNO);
}
#else
FILE* OpenHostFile(const fs::path& path, const char* mode) { return std::fopen(path.string().c_str(), mode); }
#endif

std::string PathToUtf8(const fs::path& p) {
    auto u8 = p.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

fs::path PathFromUtf8(const std::string& s) {
    std::u8string u8(reinterpret_cast<const char8_t*>(s.data()), s.size());
    return fs::path(u8);
}

std::string RelativeGeneric(const fs::path& p) {
    auto u8 = p.generic_u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

bool ValidXboxPathNoDots(const std::string& p, bool require_device_prefix, bool allow_colon) {
    if (p.empty() || p.size() > 1024) return false;
    for (char c : p)
        if (c == '\0' || uint8_t(c) < 0x20) return false;
    if (!allow_colon && p.find(':') != std::string::npos) return false;
    if (require_device_prefix) {
        std::string up = Upper(p);
        if (up.rfind("\\DEVICE\\", 0) != 0) return false;
    }
    size_t s = 0;
    while (s <= p.size()) {
        size_t e = p.find_first_of("\\/", s);
        if (e == std::string::npos) e = p.size();
        std::string part = p.substr(s, e - s);
        if (IsDotDotAfterTrim(part)) return false;
        if (e == p.size()) break;
        s = e + 1;
    }
    return true;
}

// Convert a host path under a mounted device back to its canonical Xbox device path. Snapshot File records never
// persist absolute host paths, so a crafted snapshot cannot point File restore at an arbitrary host file.
bool HostToXboxPath(const fs::path& host, std::string& out) {
    std::vector<std::string> host_parts;
    for (const auto& part : host) {
        std::string s = PathToUtf8(part);
        if (!s.empty()) host_parts.push_back(s);
    }
    std::lock_guard<std::mutex> lock(g_links_lock);
    const std::string* best_key = nullptr;
    size_t best_len = 0;
    std::vector<std::string> best_rel;
    for (const auto& [key, root] : g_devices) {
        std::vector<std::string> root_parts;
        for (const auto& part : root) {
            std::string s = PathToUtf8(part);
            if (!s.empty()) root_parts.push_back(s);
        }
        if (root_parts.empty() || root_parts.size() > host_parts.size()) continue;
        bool match = true;
        for (size_t i = 0; i < root_parts.size(); i++) {
            if (Upper(root_parts[i]) != Upper(host_parts[i])) {
                match = false;
                break;
            }
        }
        if (match && root_parts.size() >= best_len) {
            best_key = &key;
            best_len = root_parts.size();
            best_rel.assign(host_parts.begin() + root_parts.size(), host_parts.end());
        }
    }
    if (!best_key) return false;
    std::string x = *best_key;
    for (const auto& part : best_rel) {
        x += "\\";
        x += part;
    }
    out = std::move(x);
    return true;
}

std::string Normalize(std::string p) {
    std::replace(p.begin(), p.end(), '/', '\\');
    std::string out;
    for (char c : p) {
        if (c == '\\' && !out.empty() && out.back() == '\\') continue;
        out += c;
    }
    while (out.size() > 1 && out.back() == '\\') out.pop_back();
    return out;
}

// host lookup that ignores case on file systems that do not
fs::path MatchCase(const fs::path& dir, const std::vector<std::string>& parts) {
    fs::path cur = dir;
    for (auto& part : parts) {
        if (part.empty() || part == ".") continue;
        if (part == "..") {
            cur = cur.parent_path();
            continue;
        }
        fs::path direct = cur / part;
        std::error_code ec;
        if (fs::exists(direct, ec)) {
            cur = direct;
            continue;
        }
        bool found = false;
        std::string want = Upper(part);
        for (auto& e : fs::directory_iterator(cur, ec)) {
            if (Upper(e.path().filename().string()) == want) {
                cur = e.path();
                found = true;
                break;
            }
        }
        if (!found) cur = direct;
    }
    return cur;
}

void Seek(FILE* fp, uint64_t pos);

struct File : Object {
    fs::path host;
    std::string xbox;
    FILE* fp = nullptr;
    const Disc::Entry* entry = nullptr;  // on the mounted disc, or on a movie HD source disc
    std::shared_ptr<const Disc> disc;    // owner of entry when it is not on the mounted disc (movie HD source)
    bool dir = false;
    uint64_t pos = 0;
    std::vector<fs::directory_entry> entries;
    std::vector<const Disc::Entry*> disc_entries;
    size_t next = 0;
    bool listed = false;
    bool delete_on_close = false;
    bool closed_for_restore = false;
    // Movie HD redirect (kernel/movie_hd.h): a read-only movie file served from the user's HD source. The guest
    // still sees its own D:\bik_pal\... path in xbox; the backing is a source-disc entry or a read-only host file.
    // Never written, truncated, renamed or deleted; snapshot format 3 stores only the canonical Xbox request and the
    // source entry identity (relative names/hashes), never a host path or source path.
    bool external = false;
    bool external_host = false;  // folder source (host file outside the device map, opened "rb")
    uint8_t movie_pick = 0;      // MovieHdPick that served this file (1 = _hd, 2 = _w fallback)
    std::string movie_rel;       // folder source relative entry name
    uint64_t movie_size = 0;     // resolved source size
    // Deferred restore metadata: LoadExtra only parses; PrepareCommit opens/resolves; FinalizeCommit activates
    // delete_on_close after the whole restore has committed.
    bool pending_delete_on_close = false;
    bool pending_disc = false;
    uint64_t pending_offset = 0;
    uint32_t pending_size = 0;
    bool pending_entry_dir = false;
    std::string pending_entry_name;
    std::vector<std::string> pending_entry_names;
    bool pending_external = false;
    bool pending_external_host = false;
    uint8_t pending_movie_pick = 0;
    std::string pending_movie_rel;
    uint64_t pending_movie_size = 0;
    std::mutex io;  // threads sharing a handle: seek and transfer stay together
    File() : Object(ObjType::File) {}
    ~File() override {
        if (fp) std::fclose(fp);
        if (delete_on_close) {
            std::error_code ec;
            fs::remove(host, ec);
        }
    }
    void PrepareDiscard() override {
        if (fp) {
            std::fclose(fp);
            fp = nullptr;
        }
        delete_on_close = false;
        pending_delete_on_close = false;
        closed_for_restore = false;
        entries.clear();
        disc_entries.clear();
        listed = false;
        next = 0;
        disc.reset();
        entry = nullptr;
        external = false;
        external_host = false;
        movie_pick = 0;
        movie_rel.clear();
        movie_size = 0;
        pending_external = false;
        pending_external_host = false;
        pending_movie_pick = 0;
        pending_movie_rel.clear();
        pending_movie_size = 0;
        pending_disc = false;
    }
    void SuspendForRestore() override {
        if (fp) {
            std::fclose(fp);
            fp = nullptr;
            closed_for_restore = true;
        }
    }
    void ResumeAfterFailedRestore() override {
        if (!closed_for_restore) return;
        closed_for_restore = false;
        if (!dir && !entry && !fp) {
            // a redirected folder-source movie is read-only: never reopen it for writing
            if (!external) fp = OpenHostFile(host, "r+b");
            if (!fp) fp = OpenHostFile(host, "rb");
            if (fp) Seek(fp, pos);
        }
    }
    void SaveExtra(state::SnapshotWriter& w) const override {
        if (external) {
            // format 3: canonical guest request + source entry identity only (no host path, no source path)
            uint8_t flags = uint8_t(0x10 | (external_host ? 0x20 : 0));
            w.U32(3);
            w.U8(flags);
            w.U64(pos);
            w.U64(0);  // not a directory, no listing cursor
            w.Str(xbox);
            w.U8(movie_pick);
            if (!external_host) {
                if (!entry) throw state::SnapshotError("movie HD disc file has no source entry");
                w.U64(entry->offset);
                w.U32(entry->size);
                w.U8(entry->dir ? 1 : 0);
                w.Str(entry->name);
            } else {
                w.Str(movie_rel);
                w.U64(movie_size);
            }
            return;
        }
        std::string canonical;
        if (entry) {
            canonical = xbox;
        } else if (!HostToXboxPath(host, canonical)) {
            throw state::SnapshotError("file object host path is not under a mounted device");
        }
        uint8_t flags = (dir ? 1 : 0) | (entry ? 2 : 0) | (delete_on_close ? 4 : 0) | (listed ? 8 : 0);
        w.U32(2);  // file extra format
        w.U8(flags);
        w.U64(pos);
        w.U64(uint64_t(next));
        w.Str(canonical);
        if (entry) {
            w.U64(entry->offset);
            w.U32(entry->size);
            w.U8(entry->dir ? 1 : 0);
            w.Str(entry->name);
            w.U32(uint32_t(disc_entries.size()));
            for (const Disc::Entry* e : disc_entries) w.Str(e ? e->name : std::string());
        } else {
            w.U32(uint32_t(entries.size()));
            for (const auto& e : entries) w.Str(PathToUtf8(e.path().filename()));
        }
    }
    void ValidateExtra(state::SnapshotReader& r, const mem::GuestMemoryMap*) const override {
        uint32_t format = r.U32();
        if (format == 3) {
            uint8_t flags = r.U8();
            if ((flags & ~0x20) != 0x10) throw state::SnapshotError("movie HD file object has invalid flags");
            bool host_ext = (flags & 0x20) != 0;
            (void)r.U64();  // pos
            if (r.U64() != 0) throw state::SnapshotError("movie HD file object has a directory cursor");
            std::string xbox_s = r.Str();
            MovieRequest req;
            if (!MovieHdMapRequest(xbox_s, req)) throw state::SnapshotError("movie HD file object has an invalid request path");
            uint8_t pick = r.U8();
            if (pick != uint8_t(MovieHdPick::HdOnly) && pick != uint8_t(MovieHdPick::WOnly))
                throw state::SnapshotError("movie HD file object has an invalid source choice");
            if (pick == uint8_t(MovieHdPick::WOnly) && req.kind != MovieRequestKind::WPal)
                throw state::SnapshotError("movie HD file object has an invalid fallback choice");
            MovieHdProbe probe;
            if (!MovieHdResolve(req, probe, MovieHdPick(pick)) || probe.pick != MovieHdPick(pick) ||
                probe.host_backed != host_ext)
                throw state::SnapshotError("movie HD source is not available to restore this file object");
            if (!host_ext) {
                uint64_t offset = r.U64();
                uint32_t size = r.U32();
                uint8_t edir = r.U8();
                std::string name = r.Str();
                if (edir != 0 || name.empty() || name.size() > 256)
                    throw state::SnapshotError("movie HD disc entry metadata is invalid");
                if (!probe.disc_entry || probe.disc_entry->offset != offset || probe.disc_entry->size != size ||
                    probe.disc_entry->dir || Upper(probe.disc_entry->name) != Upper(name))
                    throw state::SnapshotError("movie HD file object entry was not found in the current HD source");
            } else {
                std::string rel = r.Str();
                uint64_t size = r.U64();
                if (rel.empty() || rel.size() > 512 || size == 0)
                    throw state::SnapshotError("movie HD folder entry metadata is invalid");
                if (Upper(probe.entry_name) != Upper(rel) || probe.size != size)
                    throw state::SnapshotError("movie HD file object entry was not found in the current HD source");
            }
            return;
        }
        if (format != 2) throw state::SnapshotError("file object has an unsupported extra format");
        uint8_t flags = r.U8();
        if (flags & ~0x0F) throw state::SnapshotError("file object has invalid flags");
        bool is_dir = flags & 1, is_disc = flags & 2, listed_flag = flags & 8;
        (void)r.U64();
        uint64_t next_index = r.U64();
        std::string xbox_s = r.Str();
        if (is_disc) {
            if (!ValidXboxPathNoDots(xbox_s, false, true)) throw state::SnapshotError("disc file object has an invalid xbox path");
        } else {
            if (!ValidXboxPathNoDots(xbox_s, true, false))
                throw state::SnapshotError("host file object does not have a canonical device path");
        }
        if (is_disc) {
            uint64_t offset = r.U64();
            uint32_t size = r.U32();
            uint8_t edir = r.U8();
            if (edir > 1) throw state::SnapshotError("disc entry dir flag is invalid");
            std::string name = r.Str();
            if (name.size() > 256) throw state::SnapshotError("disc entry name exceeds limit");
            const Disc* disc = MountedDisc();
            if (!disc) throw state::SnapshotError("disc file object requires a mounted disc");
            const Disc::Entry* e = disc->FindByIdentity(offset, size, edir != 0, name);
            if (!e) throw state::SnapshotError("disc file object entry was not found on the mounted disc");
            if (e->dir != is_dir) throw state::SnapshotError("disc file object directory flag mismatch");
            uint32_t n = r.U32();
            if (n > (1u << 20)) throw state::SnapshotError("file directory entry count exceeds limit");
            for (uint32_t i = 0; i < n; i++) {
                std::string child = r.Str();
                if (IsDotOrDotDotOrEmptyAfterTrim(child) || child.find('/') != std::string::npos ||
                    child.find('\\') != std::string::npos)
                    throw state::SnapshotError("disc directory entry has an invalid name");
                bool found = false;
                for (const Disc::Entry& c : e->children)
                    if (Upper(c.name) == Upper(child)) {
                        found = true;
                        break;
                    }
                if (!found) throw state::SnapshotError("disc directory listing entry was not found");
            }
            if (next_index > n) throw state::SnapshotError("file directory cursor is past the listing");
            if (!listed_flag && (n != 0 || next_index != 0))
                throw state::SnapshotError("unlisted directory has entries");
            if (!is_dir && n != 0) throw state::SnapshotError("non-directory disc file has directory entries");
        } else {
            uint32_t n = r.U32();
            if (n > (1u << 20)) throw state::SnapshotError("file directory entry count exceeds limit");
            for (uint32_t i = 0; i < n; i++) {
                std::string name = r.Str();
                if (IsDotOrDotDotOrEmptyAfterTrim(name) || name.find('/') != std::string::npos ||
                    name.find('\\') != std::string::npos)
                    throw state::SnapshotError("host directory entry has an invalid name");
            }
            if (next_index > n) throw state::SnapshotError("file directory cursor is past the listing");
            if (!listed_flag && (n != 0 || next_index != 0))
                throw state::SnapshotError("unlisted directory has entries");
            if (!is_dir && n != 0) throw state::SnapshotError("non-directory file has directory entries");
            // Host-dependent prerequisite check (read-only): the canonical device path must resolve under the
            // current device map. Existence/type/open checks happen in PrepareCommit after the staged UDATA tree is
            // swapped in (and are rolled back if they fail), so a snapshot can restore a file deleted after saving.
            std::string host_s = ResolvePath(xbox_s, 0);
            if (host_s.empty()) throw state::SnapshotError("host file object path does not resolve under a mounted device");
        }
    }
    void LoadExtra(state::SnapshotReader& r) override {
        uint32_t format = r.U32();
        uint8_t flags = r.U8();
        dir = (flags & 1) != 0;
        bool is_disc = (flags & 2) != 0;
        pending_delete_on_close = (flags & 4) != 0;
        listed = (flags & 8) != 0;
        pos = r.U64();
        next = size_t(r.U64());
        xbox = r.Str();
        host.clear();
        fp = nullptr;
        entry = nullptr;
        disc.reset();
        external = false;
        external_host = false;
        movie_pick = 0;
        movie_rel.clear();
        movie_size = 0;
        pending_external = false;
        pending_external_host = false;
        pending_movie_pick = 0;
        pending_movie_rel.clear();
        pending_movie_size = 0;
        pending_disc = false;
        entries.clear();
        disc_entries.clear();
        pending_entry_names.clear();
        delete_on_close = false;  // applied only by FinalizeCommit after the full restore commits
        if (format == 3) {
            pending_external = true;
            pending_external_host = (flags & 0x20) != 0;
            pending_movie_pick = r.U8();
            if (!pending_external_host) {
                pending_disc = true;
                pending_offset = r.U64();
                pending_size = r.U32();
                pending_entry_dir = r.U8() != 0;
                pending_entry_name = r.Str();
            } else {
                pending_movie_rel = r.Str();
                pending_movie_size = r.U64();
            }
            return;
        }
        pending_disc = is_disc;
        if (pending_disc) {
            pending_offset = r.U64();
            pending_size = r.U32();
            pending_entry_dir = r.U8() != 0;
            pending_entry_name = r.Str();
            uint32_t n = r.U32();
            pending_entry_names.reserve(n);
            for (uint32_t i = 0; i < n; i++) pending_entry_names.push_back(r.Str());
        } else {
            uint32_t n = r.U32();
            pending_entry_names.reserve(n);
            for (uint32_t i = 0; i < n; i++) pending_entry_names.push_back(r.Str());
        }
    }
    void PrepareCommit() override {
        if (pending_external) {
            MovieRequest req;
            MovieHdProbe probe;
            MovieHdPick pick = MovieHdPick(pending_movie_pick);
            if (!MovieHdMapRequest(xbox, req) || !MovieHdResolve(req, probe, pick) || probe.pick != pick ||
                probe.host_backed != pending_external_host)
                throw state::SnapshotError("movie HD source is not available to restore this file object");
            dir = false;
            listed = false;
            next = 0;
            if (!pending_external_host) {
                disc = MovieHdDisc();
                entry = probe.disc_entry;
                if (!disc || !entry)
                    throw state::SnapshotError("movie HD source is not available to restore this file object");
                host.clear();
                fp = nullptr;
                movie_rel.clear();
                movie_size = probe.size;
            } else {
                std::error_code ec;
                uint64_t size = fs::file_size(probe.host_path, ec);
                if (ec || size != pending_movie_size || Upper(probe.entry_name) != Upper(pending_movie_rel))
                    throw state::SnapshotError("movie HD source file changed since the snapshot");
                FILE* f = OpenHostFile(probe.host_path, "rb");
                if (!f) throw state::SnapshotError("movie HD source file could not be reopened");
                fp = f;
                host = probe.host_path;
                disc.reset();
                entry = nullptr;
                movie_rel = probe.entry_name;
                movie_size = probe.size;
                Seek(fp, pos);
            }
            movie_pick = pending_movie_pick;
            external = true;
            external_host = pending_external_host;
            pending_external = false;
            pending_entry_names.clear();
            return;
        }
        if (pending_disc) {
            const Disc* disc = MountedDisc();
            if (!disc) throw state::SnapshotError("disc file object restored without a mounted disc");
            entry = disc->FindByIdentity(pending_offset, pending_size, pending_entry_dir, pending_entry_name);
            if (!entry) throw state::SnapshotError("disc file object entry was not found on the mounted disc");
            if (entry->dir != dir) throw state::SnapshotError("disc file object directory flag mismatch");
            disc_entries.clear();
            for (const std::string& child : pending_entry_names) {
                const Disc::Entry* found = nullptr;
                for (const Disc::Entry& c : entry->children)
                    if (Upper(c.name) == Upper(child)) {
                        found = &c;
                        break;
                    }
                if (!found) throw state::SnapshotError("disc directory listing entry was not found");
                disc_entries.push_back(found);
            }
            fp = nullptr;
            host.clear();
        } else {
            std::string host_s = ResolvePath(xbox, 0);
            if (host_s.empty()) throw state::SnapshotError("host file object path does not resolve under a mounted device");
            host = PathFromUtf8(host_s);
            std::error_code ec;
            if (!fs::exists(host, ec)) throw state::SnapshotError("host file object target does not exist");
            entries.clear();
            for (const std::string& name : pending_entry_names) entries.emplace_back(host / PathFromUtf8(name));
            if (dir) {
                if (!fs::is_directory(host, ec)) throw state::SnapshotError("host directory object target is not a directory");
            } else {
                if (!fs::is_regular_file(host, ec)) throw state::SnapshotError("host file object target is not a regular file");
                fp = OpenHostFile(host, "r+b");
                if (!fp) fp = OpenHostFile(host, "rb");
                if (!fp) throw state::SnapshotError("host file object could not be reopened");
                Seek(fp, pos);
            }
        }
        pending_entry_names.clear();
    }
    void FinalizeCommit() override {
        delete_on_close = pending_delete_on_close;
        pending_delete_on_close = false;
    }
};

struct Link : Object {
    std::string target;
    Link() : Object(ObjType::SymLink) {}
    void SaveExtra(state::SnapshotWriter& w) const override { w.Str(target); }
    void ValidateExtra(state::SnapshotReader& r, const mem::GuestMemoryMap*) const override {
        std::string t = r.Str();
        if (!ValidXboxPathNoDots(t, false, false)) throw state::SnapshotError("symlink target is not a valid device path");
        std::string up = Upper(t);
        if (up.rfind("\\DEVICE\\", 0) != 0 && up.rfind("\\??\\", 0) != 0)
            throw state::SnapshotError("symlink target must be a device path");
    }
    void LoadExtra(state::SnapshotReader& r) override { target = r.Str(); }
};

ObjectRef MakeFileObject() { return std::make_shared<File>(); }
ObjectRef MakeLinkObject() { return std::make_shared<Link>(); }
const bool kFileFactoryRegistered = (RegisterObjectFactory(ObjType::File, MakeFileObject), true);
const bool kLinkFactoryRegistered = (RegisterObjectFactory(ObjType::SymLink, MakeLinkObject), true);

uint64_t ToFileTime(fs::file_time_type t) {
    using namespace std::chrono;
    auto sys = time_point_cast<nanoseconds>(t - fs::file_time_type::clock::now() + system_clock::now());
    return uint64_t(sys.time_since_epoch().count() / 100 + 116444736000000000ll);
}

void FillNetworkInfo(uint32_t out, uint64_t t, uint64_t size, bool dir) {
    for (int i = 0; i < 4; i++) W64(out + i * 8, t);
    W64(out + 0x20, (size + 0xFFF) & ~0xFFFull);
    W64(out + 0x28, size);
    W32(out + 0x30, dir ? 0x10 : 0x80);  // FILE_ATTRIBUTE_DIRECTORY or NORMAL
}

void FillNetworkInfo(uint32_t out, const fs::path& p) {
    std::error_code ec;
    bool dir = fs::is_directory(p, ec);
    FillNetworkInfo(out, ToFileTime(fs::last_write_time(p, ec)), dir ? 0 : fs::file_size(p, ec), dir);
}

// a disc entry on the mounted disc or on a movie HD source disc
void FillNetworkInfo(uint32_t out, const Disc* disc, const Disc::Entry& e) {
    FillNetworkInfo(out, disc ? disc->Time() : 0, e.dir ? 0 : e.size, e.dir);
}

bool WildMatch(const std::string& pat, const std::string& s) {
    size_t p = 0, i = 0, star = std::string::npos, mark = 0;
    while (i < s.size()) {
        if (p < pat.size() && (pat[p] == '?' || std::toupper(uint8_t(pat[p])) == std::toupper(uint8_t(s[i])))) {
            p++;
            i++;
        } else if (p < pat.size() && pat[p] == '*') {
            star = p++;
            mark = i;
        } else if (star != std::string::npos) {
            p = star + 1;
            i = ++mark;
        } else {
            return false;
        }
    }
    while (p < pat.size() && pat[p] == '*') p++;
    return p == pat.size();
}

// past 2 GB a long offset wraps on Windows
void Seek(FILE* fp, uint64_t pos) {
#ifdef _WIN32
    _fseeki64(fp, int64_t(pos), SEEK_SET);
#else
    fseeko(fp, off_t(pos), SEEK_SET);
#endif
}

void IoStatus(uint32_t iosb, uint32_t status, uint32_t info) {
    if (!iosb) return;
    W32(iosb, status);
    W32(iosb + 4, info);
}

std::shared_ptr<File> FileFromHandle(uint32_t h) {
    ObjectRef o = FromHandle(h);
    if (!o || o->type != ObjType::File) return nullptr;
    return std::static_pointer_cast<File>(o);
}

std::string ObjectName(uint32_t attrs, uint32_t* root = nullptr) {
    if (root) *root = R32(attrs);
    return ReadAnsiString(R32(attrs + 4));
}

void Complete(uint32_t event, uint32_t apc, uint32_t apc_ctx, uint32_t iosb) {
    if (event)
        if (ObjectRef e = FromHandle(event)) SetEvent(*e);
    if (apc && Current()) QueueApc(*Current(), apc, apc_ctx, iosb, 0);
}

}  // namespace

std::string ReadAnsiString(uint32_t str) {
    if (!str) return {};
    uint16_t len = R16(str);
    uint32_t buf = R32(str + 4);
    if (!buf) return {};
    return std::string(reinterpret_cast<const char*>(HostPtr(buf)), len);
}

std::string ReadCString(uint32_t va, size_t max) {
    std::string s;
    if (!va) return s;
    for (size_t i = 0; i < max; i++) {
        char c = char(G<uint8_t>(va + uint32_t(i)));
        if (!c) break;
        s += c;
    }
    return s;
}

void MountDefaults(const std::string& game_dir, const std::string& data_dir) {
    std::lock_guard<std::mutex> lock(g_links_lock);
    fs::path d = data_dir;
    g_devices[kCdRom] = game_dir;
    g_devices["\\DEVICE\\HARDDISK0\\PARTITION1"] = d / "E";
    g_devices["\\DEVICE\\HARDDISK0\\PARTITION2"] = d / "C";
    g_devices["\\DEVICE\\HARDDISK0\\PARTITION3"] = d / "X";
    g_devices["\\DEVICE\\HARDDISK0\\PARTITION4"] = d / "Y";
    g_devices["\\DEVICE\\HARDDISK0\\PARTITION5"] = d / "Z";
    for (auto& [k, v] : g_devices) {
        std::error_code ec;
        fs::create_directories(v, ec);
    }
    g_links["\\??\\D:"] = "\\Device\\CdRom0";
    const Disc* disc = MountedDisc();
    LOGI("files: D: is %s, hard disk under %s", disc ? disc->Path().string().c_str() : game_dir.c_str(), data_dir.c_str());
}

bool CreateSymbolicLink(const std::string& link, const std::string& target) {
    std::lock_guard<std::mutex> lock(g_links_lock);
    g_links[Upper(Normalize(link))] = Normalize(target);
    LOGI("files: link %s -> %s", link.c_str(), target.c_str());
    return true;
}

bool DeleteSymbolicLink(const std::string& link) {
    std::lock_guard<std::mutex> lock(g_links_lock);
    return g_links.erase(Upper(Normalize(link))) != 0;
}

std::string QuerySymbolicLink(const std::string& link) {
    std::lock_guard<std::mutex> lock(g_links_lock);
    auto it = g_links.find(Upper(Normalize(link)));
    return it == g_links.end() ? std::string() : it->second;
}

namespace {

struct Target {
    std::string host;                    // empty on the disc image or unmapped
    bool disc = false;                   // on the mounted disc image
    const Disc::Entry* entry = nullptr;  // there: the file or folder, null when missing
};

Target Resolve(const std::string& xbox_path, uint32_t root_handle) {
    std::string p = Normalize(xbox_path);
    if (root_handle) {
        if (auto f = FileFromHandle(root_handle)) p = Normalize(f->xbox + "\\" + p);
    }
    if (p.size() >= 2 && p[1] == ':') p = "\\??\\" + p;
    std::lock_guard<std::mutex> lock(g_links_lock);
    for (int depth = 0; depth < 8; depth++) {
        std::string up = Upper(p);
        bool changed = false;
        for (auto& [k, v] : g_links) {
            if (up.compare(0, k.size(), k) == 0 && (up.size() == k.size() || up[k.size()] == '\\')) {
                p = v + p.substr(k.size());
                changed = true;
                break;
            }
        }
        if (!changed) break;
    }
    std::string up = Upper(p);
    const std::pair<const std::string, fs::path>* best = nullptr;
    for (auto& e : g_devices)
        if (up.compare(0, e.first.size(), e.first) == 0 && (up.size() == e.first.size() || up[e.first.size()] == '\\'))
            if (!best || e.first.size() > best->first.size()) best = &e;
    if (!best) return {};
    std::vector<std::string> parts;
    std::string rest = p.substr(best->first.size());
    size_t s = 0;
    while (s < rest.size()) {
        size_t e = rest.find('\\', s);
        if (e == std::string::npos) e = rest.size();
        if (e > s) parts.push_back(rest.substr(s, e - s));
        s = e + 1;
    }
    // no Xbox name holds ':', and fs::path would take "D:" as a host drive
    for (auto& part : parts)
        if (part.find(':') != std::string::npos) return {};
    if (best->first == kCdRom)
        if (const Disc* disc = MountedDisc()) return {{}, true, disc->Find(parts)};
    return {MatchCase(best->second, parts).string()};
}

bool IsBikPath(const std::string& name) {
    if (name.size() < 4) return false;
    std::string ext = name.substr(name.size() - 4);
    for (char& c : ext) c = char(std::tolower(uint8_t(c)));
    return ext == ".bik";
}

// the disc image is read only: nothing on it is created, replaced or written
uint32_t OpenOnDisc(const Disc::Entry* e, const std::string& name, uint32_t handle_out, uint32_t iosb, uint32_t disposition,
                    uint32_t options) {
    if (!e && (disposition == 1 || disposition == 4)) {  // FILE_OPEN or FILE_OVERWRITE need an existing file
        LOG_FIRST(200, "missing %s", name.c_str());
        if (IsBikPath(name)) LOGR("missing movie %s", name.c_str());
        IoStatus(iosb, kObjectNameNotFound, 5);
        return kObjectNameNotFound;
    }
    if (!e || (disposition != 1 && disposition != 3)) {
        IoStatus(iosb, kAccessDenied, 0);
        return kAccessDenied;
    }
    if (e->dir && !(options & 1) && (options & 0x40)) {  // options 1 FILE_DIRECTORY_FILE, 0x40 FILE_NON_DIRECTORY_FILE
        IoStatus(iosb, kFileIsADirectory, 0);
        return kFileIsADirectory;
    }
    auto f = std::make_shared<File>();
    f->xbox = Normalize(name);
    f->entry = e;
    f->dir = e->dir;
    W32(handle_out, NewHandle(f));
    IoStatus(iosb, kSuccess, 1);
    LOG_FIRST(400, "open %s", name.c_str());
    // Report line so clean Release logs show when the title itself picks its _hd (720p) movies (e.g. the USA dump)
    if (!e->dir && e->name.size() > 7) {
        std::string tail = e->name.substr(e->name.size() - 7);
        for (char& c : tail) c = char(std::tolower(static_cast<unsigned char>(c)));
        if (tail == "_hd.bik") LOGR("movie: opened HD movie %s (%u bytes)", name.c_str(), e->size);
    }
    return kSuccess;
}

// The guest request path in canonical \??\D:\... form (root-relative names are completed from the root File).
std::string RequestPath(const std::string& name, uint32_t root_handle) {
    std::string p = Normalize(name);
    if (root_handle) {
        if (auto f = FileFromHandle(root_handle)) {
            if (f->external) return {};  // never resolve a redirect relative to a redirected movie file
            p = Normalize(f->xbox + "\\" + p);
        }
    }
    if (p.size() >= 2 && p[1] == ':') p = "\\??\\" + p;
    return p;
}

// Movie HD redirect (kernel/movie_hd.h): EUR-active runs with an HD source serve the guest's bik_pal movie opens
// from the user's own _hd.bik source. Read-only; only FILE_OPEN opens (and NtOpenFile / attribute queries) redirect.
bool TryOpenMovieHd(const std::string& name, uint32_t root, uint32_t options, uint32_t handle_out, uint32_t iosb) {
    if (!MovieHdEnabled() || (options & 1)) return false;  // not a directory open
    std::string request = RequestPath(name, root);
    if (request.empty()) return false;
    MovieRequest req;
    if (!MovieHdMapRequest(request, req)) return false;
    MovieHdProbe probe;
    if (!MovieHdResolve(req, probe) || !probe.found) {
        MovieHdLogFallback(req, probe);
        return false;
    }
    auto f = std::make_shared<File>();
    f->xbox = request;
    f->external = true;
    f->external_host = probe.host_backed;
    f->movie_pick = uint8_t(probe.pick);
    f->movie_size = probe.size;
    if (!probe.host_backed) {
        f->disc = MovieHdDisc();
        f->entry = probe.disc_entry;
        if (!f->disc || !f->entry) return false;
    } else {
        FILE* fp = OpenHostFile(probe.host_path, "rb");
        if (!fp) {
            MovieHdLogOpenError(req, probe);
            return false;
        }
        f->host = probe.host_path;
        f->fp = fp;
        f->movie_rel = probe.entry_name;
    }
    MovieHdLogRedirect(req, probe);
    W32(handle_out, NewHandle(f));
    IoStatus(iosb, kSuccess, 1);
    LOG_FIRST(400, "open %s", name.c_str());
    return true;
}

}  // namespace

std::string ResolvePath(const std::string& xbox_path, uint32_t root_handle) { return Resolve(xbox_path, root_handle).host; }

bool ReadGameFile(const std::string& xbox_path, std::vector<uint8_t>& out) {
    Target t = Resolve(xbox_path, 0);
    if (t.disc) {
        if (!t.entry || t.entry->dir) return false;
        out.resize(t.entry->size);
        return MountedDisc()->Read(*t.entry, 0, out.data(), t.entry->size) == t.entry->size;
    }
    std::ifstream f(t.host, std::ios::binary);
    if (!f) return false;
    out.assign(std::istreambuf_iterator<char>(f), {});
    return true;
}

// exports

KERNEL_EXPORT(190, NtCreateFile, 9) {
    uint32_t handle_out = a[0], access = a[1], attrs = a[2], iosb = a[3], disposition = a[7], options = a[8];
    (void)access;
    uint32_t root;
    std::string name = ObjectName(attrs, &root);
    // the movie HD source only serves read-only opens of existing EUR movie requests; anything else stays on the
    // primary disc/folder path below
    if (disposition == 1 && TryOpenMovieHd(name, root, options, handle_out, iosb)) return kSuccess;
    Target t = Resolve(name, root);
    if (t.disc) return OpenOnDisc(t.entry, name, handle_out, iosb, disposition, options);
    const std::string& host = t.host;
    if (host.empty()) {
        LOGW("NtCreateFile: no mapping for %s", name.c_str());
        IoStatus(iosb, kObjectPathNotFound, 0);
        return kObjectPathNotFound;
    }
    std::error_code ec;
    bool exists = fs::exists(host, ec);
    bool is_dir = exists && fs::is_directory(host, ec);
    bool want_dir = options & 1;
    uint32_t info = 1;  // FILE_OPENED
    if (want_dir || is_dir) {
        if (!exists) {
            if (disposition == 1 || disposition == 4) {
                IoStatus(iosb, kObjectNameNotFound, 5);
                return kObjectNameNotFound;
            }
            fs::create_directories(host, ec);
            info = 2;
        } else if (disposition == 2) {
            IoStatus(iosb, kObjectNameCollision, 4);
            return kObjectNameCollision;
        }
        if (!want_dir && (options & 0x40)) {
            IoStatus(iosb, kFileIsADirectory, 0);
            return kFileIsADirectory;
        }
        auto f = std::make_shared<File>();
        f->host = host;
        f->xbox = Normalize(name);
        f->dir = true;
        W32(handle_out, NewHandle(f));
        IoStatus(iosb, kSuccess, info);
        return kSuccess;
    }
    const char* mode = nullptr;
    switch (disposition) {
        case 0:  // supersede
        case 5:  // overwrite if
            mode = "w+b";
            info = exists ? 3 : 2;
            break;
        case 1:  // open
            if (!exists) {
                LOG_FIRST(200, "missing %s", name.c_str());
                if (name.size() >= 4) {
                    auto ext = name.substr(name.size() - 4);
                    for (char& c : ext) c = char(std::tolower(uint8_t(c)));
                    if (ext == ".bik") LOGR("missing movie %s", name.c_str());
                }
                IoStatus(iosb, kObjectNameNotFound, 5);
                return kObjectNameNotFound;
            }
            mode = "r+b";
            break;
        case 2:  // create
            if (exists) {
                IoStatus(iosb, kObjectNameCollision, 4);
                return kObjectNameCollision;
            }
            mode = "w+b";
            info = 2;
            break;
        case 3:  // open if
            mode = exists ? "r+b" : "w+b";
            info = exists ? 1 : 2;
            break;
        case 4:  // overwrite
            if (!exists) {
                IoStatus(iosb, kObjectNameNotFound, 5);
                return kObjectNameNotFound;
            }
            mode = "w+b";
            info = 3;
            break;
        default:
            return kInvalidParameter;
    }
    // a file in a missing folder fails as on the console: XAPI probes saves with OPEN_ALWAYS
    if (!exists && !fs::is_directory(fs::path(host).parent_path(), ec)) {
        IoStatus(iosb, kObjectPathNotFound, 0);
        return kObjectPathNotFound;
    }
    FILE* fp = OpenHostFile(fs::path(host), mode);
    if (!fp && std::string(mode) == "r+b") fp = OpenHostFile(fs::path(host), "rb");  // read only media
    if (!fp) {
        LOGW("NtCreateFile: cannot open %s", host.c_str());
        IoStatus(iosb, kAccessDenied, 0);
        return kAccessDenied;
    }
    auto f = std::make_shared<File>();
    f->host = host;
    f->xbox = Normalize(name);
    f->fp = fp;
    f->delete_on_close = options & 0x1000;  // FILE_DELETE_ON_CLOSE
    W32(handle_out, NewHandle(f));
    IoStatus(iosb, kSuccess, info);
    LOG_FIRST(400, "open %s", name.c_str());
    return kSuccess;
}

KERNEL_EXPORT(202, NtOpenFile, 6) {
    // same as create with FILE_OPEN
    uint32_t handle_out = a[0], attrs = a[2], iosb = a[3], options = a[5];
    uint32_t root;
    std::string name = ObjectName(attrs, &root);
    if (TryOpenMovieHd(name, root, options, handle_out, iosb)) return kSuccess;
    Target t = Resolve(name, root);
    if (t.disc) return OpenOnDisc(t.entry, name, handle_out, iosb, 1, options);
    const std::string& host = t.host;
    std::error_code ec;
    if (host.empty() || !fs::exists(host, ec)) {
        LOG_FIRST(200, "missing %s", name.c_str());
        IoStatus(iosb, kObjectNameNotFound, 5);
        return host.empty() ? kObjectPathNotFound : kObjectNameNotFound;
    }
    auto f = std::make_shared<File>();
    f->host = host;
    f->xbox = Normalize(name);
    f->dir = fs::is_directory(host, ec);
    if (!f->dir) {
        f->fp = OpenHostFile(fs::path(host), "r+b");
        if (!f->fp) f->fp = OpenHostFile(fs::path(host), "rb");
        if (!f->fp) return kAccessDenied;
    }
    (void)options;
    W32(handle_out, NewHandle(f));
    IoStatus(iosb, kSuccess, 1);
    return kSuccess;
}

// I/O completes before the call returns: the status block is written, then the file object, the event and the
// APC are signalled (GetOverlappedResult without an event waits on the file handle)
static uint32_t Finish(File& f, uint32_t status, uint32_t n, uint32_t event, uint32_t apc, uint32_t apc_ctx, uint32_t iosb) {
    IoStatus(iosb, status, n);
    SetEvent(f);
    Complete(event, apc, apc_ctx, iosb);
    return status;
}

static uint64_t Offset(File& f, uint32_t off) {
    int64_t o = off ? int64_t(R64(off)) : -1;
    return o >= 0 ? uint64_t(o) : f.pos;
}

// pages is the FILE_SEGMENT_ELEMENT array for scatter and gather, 0 for one buffer
static uint32_t Transfer(const Args& a, bool write, uint32_t pages) {
    uint32_t h = a[0], event = a[1], apc = a[2], apc_ctx = a[3], iosb = a[4], buf = a[5], len = a[6], off = a[7];
    auto f = FileFromHandle(h);
    if (!f || (!f->fp && !f->entry)) return kInvalidHandle;
    if (write && (f->entry || f->external)) return kAccessDenied;  // disc and redirected HD files are read-only
    ResetEvent(*f);
    std::lock_guard<std::mutex> lock(f->io);
    uint64_t pos = Offset(*f, off);
    if (f->fp) Seek(f->fp, pos);
    const Disc* disc = f->disc ? f->disc.get() : MountedDisc();
    uint32_t n = 0;
    while (n < len) {
        uint32_t at = pages ? R32(pages + n / 0x1000 * 8) + n % 0x1000 : buf + n;
        uint32_t chunk = pages ? std::min(len - n, 0x1000 - n % 0x1000) : len;
        size_t done = f->entry ? (disc ? disc->Read(*f->entry, pos + n, HostPtr(at), chunk) : 0)
                      : write  ? std::fwrite(HostPtr(at), 1, chunk, f->fp)
                               : std::fread(HostPtr(at), 1, chunk, f->fp);
        n += uint32_t(done);
        if (done < chunk) break;
    }
    f->pos = pos + n;
    if (write && n < len) return Finish(*f, 0xC000007F, n, event, apc, apc_ctx, iosb);  // disk full
    if (!write && len && !n) return Finish(*f, kEndOfFile, 0, event, apc, apc_ctx, iosb);
    return Finish(*f, kSuccess, n, event, apc, apc_ctx, iosb);
}

KERNEL_EXPORT(219, NtReadFile, 8) { return Transfer(a, false, 0); }
KERNEL_EXPORT(236, NtWriteFile, 8) { return Transfer(a, true, 0); }
// the buffer argument is an array of one page per element
KERNEL_EXPORT(220, NtReadFileScatter, 8) { return Transfer(a, false, a[5]); }
KERNEL_EXPORT(237, NtWriteFileGather, 8) { return Transfer(a, true, a[5]); }

KERNEL_EXPORT(211, NtQueryInformationFile, 5) {
    uint32_t h = a[0], iosb = a[1], out = a[2], len = a[3], cls = a[4];
    auto f = FileFromHandle(h);
    if (!f) return kInvalidHandle;
    std::error_code ec;
    uint64_t size = f->dir ? 0 : f->entry ? f->entry->size : fs::file_size(f->host, ec);
    if (f->fp) {
        std::fflush(f->fp);
        size = fs::file_size(f->host, ec);
    }
    std::memset(HostPtr(out), 0, len);
    switch (cls) {
        case 4: {  // FileBasicInformation
            const Disc* disc = f->disc ? f->disc.get() : MountedDisc();
            uint64_t t = f->entry ? (disc ? disc->Time() : 0) : ToFileTime(fs::last_write_time(f->host, ec));
            for (int i = 0; i < 4; i++) W64(out + i * 8, t);
            W32(out + 0x20, f->dir ? 0x10 : 0x80);
            IoStatus(iosb, kSuccess, 0x28);
            return kSuccess;
        }
        case 5:  // FileStandardInformation
            W64(out, (size + 0xFFF) & ~0xFFFull);
            W64(out + 8, size);
            W32(out + 0x10, 1);  // NumberOfLinks
            G<uint8_t>(out + 0x15) = f->dir;  // Directory, after DeletePending
            IoStatus(iosb, kSuccess, 0x18);
            return kSuccess;
        case 14:  // FilePositionInformation
            W64(out, f->pos);
            IoStatus(iosb, kSuccess, 8);
            return kSuccess;
        case 34:  // FileNetworkOpenInformation
            if (f->entry) FillNetworkInfo(out, f->disc ? f->disc.get() : MountedDisc(), *f->entry);
            else FillNetworkInfo(out, f->host);
            IoStatus(iosb, kSuccess, 0x38);
            return kSuccess;
        case 22:  // FileModeInformation
        case 16:
            IoStatus(iosb, kSuccess, 4);
            return kSuccess;
        default:
            LOG_FIRST(8, "NtQueryInformationFile: class %u", cls);
            return kInvalidParameter;
    }
}

KERNEL_EXPORT(226, NtSetInformationFile, 5) {
    uint32_t h = a[0], iosb = a[1], in = a[2], cls = a[4];
    auto f = FileFromHandle(h);
    if (!f) return kInvalidHandle;
    // disc files and redirected read-only HD movies can only be repositioned (14) or queried for basic info (4)
    if ((f->entry || f->external) && cls != 14 && cls != 4) return kAccessDenied;
    std::error_code ec;
    switch (cls) {
        case 14:  // position
            f->pos = R64(in);
            break;
        case 19:  // allocation: only a size below the end of file cuts it
        case 20:  // end of file
            if (f->fp) {
                std::lock_guard<std::mutex> lock(f->io);
                std::fflush(f->fp);
                uint64_t size = fs::file_size(f->host, ec);
                if (cls == 20 || R64(in) < size) fs::resize_file(f->host, R64(in), ec);
            }
            break;
        case 13:  // disposition
            f->delete_on_close = G<uint8_t>(in) != 0;
            break;
        case 10: {  // rename: ReplaceIfExists, RootDirectory, FileName (ANSI_STRING inline)
            uint32_t root = R32(in + 4);
            std::string target = ReadAnsiString(in + 8);
            std::string host = ResolvePath(target, root);
            if (host.empty()) return kObjectPathNotFound;
            if (f->fp) std::fflush(f->fp);
            fs::rename(f->host, host, ec);
            if (ec) return kAccessDenied;
            f->host = host;
            break;
        }
        case 4:  // basic, times and attributes are not kept
            break;
        default:
            LOG_FIRST(8, "NtSetInformationFile: class %u", cls);
            return kInvalidParameter;
    }
    IoStatus(iosb, kSuccess, 0);
    return kSuccess;
}

KERNEL_EXPORT(218, NtQueryVolumeInformationFile, 5) {
    uint32_t iosb = a[1], out = a[2], len = a[3], cls = a[4];
    std::memset(HostPtr(out), 0, len);
    switch (cls) {
        case 3:  // FileFsSizeInformation: 16 GiB total, 8 GiB free in 16 KiB units
            W64(out, 0x100000);
            W64(out + 8, 0x80000);
            W32(out + 0x10, 32);
            W32(out + 0x14, 512);
            IoStatus(iosb, kSuccess, 0x18);
            return kSuccess;
        case 7:  // FileFsFullSizeInformation
            W64(out, 0x100000);
            W64(out + 8, 0x80000);
            W64(out + 0x10, 0x80000);
            W32(out + 0x18, 32);
            W32(out + 0x1C, 512);
            IoStatus(iosb, kSuccess, 0x20);
            return kSuccess;
        case 1:  // FileFsVolumeInformation
            W32(out + 8, 0x12345678);  // VolumeSerialNumber
            IoStatus(iosb, kSuccess, 0x18);
            return kSuccess;
        case 5:  // FileFsAttributeInformation: attributes, max name, name length, "FATX"
            W32(out, 0);
            W32(out + 4, 42);
            W32(out + 8, 4);
            std::memcpy(HostPtr(out + 12), "FATX", 4);
            IoStatus(iosb, kSuccess, 16);
            return kSuccess;
        default:
            LOG_FIRST(8, "NtQueryVolumeInformationFile: class %u", cls);
            return kInvalidParameter;
    }
}

KERNEL_EXPORT(207, NtQueryDirectoryFile, 10) {
    uint32_t h = a[0], event = a[1], apc = a[2], apc_ctx = a[3], iosb = a[4], out = a[5], len = a[6], cls = a[7],
             mask = a[8], restart = a[9];
    auto f = FileFromHandle(h);
    if (!f || !f->dir) return kInvalidHandle;
    if (cls != 1) {
        LOG_FIRST(8, "NtQueryDirectoryFile: class %u", cls);
        return kInvalidParameter;
    }
    std::string pat = mask ? ReadAnsiString(mask) : "*";
    if (!f->listed || (restart & 0xFF)) {
        f->entries.clear();
        f->disc_entries.clear();
        if (f->entry) {
            for (const Disc::Entry& e : f->entry->children)
                if (WildMatch(pat, e.name)) f->disc_entries.push_back(&e);
        } else {
            std::error_code ec;
            for (auto& e : fs::directory_iterator(f->host, ec))
                if (WildMatch(pat, e.path().filename().string())) f->entries.push_back(e);
            std::sort(f->entries.begin(), f->entries.end());
        }
        f->next = 0;
        f->listed = true;
    }
    if (f->next >= (f->entry ? f->disc_entries.size() : f->entries.size())) {
        IoStatus(iosb, kNoMoreFiles, 0);
        return f->next == 0 ? kNoSuchFile : kNoMoreFiles;
    }
    size_t i = f->next++;
    std::string fname = f->entry ? f->disc_entries[i]->name : f->entries[i].path().filename().string();
    uint32_t need = 0x40 + uint32_t(fname.size());
    if (len < need) return kBufferTooSmall;
    std::memset(HostPtr(out), 0, need);
    // times, sizes and attributes sit at the same place
    if (f->entry) FillNetworkInfo(out + 8, f->disc ? f->disc.get() : MountedDisc(), *f->disc_entries[i]);
    else FillNetworkInfo(out + 8, f->entries[i].path());
    // FILE_DIRECTORY_INFORMATION has EndOfFile before AllocationSize, the reverse of the network info
    W32(out + 0x38, R32(out + 8 + 0x30));
    uint64_t alloc = R64(out + 8 + 0x20), eof = R64(out + 8 + 0x28);
    W64(out + 0x28, eof);
    W64(out + 0x30, alloc);
    W32(out + 0x3C, uint32_t(fname.size()));
    std::memcpy(HostPtr(out + 0x40), fname.data(), fname.size());
    IoStatus(iosb, kSuccess, need);
    Complete(event, apc, apc_ctx, iosb);
    return kSuccess;
}

KERNEL_EXPORT(210, NtQueryFullAttributesFile, 2) {
    std::string name = ReadAnsiString(R32(a[0] + 4));
    uint32_t attr_root = R32(a[0]);
    // mirror the open redirect so a size probe before BinkOpen sees the HD file
    if (MovieHdEnabled()) {
        std::string request = RequestPath(name, attr_root);
        MovieRequest req;
        MovieHdProbe probe;
        if (!request.empty() && MovieHdMapRequest(request, req) && MovieHdResolve(req, probe) && probe.found) {
            if (!probe.host_backed) {
                if (auto disc = MovieHdDisc()) {
                    FillNetworkInfo(a[1], disc.get(), *probe.disc_entry);
                    return kSuccess;
                }
            } else {
                FillNetworkInfo(a[1], probe.host_path);
                return kSuccess;
            }
        }
    }
    Target t = Resolve(name, attr_root);
    std::error_code ec;
    if (t.disc ? !t.entry : t.host.empty() || !fs::exists(t.host, ec)) {
        LOG_FIRST(200, "missing %s", name.c_str());
        return kObjectNameNotFound;
    }
    if (t.disc) FillNetworkInfo(a[1], MountedDisc(), *t.entry);
    else FillNetworkInfo(a[1], t.host);
    return kSuccess;
}

KERNEL_EXPORT(195, NtDeleteFile, 1) {
    std::string host = ResolvePath(ReadAnsiString(R32(a[0] + 4)), R32(a[0]));
    std::error_code ec;
    if (host.empty() || !fs::remove(host, ec)) return kObjectNameNotFound;
    return kSuccess;
}

KERNEL_EXPORT(198, NtFlushBuffersFile, 2) {
    if (auto f = FileFromHandle(a[0]))
        if (f->fp) std::fflush(f->fp);
    IoStatus(a[1], kSuccess, 0);
    return kSuccess;
}

KERNEL_EXPORT(200, NtFsControlFile, 10) {
    IoStatus(a[4], kSuccess, 0);
    return kSuccess;
}

// IOCTL_SCSI_PASS_THROUGH_DIRECT: the reply goes to the data buffer the SCSI_PASS_THROUGH_DIRECT names
constexpr uint32_t kScsiPassThroughDirect = 0x4D014;
constexpr uint32_t kSptdTransferLength = 0xC;
constexpr uint32_t kSptdDataBuffer = 0x14;
constexpr uint32_t kSptdCdb = 0x1C;
constexpr uint8_t kModeSense10 = 0x5A;
constexpr uint8_t kXboxSecurityPage = 0x3E;
constexpr uint32_t kSecurityPageBytes = 13;  // mode header, page code and length, then the three bytes XAPI checks

// XAPI starts a title whose media must be an Xbox DVD only once the drive's security page reports an
// authenticated disc (page bytes 2 and 4 set, byte 3 one); the game files stand in for that disc
static void ScsiPassThrough(uint32_t sptd) {
    uint32_t cdb = sptd + kSptdCdb;
    if (G<uint8_t>(cdb) != kModeSense10 || (G<uint8_t>(cdb + 2) & 0x3F) != kXboxSecurityPage) return;
    uint32_t data = R32(sptd + kSptdDataBuffer), n = R32(sptd + kSptdTransferLength);
    if (!data || n < kSecurityPageBytes || n > 0xFF) return;
    std::memset(HostPtr(data), 0, n);
    G<uint8_t>(data + 1) = uint8_t(n - 2);  // mode data length, big endian
    G<uint8_t>(data + 8) = kXboxSecurityPage;
    G<uint8_t>(data + 9) = uint8_t(n - 10);
    G<uint8_t>(data + 10) = 1;
    G<uint8_t>(data + 11) = 1;
    G<uint8_t>(data + 12) = 1;
}

KERNEL_EXPORT(196, NtDeviceIoControlFile, 10) {
    uint32_t iosb = a[4], code = a[5], in = a[6], out = a[8], out_len = a[9];
    LOG_FIRST(16, "NtDeviceIoControlFile: code %08X", code);
    if (out && out_len) std::memset(HostPtr(out), 0, out_len);
    if (code == 0x70000 && out_len >= 0x18) {  // IOCTL_DISK_GET_DRIVE_GEOMETRY
        W64(out, 1000);
        W32(out + 8, 12);
        W32(out + 12, 255);
        W32(out + 16, 63);
        W32(out + 20, 512);
    }
    if (code == kScsiPassThroughDirect && in) ScsiPassThrough(in);
    IoStatus(iosb, kSuccess, out_len);
    return kSuccess;
}

KERNEL_EXPORT(67, IoCreateSymbolicLink, 2) {
    CreateSymbolicLink(ReadAnsiString(a[0]), ReadAnsiString(a[1]));
    return kSuccess;
}

KERNEL_EXPORT(69, IoDeleteSymbolicLink, 1) {
    return DeleteSymbolicLink(ReadAnsiString(a[0])) ? kSuccess : kObjectNameNotFound;
}

KERNEL_EXPORT(203, NtOpenSymbolicLinkObject, 2) {
    std::string name = ObjectName(a[1]);
    std::string target = QuerySymbolicLink(name);
    if (target.empty()) return kObjectNameNotFound;
    auto l = std::make_shared<Link>();
    l->target = target;
    W32(a[0], NewHandle(l));
    return kSuccess;
}

KERNEL_EXPORT(215, NtQuerySymbolicLinkObject, 3) {
    ObjectRef o = FromHandle(a[0]);
    if (!o || o->type != ObjType::SymLink) return kInvalidHandle;
    auto& t = static_cast<Link&>(*o).target;
    uint32_t str = a[1];
    uint16_t maxlen = R16(str + 2);
    if (a[2]) W32(a[2], uint32_t(t.size()));
    if (t.size() > maxlen) return kBufferTooSmall;
    std::memcpy(HostPtr(R32(str + 4)), t.data(), t.size());
    W16(str, uint16_t(t.size()));
    return kSuccess;
}

// M2 filesystem savestate: symbolic links and the mutable UDATA tree ---------------------------------------------
// Device mounts (g_devices) are deliberately NOT restored from snapshots: they are host paths established by
// MountDefaults for the current data directory. Snapshots only carry Xbox symbolic links and canonical Xbox file
// paths, so a crafted snapshot cannot redirect reads/writes to arbitrary host directories.

namespace {

constexpr uint32_t kLinkStateFormat = 2;
constexpr uint32_t kUdataStateFormat = 1;
constexpr uint32_t kMaxLinkEntries = 65536;
constexpr uint32_t kMaxUdataEntries = 65536;
constexpr uint64_t kMaxUdataTotal = 256ull << 20;

bool FilesFail(std::string* error, const std::string& msg) {
    if (error) *error = msg;
    return false;
}

bool ValidLinkKey(const std::string& key) {
    if (!ValidXboxPathNoDots(key, false, true)) return false;
    std::string up = Upper(key);
    return up.rfind("\\??\\", 0) == 0;
}

bool ValidLinkTarget(const std::string& target) {
    if (!ValidXboxPathNoDots(target, true, false)) return false;
    return true;
}

bool ParseLinkState(state::SnapshotReader& r, std::map<std::string, std::string>* links, std::string* error) {
    try {
        uint32_t format = r.U32();
        if (format != kLinkStateFormat) return FilesFail(error, "filesystem links: unsupported format");
        uint32_t link_count = r.U32();
        if (link_count > kMaxLinkEntries) return FilesFail(error, "filesystem links: link count exceeds limit");
        std::map<std::string, std::string> l;
        for (uint32_t i = 0; i < link_count; i++) {
            std::string key = r.Str(), value = r.Str();
            if (!ValidLinkKey(key)) return FilesFail(error, "filesystem links: invalid link key");
            if (!ValidLinkTarget(value)) return FilesFail(error, "filesystem links: invalid link target");
            if (!l.emplace(key, value).second) return FilesFail(error, "filesystem links: duplicate link key");
        }
        if (!r.AtEnd()) return FilesFail(error, "filesystem links: trailing bytes");
        if (links) *links = std::move(l);
        return true;
    } catch (const state::SnapshotError& e) {
        return FilesFail(error, std::string("filesystem links: ") + e.what());
    }
}

struct LinkPending {
    bool prepared = false;
    bool committed = false;
    std::map<std::string, std::string> links;
    std::map<std::string, std::string> prev_links;
};
LinkPending g_link_pending;

bool ValidUdataRel(const std::string& rel) {
    if (rel.empty() || rel.size() > 1024) return false;
    if (rel.front() == '/' || rel.back() == '/') return false;
    for (char c : rel) {
        unsigned char u = uint8_t(c);
        if (u == '\\' || u == ':' || u < 0x20) return false;
    }
    size_t s = 0;
    while (s <= rel.size()) {
        size_t e = rel.find('/', s);
        if (e == std::string::npos) e = rel.size();
        std::string part = rel.substr(s, e - s);
        if (IsDotOrDotDotOrEmptyAfterTrim(part)) return false;
        if (e == rel.size()) break;
        s = e + 1;
    }
    return true;
}

bool GetUdataRoot(fs::path& root, std::string* error) {
    std::lock_guard<std::mutex> lock(g_links_lock);
    auto it = g_devices.find("\\DEVICE\\HARDDISK0\\PARTITION1");
    if (it == g_devices.end() || it->second.empty()) return FilesFail(error, "filesystem: partition 1 is not mounted");
    root = it->second / "UDATA";
    return true;
}

struct UdataFileEntry {
    std::string rel;
    uint64_t size = 0;
};

bool ParseUdata(state::SnapshotReader& r, std::vector<std::string>* dirs, std::vector<UdataFileEntry>* files,
                std::string* error, bool skip_data) {
    try {
        uint32_t format = r.U32();
        if (format != kUdataStateFormat) return FilesFail(error, "UDATA: unsupported format");
        uint32_t dir_count = r.U32();
        if (dir_count > kMaxUdataEntries) return FilesFail(error, "UDATA: directory count exceeds limit");
        std::vector<std::string> d;
        std::unordered_set<std::string> seen;
        for (uint32_t i = 0; i < dir_count; i++) {
            std::string rel = r.Str();
            if (!ValidUdataRel(rel)) return FilesFail(error, "UDATA: invalid directory path");
            if (!seen.insert(Upper(rel)).second) return FilesFail(error, "UDATA: duplicate directory path");
            d.push_back(std::move(rel));
        }
        uint32_t file_count = r.U32();
        if (file_count > kMaxUdataEntries) return FilesFail(error, "UDATA: file count exceeds limit");
        std::vector<UdataFileEntry> f;
        std::unordered_set<std::string> file_paths;
        uint64_t total = 0;
        for (uint32_t i = 0; i < file_count; i++) {
            std::string rel = r.Str();
            uint64_t size = r.U64();
            if (!ValidUdataRel(rel)) return FilesFail(error, "UDATA: invalid file path");
            std::string up = Upper(rel);
            if (!seen.insert(up).second) return FilesFail(error, "UDATA: duplicate file/directory path");
            file_paths.insert(up);
            if (size > kMaxUdataTotal || total + size > kMaxUdataTotal)
                return FilesFail(error, "UDATA: file data exceeds size limit");
            total += size;
            if (size > r.Remaining()) return FilesFail(error, "UDATA: truncated file data");
            if (skip_data)
                r.Skip(size_t(size));
            else
                (void)r.Bytes(size_t(size));
            f.push_back({std::move(rel), size});
        }
        if (!r.AtEnd()) return FilesFail(error, "UDATA: trailing bytes");
        // Reject parent-child conflicts: a file cannot be the parent of another file or directory.
        auto has_file_ancestor = [&](const std::string& rel) {
            std::string up = Upper(rel);
            for (size_t pos = up.find('/'); pos != std::string::npos; pos = up.find('/', pos + 1))
                if (file_paths.count(up.substr(0, pos))) return true;
            return false;
        };
        for (const auto& dpath : d)
            if (has_file_ancestor(dpath))
                return FilesFail(error, "UDATA: directory path has a file as a parent directory");
        for (const auto& entry : f)
            if (has_file_ancestor(entry.rel))
                return FilesFail(error, "UDATA: file path has a file as a parent directory");
        if (dirs) *dirs = std::move(d);
        if (files) *files = std::move(f);
        return true;
    } catch (const state::SnapshotError& e) {
        return FilesFail(error, std::string("UDATA: ") + e.what());
    }
}

struct UdataPending {
    bool staged = false;
    bool committed = false;
    bool had_root = false;
    bool backup_needed = false;  // root moved to backup but stage->root failed; rollback must rename backup back
    fs::path root, stage, backup;
};
UdataPending g_udata_pending;
std::atomic<uint64_t> g_udata_counter{0};

fs::path SiblingTempPath(const fs::path& root, const char* tag) {
    fs::path p = root.parent_path();
    std::string name = PathToUtf8(root.filename()) + "." + tag + "." + std::to_string(g_udata_counter.fetch_add(1)) + "." +
                       std::to_string(state::NowUnixMs());
    return p / PathFromUtf8(name);
}

bool WriteStagedFile(const fs::path& target, const uint8_t* data, uint64_t size, std::string* error) {
    fs::path parent = target.parent_path();
    std::error_code ec;
    if (!parent.empty()) {
        fs::create_directories(parent, ec);
        if (ec) return FilesFail(error, "UDATA: cannot create staged directory: " + ec.message());
    }
    FILE* f = OpenHostFile(target, "wb");
    if (!f) return FilesFail(error, "UDATA: cannot create staged file");
    bool ok = true;
    if (size && std::fwrite(data, 1, size_t(size), f) != size_t(size)) ok = false;
    if (ok && std::fflush(f) != 0) ok = false;
#ifdef _WIN32
    if (ok && _commit(_fileno(f)) != 0) ok = false;
#endif
    if (std::fclose(f) != 0) ok = false;
    if (!ok) {
        fs::remove(target, ec);
        return FilesFail(error, "UDATA: cannot write staged file");
    }
    return true;
}

}  // namespace

void SaveLinkState(state::SnapshotWriter& w) {
    std::lock_guard<std::mutex> lock(g_links_lock);
    w.U32(kLinkStateFormat);
    w.U32(uint32_t(g_links.size()));
    for (auto& [key, value] : g_links) {
        w.Str(key);
        w.Str(value);
    }
}

bool ValidateLinkState(state::SnapshotReader& r, std::string* error) { return ParseLinkState(r, nullptr, error); }

bool PrepareLinkState(state::SnapshotReader& r, std::string* error) {
    std::map<std::string, std::string> links;
    if (!ParseLinkState(r, &links, error)) return false;
    g_link_pending = LinkPending{};
    g_link_pending.links = std::move(links);
    g_link_pending.prepared = true;
    return true;
}

void CommitLinkState() {
    if (!g_link_pending.prepared) return;
    std::lock_guard<std::mutex> lock(g_links_lock);
    g_link_pending.prev_links = g_links;
    g_links = g_link_pending.links;
    g_link_pending.committed = true;
}

void RollbackLinkState() {
    if (g_link_pending.committed) {
        std::lock_guard<std::mutex> lock(g_links_lock);
        g_links = g_link_pending.prev_links;
    }
    g_link_pending = LinkPending{};
}

void FinalizeLinkState() { g_link_pending = LinkPending{}; }

bool RestoreLinkState(state::SnapshotReader& r, std::string* error) {
    std::map<std::string, std::string> links;
    if (!ParseLinkState(r, &links, error)) return false;
    std::lock_guard<std::mutex> lock(g_links_lock);
    g_links = std::move(links);
    return true;
}

bool SaveUdataState(state::SnapshotWriter& w, std::string* error) {
    fs::path root;
    if (!GetUdataRoot(root, error)) return false;
    std::vector<std::string> dirs;
    std::vector<std::string> files;
    std::error_code ec;
    bool exists = fs::exists(root, ec);
    if (ec) return FilesFail(error, "UDATA: cannot inspect root: " + ec.message());
    if (exists) {
        if (!fs::is_directory(root, ec)) return FilesFail(error, "UDATA: root is not a directory");
        fs::recursive_directory_iterator it(root, ec), end;
        while (!ec && it != end) {
            auto rel = it->path().lexically_relative(root);
            std::string rel_s = RelativeGeneric(rel);
            fs::file_status st = it->symlink_status(ec);
            if (ec) return FilesFail(error, "UDATA: cannot inspect entry: " + ec.message());
            if (fs::is_symlink(st)) return FilesFail(error, "UDATA: symbolic links are not supported: " + rel_s);
            if (fs::is_directory(st)) {
                dirs.push_back(std::move(rel_s));
            } else if (fs::is_regular_file(st)) {
                files.push_back(std::move(rel_s));
            } else {
                return FilesFail(error, "UDATA: unsupported entry type: " + rel_s);
            }
            it.increment(ec);
        }
        if (ec) return FilesFail(error, "UDATA: directory walk failed: " + ec.message());
    }
    std::sort(dirs.begin(), dirs.end());
    std::sort(files.begin(), files.end());
    uint64_t total = 0;
    for (auto& rel : files) {
        uint64_t size = fs::file_size(root / PathFromUtf8(rel), ec);
        if (ec) return FilesFail(error, "UDATA: cannot stat file: " + ec.message());
        if (size > kMaxUdataTotal || total + size > kMaxUdataTotal)
            return FilesFail(error, "UDATA: tree exceeds size limit");
        total += size;
    }
    w.U32(kUdataStateFormat);
    w.U32(uint32_t(dirs.size()));
    for (auto& d : dirs) w.Str(d);
    w.U32(uint32_t(files.size()));
    for (auto& rel : files) {
        fs::path p = root / PathFromUtf8(rel);
        uint64_t size = fs::file_size(p, ec);
        if (ec) return FilesFail(error, "UDATA: cannot stat file: " + ec.message());
        w.Str(rel);
        w.U64(size);
        if (!size) continue;
        FILE* f = OpenHostFile(p, "rb");
        if (!f) return FilesFail(error, "UDATA: cannot open file for reading: " + rel);
        std::vector<uint8_t> buf(static_cast<size_t>(size));
        size_t n = std::fread(buf.data(), 1, buf.size(), f);
        std::fclose(f);
        if (n != buf.size()) return FilesFail(error, "UDATA: short read: " + rel);
        w.Raw(buf.data(), buf.size());
    }
    return true;
}

bool ValidateUdataState(state::SnapshotReader& r, std::string* error) {
    return ParseUdata(r, nullptr, nullptr, error, true);
}

bool StageUdataRestore(state::SnapshotReader& r, std::string* error) {
    {
        state::SnapshotReader check = r;
        if (!ParseUdata(check, nullptr, nullptr, error, true)) return false;
    }
    fs::path root;
    if (!GetUdataRoot(root, error)) return false;
    if (g_udata_pending.staged || g_udata_pending.committed) RollbackUdataRestore();
    std::error_code ec;
    fs::create_directories(root.parent_path(), ec);
    if (ec) return FilesFail(error, "UDATA: cannot create data root: " + ec.message());
    fs::path stage = SiblingTempPath(root, "stage");
    fs::remove_all(stage, ec);
    fs::create_directories(stage, ec);
    if (ec) return FilesFail(error, "UDATA: cannot create staging directory: " + ec.message());
    try {
        (void)r.U32();
        uint32_t dir_count = r.U32();
        std::vector<std::string> dirs;
        dirs.reserve(dir_count);
        for (uint32_t i = 0; i < dir_count; i++) dirs.push_back(r.Str());
        uint32_t file_count = r.U32();
        for (auto& rel : dirs) {
            fs::create_directories(stage / PathFromUtf8(rel), ec);
            if (ec) {
                fs::remove_all(stage, ec);
                return FilesFail(error, "UDATA: cannot create staged directory " + rel + ": " + ec.message());
            }
        }
        for (uint32_t i = 0; i < file_count; i++) {
            std::string rel = r.Str();
            uint64_t size = r.U64();
            const uint8_t* data = r.Bytes(size_t(size));
            if (!WriteStagedFile(stage / PathFromUtf8(rel), data, size, error)) {
                fs::remove_all(stage, ec);
                return false;
            }
        }
        if (!r.AtEnd()) {
            fs::remove_all(stage, ec);
            return FilesFail(error, "UDATA: trailing bytes");
        }
    } catch (const state::SnapshotError& e) {
        fs::remove_all(stage, ec);
        return FilesFail(error, std::string("UDATA: ") + e.what());
    }
    g_udata_pending = UdataPending{};
    g_udata_pending.root = root;
    g_udata_pending.stage = stage;
    g_udata_pending.staged = true;
    return true;
}

bool CommitUdataRestore(std::string* error) {
    if (!g_udata_pending.staged) return FilesFail(error, "UDATA: no staged restore");
    std::error_code ec;
    bool had_root = fs::exists(g_udata_pending.root, ec);
    if (ec) return FilesFail(error, "UDATA: cannot inspect live root: " + ec.message());
    fs::path backup;
    if (had_root) {
        backup = SiblingTempPath(g_udata_pending.root, "backup");
        fs::remove_all(backup, ec);
        if (ec) return FilesFail(error, "UDATA: cannot clear backup path: " + ec.message());
        fs::rename(g_udata_pending.root, backup, ec);
        if (ec) return FilesFail(error, "UDATA: cannot move live tree aside (open handles?): " + ec.message());
    }
    fs::rename(g_udata_pending.stage, g_udata_pending.root, ec);
    if (ec) {
        std::string msg = "UDATA: cannot move staged tree into place: " + ec.message();
        if (had_root) {
            std::error_code ec2;
            fs::rename(backup, g_udata_pending.root, ec2);
            if (ec2) {
                g_udata_pending.had_root = true;
                g_udata_pending.backup = backup;
                g_udata_pending.backup_needed = true;
                msg += "; restoring backup from '" + PathToUtf8(backup) + "' failed: " + ec2.message();
            }
        }
        return FilesFail(error, msg);
    }
    g_udata_pending.had_root = had_root;
    g_udata_pending.backup = backup;
    g_udata_pending.committed = true;
    return true;
}

bool RollbackUdataRestore(std::string* error) {
    std::error_code ec;
    bool ok = true;
    auto record = [&](const std::string& msg) {
        ok = false;
        if (error && error->empty()) *error = msg;
        LOGE("UDATA: %s", msg.c_str());
    };
    if (g_udata_pending.committed) {
        fs::remove_all(g_udata_pending.root, ec);
        if (ec) record("rollback could not remove restored root: " + ec.message());
        if (g_udata_pending.had_root && !g_udata_pending.backup.empty()) {
            std::error_code ec2;
            fs::rename(g_udata_pending.backup, g_udata_pending.root, ec2);
            if (ec2)
                record("rollback could not restore backup '" + PathToUtf8(g_udata_pending.backup) +
                       "': " + ec2.message());
        }
    } else if (g_udata_pending.staged) {
        fs::remove_all(g_udata_pending.stage, ec);
        if (ec) record("rollback could not remove staged tree: " + ec.message());
        if (g_udata_pending.backup_needed && g_udata_pending.had_root && !g_udata_pending.backup.empty()) {
            std::error_code ec2;
            fs::rename(g_udata_pending.backup, g_udata_pending.root, ec2);
            if (ec2)
                record("rollback could not restore backup '" + PathToUtf8(g_udata_pending.backup) +
                       "': " + ec2.message());
        }
    }
    g_udata_pending = UdataPending{};
    return ok;
}

void FinalizeUdataRestore() {
    std::error_code ec;
    if (g_udata_pending.committed && g_udata_pending.had_root && !g_udata_pending.backup.empty()) {
        fs::remove_all(g_udata_pending.backup, ec);
        if (ec) LOGW("UDATA: could not remove backup '%s': %s", PathToUtf8(g_udata_pending.backup).c_str(), ec.message().c_str());
    }
    if (g_udata_pending.staged) fs::remove_all(g_udata_pending.stage, ec);
    g_udata_pending = UdataPending{};
}

bool RestoreUdataState(state::SnapshotReader& r, std::string* error) {
    if (!StageUdataRestore(r, error)) return false;
    if (!CommitUdataRestore(error)) {
        RollbackUdataRestore();
        return false;
    }
    FinalizeUdataRestore();
    return true;
}

}  // namespace kernel
