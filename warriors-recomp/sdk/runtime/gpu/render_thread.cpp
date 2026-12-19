// The Direct3D 12 backend on a thread of its own. The title's render thread records each call with what the console
// takes at call time (state changes, resource headers, indices, rects) and goes on; vertex, texture and surface memory
// are read when the draw runs, as the console's GPU reads them after the call returns. The XDK's fences, busy checks
// and locks wait for that.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <smmintrin.h>

#include <algorithm>
#include <bit>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "core/diag.h"
#include "core/log.h"
#include "gpu/backend.h"
#include "gpu/simple_dirty.h"
#include "kernel/kernel.h"
#include "kernel/memory.h"
#include "state/exec.h"

namespace gpu {

namespace {

// commands handed over at once, so the render thread keeps close behind and a wait is short
constexpr uint32_t kBatchCommands = 64;
constexpr uint32_t kThreadedStateFormat = 0x54485244u;  // "THRD" threaded-backend wrapper

// resource headers the render thread reads: common, data, lock, format, size
constexpr uint32_t kHeaderBytes = 20, kHeaderSlot = 32;
constexpr uint32_t kHeaderRing = 1u << 20;  // guest memory for header copies; a copy is renewed after half a ring

enum class WaitFor : uint8_t { ReadBack, Resource, Fence, Flush, Copy, Frame, Count };

enum class Op : uint8_t { State, Draw, Clear, Copy, Present, Sync, RecordLate, Flush, Gamma, ClearReport, GetReport };

struct Cmd {
    Op op;
    uint32_t a = 0, b = 0, c = 0, d = 0;
    float f = 0;
    uint32_t data = 0, size = 0;  // bytes in Batch::bytes
    int32_t vs = -1, ps = -1;     // index in Batch::vs / ps: the shader changed
    Surface s1, s2;
};

struct Batch {
    uint64_t id = 0;
    std::vector<Cmd> cmds;
    std::vector<uint8_t> bytes;
    std::vector<std::shared_ptr<VertexShader>> vs;
    std::vector<std::shared_ptr<PixelShader>> ps;
};

// the plain data in State, around its shader pointers and the resource headers (sent as copies); of the transforms only
// view, projection, texture and world are drawn with
struct Range {
    size_t off, len;
};
size_t At(const State& s, const void* p) { return size_t(static_cast<const uint8_t*>(p) - reinterpret_cast<const uint8_t*>(&s)); }
std::vector<Range> StateRanges() {
    static const State s;
    return {
        {At(s, &s.rs), At(s, &s.textures) - At(s, &s.rs)},  // simple goes by SendSimple
        {At(s, &s.index_buffer), At(s, &s.vs) - At(s, &s.index_buffer)},
        {At(s, &s.vsc), At(s, &s.rt) - At(s, &s.vsc)},
        {At(s, &s.scissor_count), At(s, &s.transforms) - At(s, &s.scissor_count)},
        {At(s, &s.transforms[2]), 2 * sizeof(s.transforms[0])},
        {At(s, &s.transforms[16]), 4 * sizeof(s.transforms[0])},
        {At(s, &s.transforms[256]), sizeof(s.transforms[0])},
        {At(s, &s.material), sizeof(State) - At(s, &s.material)},
    };
}

// equal bytes, 16 at a time: most of the state is compared on every draw
bool Same(const uint8_t* a, const uint8_t* b, size_t n) {
    size_t i = 0;
    __m128i diff = _mm_setzero_si128();
    for (; i + 16 <= n; i += 16)
        diff = _mm_or_si128(diff, _mm_xor_si128(_mm_loadu_si128(reinterpret_cast<const __m128i*>(a + i)),
                                                _mm_loadu_si128(reinterpret_cast<const __m128i*>(b + i))));
    if (!_mm_testz_si128(diff, diff)) return false;
    return i == n || !std::memcmp(a + i, b + i, n - i);
}

using Clock = std::chrono::steady_clock;
uint64_t Ns(Clock::time_point t) { return uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - t).count()); }

class Threaded final : public Backend {
    struct ControlRequest {
        enum class Kind { Capture, Restore, Flush } kind = Kind::Flush;
        // The request owns copies of the caller's writer/reader/map/error so a timed-out request can be abandoned
        // safely while the worker may still be inside the inner backend call.
        state::SnapshotWriter writer;
        state::SnapshotReader reader;
        mem::GuestMemoryMap map;
        bool has_map = false;
        std::string error;
        bool result = false;
        bool done = false;
        bool started = false;
        bool cancelled = false;
        std::mutex mu;
        std::condition_variable cv;
    };

public:
    explicit Threaded(std::unique_ptr<Backend> inner) : inner_(std::move(inner)), ranges_(StateRanges()) {
        ring_ = mem::AllocSystem(kHeaderRing, 64);
        cur_ = NewBatch();
        if (!StartWorker()) LOGE("render thread: could not start render worker");
    }
    ~Threaded() override {
        {
            std::lock_guard lock(m_);
            stopping_ = true;
            stop_ = true;
            for (auto& req : control_) {
                std::lock_guard rl(req->mu);
                req->done = true;
                req->result = false;
                req->error = "render thread stopped";
                req->cv.notify_all();
            }
            control_.clear();
        }
        cv_.notify_all();
        if (worker_.joinable()) worker_.join();
        std::lock_guard lock(m_);
        for (Batch* b : queue_) delete b;
        queue_.clear();
        for (Batch* b : free_) delete b;
        free_.clear();
        delete cur_;
        cur_ = nullptr;
    }

    bool Init(uint32_t width, uint32_t height) override { return inner_->Init(width, height); }

    bool CaptureState(state::SnapshotWriter& w, const mem::GuestMemoryMap* map, std::string* error) override {
        auto req = std::make_shared<ControlRequest>();
        req->kind = ControlRequest::Kind::Capture;
        req->writer = w;
        if (map) {
            req->map = *map;
            req->has_map = true;
        }
        bool ok = RunControl(req, error);
        if (ok) w = req->writer;
        return ok;
    }
    bool ValidateState(state::SnapshotReader& r, const mem::GuestMemoryMap* map, std::string* error) override {
        // Non-mutating validation does not touch the inner backend's live state and may run on the controller thread.
        try {
            uint32_t format = r.U32();
            if (format != kThreadedStateFormat) {
                if (error) *error = "threaded GPU state has an unsupported format";
                return false;
            }
            uint64_t next_id = r.U64();
            uint64_t done = r.U64();
            uint64_t last_present = r.U64();
            (void)r.U64();  // presents
            if (done > next_id || last_present > next_id) {
                if (error) *error = "threaded GPU state has invalid batch counters";
                return false;
            }
        } catch (const state::SnapshotError& e) {
            if (error) *error = std::string("threaded GPU state: ") + e.what();
            return false;
        }
        if (!inner_->ValidateState(r, map, error)) return false;
        if (!r.AtEnd()) {
            if (error) *error = "threaded GPU state has trailing bytes";
            return false;
        }
        return true;
    }
    bool RestoreState(state::SnapshotReader& r, const mem::GuestMemoryMap* map, std::string* error) override {
        auto req = std::make_shared<ControlRequest>();
        req->kind = ControlRequest::Kind::Restore;
        req->reader = r;
        if (map) {
            req->map = *map;
            req->has_map = true;
        }
        bool ok = RunControl(req, error);
        if (ok) r = req->reader;
        return ok;
    }
    bool EnsureWorker() override {
        std::unique_lock lock(m_);
        return EnsureWorkerLocked(lock);
    }

    void Draw(const State& s, uint32_t prim, uint32_t start, uint32_t count, const uint8_t* indices) override {
        auto t = Clock::now();
        SendState(s);
        Cmd c{Op::Draw};
        c.a = prim;
        c.b = start;
        c.c = count;
        if (indices) {
            c.d = 1;
            c.data = Put(indices, size_t(count) * 2);
        }
        cur_->cmds.push_back(c);
        for (uint32_t tex : s.textures) Use(tex);
        for (uint32_t pal : s.palettes) Use(pal);
        for (const auto& st : s.streams) Use(st.vb);
        Use(s.rt.header);
        Use(s.zs.header);
        Written(s.rt);
        if (cur_->cmds.size() >= kBatchCommands) Submit();
        g_perf_capture_ns += Ns(t);
    }

    void Clear(const State& s, uint32_t count, const uint8_t* rects, uint32_t flags, uint32_t color, float z, uint32_t stencil) override {
        auto t = Clock::now();
        SendState(s);
        Cmd c{Op::Clear};
        c.a = count;
        c.b = flags;
        c.c = color;
        c.d = stencil;
        c.f = z;
        if (count && rects) {
            c.data = Put(rects, size_t(count) * 16);
            c.size = count * 16;
        }
        cur_->cmds.push_back(c);
        Use(s.rt.header);
        Use(s.zs.header);
        if (flags & kClearTarget) Written(s.rt);
        g_perf_capture_ns += Ns(t);
    }

    // rects and points are taken now; the copy itself, CPU or GPU, runs in order like the console's
    void Copy(const Surface& src, const Surface& dst, uint32_t count, uint32_t src_rects, uint32_t dst_points) override {
        auto t = Clock::now();
        Cmd c{Op::Copy};
        c.a = count;
        c.b = count && src_rects ? Scratch(kernel::HostPtr(src_rects), count * 16) : 0;
        c.c = count && dst_points ? Scratch(kernel::HostPtr(dst_points), count * 8) : 0;
        c.s1 = src;
        c.s1.header = Header(src.header);
        c.s2 = dst;
        c.s2.header = Header(dst.header);
        cur_->cmds.push_back(c);
        Use(src.header);
        Use(dst.header);
        Written(dst);
        g_perf_capture_ns += Ns(t);
    }

    void Present(const Surface& front) override {
        auto t = Clock::now();
        Cmd c{Op::Present};
        c.s1 = front;
        c.s1.header = Header(front.header);
        cur_->cmds.push_back(c);
        Use(front.header);
        uint64_t id = Submit();
        g_perf_capture_ns += Ns(t);
        // the title records one frame while the one before it draws, on the GPU too: a GPU bound frame rate then paces
        // the game like a frame rate cap, and the frame times the game measures match the frames shown
        Wait(last_present_, WaitFor::Frame, nullptr);
        if (presents_) inner_->WaitGpuFrame(presents_ - 1);
        presents_++;
        last_present_ = id;
    }

    void Sync(uint32_t data, uint32_t) override { ReadBack(data, false); }

    void SyncLate(uint32_t data) override {
        if (!inner_->DeliverLate(data)) {
            if (diag::Perf()) LOG_FIRST(16, "render thread: no finished copy of %08X for a NOOVERWRITE lock, reading it back now", data);
            written_.insert(data);
            ReadBack(data, true);
        }
        Cmd c{Op::RecordLate};
        c.a = data;
        cur_->cmds.push_back(c);
    }

    void Flush() override {
        auto req = std::make_shared<ControlRequest>();
        req->kind = ControlRequest::Kind::Flush;
        std::string err;
        if (!RunControl(req, &err)) LOG_FIRST(8, "render thread: flush failed: %s", err.c_str());
    }

    void SetGamma(const uint8_t* ramp) override {
        Cmd c{Op::Gamma};
        c.data = Put(ramp, 768);
        cur_->cmds.push_back(c);
    }

    void ClearReport() override { cur_->cmds.push_back(Cmd{Op::ClearReport}); }
    void GetReport(uint32_t report) override {
        Cmd c{Op::GetReport};
        c.a = report;
        cur_->cmds.push_back(c);
    }

    uint32_t Fence() override { return uint32_t(cur_->id); }
    bool FencePending(uint32_t fence) override { return fence > done_.load(); }
    void WaitFence(uint32_t fence) override { Wait(fence, WaitFor::Fence, "fence"); }
    bool Busy(uint32_t resource) override {
        auto it = last_use_.find(resource);
        return it != last_use_.end() && it->second > done_.load();
    }
    void WaitResource(uint32_t resource) override {
        auto it = last_use_.find(resource);
        if (it != last_use_.end()) Wait(it->second, WaitFor::Resource, "resource");
    }

private:
    bool StartWorkerLocked() {
        if (worker_running_) return true;
        if (stopping_) return false;
        if (worker_.joinable()) worker_.join();
        worker_running_ = true;
        worker_exiting_ = false;
        exited_ = false;
        stop_ = false;
        try {
            worker_ = std::thread([this] { Run(); });
        } catch (const std::exception& e) {
            LOG_FIRST(4, "render thread: could not start worker: %s", e.what());
            worker_running_ = false;
            exited_ = true;
            return false;
        }
        return true;
    }

    bool StartWorker() {
        std::lock_guard lock(m_);
        return StartWorkerLocked();
    }

    // Waits out a worker that is unwinding after a load abort before restarting it: WaitUnwound can return as soon
    // as HostWorkerEnd runs, slightly before the worker thread finishes its cleanup and clears worker_running_.
    bool EnsureWorkerLocked(std::unique_lock<std::mutex>& lock) {
        if (stopping_) return false;
        if (worker_running_ && worker_exiting_) {
            done_cv_.wait(lock, [&] { return !worker_running_; });
        }
        if (worker_running_) return true;
        if (worker_.joinable()) worker_.join();
        return StartWorkerLocked();
    }

    bool RunControl(const std::shared_ptr<ControlRequest>& req, std::string* caller_error) {
        {
            std::unique_lock lock(m_);
            if (!EnsureWorkerLocked(lock)) {
                if (caller_error) *caller_error = "render worker is not running";
                return false;
            }
            control_.push_back(req);
        }
        cv_.notify_all();
        std::unique_lock rl(req->mu);
        bool ok = req->cv.wait_for(rl, std::chrono::seconds(30), [&] { return req->done; });
        if (!ok) {
            if (!req->started) req->cancelled = true;
            // Bounded drain: the request owns its writer/reader/map/error copies, so after this wait the caller can
            // safely return even if the worker is still stuck in an inner backend call.
            bool finished = req->cv.wait_for(rl, std::chrono::seconds(5), [&] { return req->done; });
            if (caller_error) {
                if (finished && !req->error.empty()) *caller_error = req->error;
                else *caller_error = "render thread control request timed out";
            }
            return false;
        }
        if (caller_error && !req->error.empty()) *caller_error = req->error;
        return req->result;
    }

    void ExecuteBatch(Batch* b) {
        for (const Cmd& c : b->cmds) Execute(*b, c);
        uint64_t id = b->id;
        b->cmds.clear();
        b->bytes.clear();
        b->vs.clear();
        b->ps.clear();
        {
            std::lock_guard lock(m_);
            free_.push_back(b);
            done_.store(id);
        }
        done_cv_.notify_all();
    }

    void DrainAllBatches() {
        for (;;) {
            Batch* b = nullptr;
            {
                std::lock_guard lock(m_);
                if (!queue_.empty()) {
                    b = queue_.front();
                    queue_.pop_front();
                }
            }
            if (!b) break;
            ExecuteBatch(b);
        }
        if (cur_ && !cur_->cmds.empty()) {
            Batch* b = cur_;
            cur_ = NewBatch();
            ExecuteBatch(b);
        }
    }

    void DropAllBatches() {
        std::lock_guard lock(m_);
        for (Batch* b : queue_) {
            b->cmds.clear();
            b->bytes.clear();
            b->vs.clear();
            b->ps.clear();
            free_.push_back(b);
        }
        queue_.clear();
        if (cur_) {
            cur_->cmds.clear();
            cur_->bytes.clear();
            cur_->vs.clear();
            cur_->ps.clear();
        }
    }

    void ResetSenderCaches(uint64_t next_id, uint64_t done, uint64_t last_present, uint64_t presents) {
        std::lock_guard lock(m_);
        for (Batch* b : queue_) {
            b->cmds.clear();
            b->bytes.clear();
            b->vs.clear();
            b->ps.clear();
            free_.push_back(b);
        }
        queue_.clear();
        delete cur_;
        cur_ = nullptr;
        headers_.clear();
        recent_headers_ = {};
        recent_uses_ = {};
        last_use_.clear();
        written_.clear();
        logged_.clear();
        sent_ = State{};
        state_ = State{};
        ring_pos_ = 0;
        // next_id is the sender's open batch id at capture; reuse it for the first post-restore batch and keep
        // the completed high-water mark at done so waits for earlier presentations stay satisfied.
        next_id_ = next_id ? next_id - 1 : 0;
        done_.store(done);
        last_present_ = last_present;
        presents_ = presents;
        Batch* b = nullptr;
        if (free_.empty()) {
            b = new Batch;
        } else {
            b = free_.back();
            free_.pop_back();
        }
        b->id = ++next_id_;
        cur_ = b;
        g_simple_dirty = {~0ull, ~0ull};
    }

    bool ServiceControl() {
        std::shared_ptr<ControlRequest> req;
        {
            std::lock_guard lock(m_);
            if (control_.empty()) return false;
            req = control_.front();
            control_.pop_front();
        }
        {
            std::lock_guard rl(req->mu);
            if (req->cancelled) {
                req->result = false;
                req->done = true;
                req->cv.notify_all();
                return true;
            }
            req->started = true;
        }
        bool result = false;
        std::string* err = &req->error;
        const mem::GuestMemoryMap* map = req->has_map ? &req->map : nullptr;
        try {
            switch (req->kind) {
                case ControlRequest::Kind::Capture: {
                    DrainAllBatches();
                    req->writer.U32(kThreadedStateFormat);
                    req->writer.U64(next_id_);
                    req->writer.U64(done_.load());
                    req->writer.U64(last_present_);
                    req->writer.U64(presents_);
                    result = inner_->CaptureState(req->writer, map, err);
                    break;
                }
                case ControlRequest::Kind::Restore: {
                    DropAllBatches();
                    uint32_t format = req->reader.U32();
                    if (format != kThreadedStateFormat) {
                        if (err) *err = "threaded GPU state has an unsupported format";
                        result = false;
                        break;
                    }
                    uint64_t next_id = req->reader.U64();
                    uint64_t done = req->reader.U64();
                    uint64_t last_present = req->reader.U64();
                    uint64_t presents = req->reader.U64();
                    result = inner_->RestoreState(req->reader, map, err);
                    if (result && !req->reader.AtEnd()) {
                        if (err) *err = "threaded GPU state has trailing bytes";
                        result = false;
                    }
                    if (result) ResetSenderCaches(next_id, done, last_present, presents);
                    break;
                }
                case ControlRequest::Kind::Flush:
                    DrainAllBatches();
                    inner_->Flush();
                    result = true;
                    break;
            }
        } catch (const std::exception& e) {
            if (err) *err = std::string("render thread control: ") + e.what();
            result = false;
        } catch (...) {
            if (err) *err = "render thread control failed";
            result = false;
        }
        {
            std::lock_guard rl(req->mu);
            req->result = result;
            req->done = true;
        }
        req->cv.notify_all();
        return true;
    }

    Batch* NewBatch() {
        Batch* b;
        {
            std::lock_guard lock(m_);
            if (free_.empty()) {
                b = new Batch;
            } else {
                b = free_.back();
                free_.pop_back();
            }
        }
        b->id = ++next_id_;
        return b;
    }

    uint32_t Put(const void* p, size_t n) {
        size_t at = (cur_->bytes.size() + 3) & ~size_t(3);
        cur_->bytes.resize(at + n);
        std::memcpy(cur_->bytes.data() + at, p, n);
        return uint32_t(at);
    }

    void ReadBack(uint32_t data, bool late) {
        // only surfaces the GPU wrote since the last read-back hold anything newer than guest memory
        if (!written_.erase(data)) return;
        (late ? g_perf_sync_late : g_perf_sync_block)++;
        if (diag::Perf() && logged_.insert(uint64_t(data) << 1 | (late ? 1 : 0)).second)
            LOGI("render thread: read-back of %08X for %s", data, late ? "a NOOVERWRITE lock without a finished copy" : "a lock / BlockOnResource");
        Cmd c{Op::Sync};
        c.a = data;
        cur_->cmds.push_back(c);
        Wait(Submit(), WaitFor::ReadBack, "read-back");
    }

    // bytes the render thread reads through a guest address, in the header ring
    uint32_t Scratch(const void* p, uint32_t n) {
        uint32_t size = (n + kHeaderSlot - 1) & ~(kHeaderSlot - 1);
        if (ring_pos_ % kHeaderRing + size > kHeaderRing) ring_pos_ += kHeaderRing - ring_pos_ % kHeaderRing;
        uint32_t at = ring_ + uint32_t(ring_pos_ % kHeaderRing);
        ring_pos_ += size;
        std::memcpy(kernel::HostPtr(at), p, n);
        return at;
    }

    // A header as it is now. The console's push buffer takes a texture's format and address, and a surface's or vertex
    // buffer's address, when they are set; the title points the same header elsewhere before the GPU gets there.
    uint32_t Header(uint32_t header) {
        if (!header || !ring_) return header;
        // vertex buffer, index buffer and palette headers are 12 bytes: reading 20 can run off the end of the heap
        const uint32_t type = kernel::R32(header) & 0x70000;  // 0 vertex, 0x10000 index, 0x30000 palette
        uint8_t now[kHeaderBytes] = {};
        std::memcpy(now, kernel::HostPtr(header), type < 0x20000 || type == 0x30000 ? 12 : kHeaderBytes);
        Recent<HeaderCopy>& r = recent_headers_[(header >> 3) & 63];
        HeaderCopy& c = r.key == header ? *r.value : headers_[header];
        r = {header, &c};
        if (c.made && !std::memcmp(c.bytes, now, kHeaderBytes) && ring_pos_ - c.made < kHeaderRing / 2) return c.at;
        c.at = Scratch(now, kHeaderBytes);
        c.made = ring_pos_;
        std::memcpy(c.bytes, now, kHeaderBytes);
        return c.at;
    }

    // a field of the render thread's State, when it differs from what was sent
    void Delta(const void* field, const void* value, size_t n) {
        uint8_t* sent = reinterpret_cast<uint8_t*>(&sent_) + At(sent_, field);
        if (Same(sent, static_cast<const uint8_t*>(value), n)) return;
        std::memcpy(sent, value, n);
        uint32_t head[2] = {uint32_t(At(sent_, field)), uint32_t(n)};
        size_t at = cur_->bytes.size();
        cur_->bytes.resize(at + 8 + n);
        std::memcpy(cur_->bytes.data() + at, head, 8);
        std::memcpy(cur_->bytes.data() + at + 8, value, n);
    }

    void DeltaRange(const Range& r, const uint8_t* now) {
        for (size_t off = r.off, end = r.off + r.len; off < end; off += 64)
            Delta(reinterpret_cast<const uint8_t*>(&sent_) + off, now + off, std::min<size_t>(64, end - off));
    }

    // simple whole, or only the pieces the title marked when its Direct3D layer marks every write
    void SendSimple(const State& s) {
        static_assert(sizeof(State::simple) == sizeof(g_simple_dirty) * 8 * kSimplePiece * sizeof(uint32_t));
        if (!g_simple_tracked) {
            DeltaRange({At(s, &s.simple), sizeof(s.simple)}, reinterpret_cast<const uint8_t*>(&s));
            return;
        }
        for (size_t w = 0; w < g_simple_dirty.size(); w++) {
            for (uint64_t bits = g_simple_dirty[w]; bits; bits &= bits - 1) {
                size_t first = (w * 64 + size_t(std::countr_zero(bits))) * kSimplePiece;
                Delta(&sent_.simple[first], &s.simple[first], kSimplePiece * sizeof(uint32_t));
            }
            g_simple_dirty[w] = 0;
        }
    }

    // what changed since the last command, in 64 byte pieces
    void SendState(const State& s) {
        const uint8_t* now = reinterpret_cast<const uint8_t*>(&s);
        Cmd c{Op::State};
        size_t first = cur_->bytes.size();
        SendSimple(s);
        for (const Range& r : ranges_) DeltaRange(r, now);
        std::array<uint32_t, 4> textures;
        for (size_t i = 0; i < 4; i++) textures[i] = Header(s.textures[i]);
        Delta(&sent_.textures, &textures, sizeof(textures));
        std::array<uint32_t, 4> palettes;
        for (size_t i = 0; i < 4; i++) palettes[i] = Header(s.palettes[i]);
        Delta(&sent_.palettes, &palettes, sizeof(palettes));
        auto streams = s.streams;
        for (auto& st : streams) st.vb = Header(st.vb);
        Delta(&sent_.streams, &streams, sizeof(streams));
        Surface rt = s.rt, zs = s.zs;
        rt.header = Header(rt.header);
        zs.header = Header(zs.header);
        Delta(&sent_.rt, &rt, sizeof(rt));
        Delta(&sent_.zs, &zs, sizeof(zs));
        if (s.vs.get() != sent_.vs.get()) {
            sent_.vs = s.vs;
            c.vs = int32_t(cur_->vs.size());
            cur_->vs.push_back(s.vs);
        }
        if (s.ps.get() != sent_.ps.get()) {
            sent_.ps = s.ps;
            c.ps = int32_t(cur_->ps.size());
            cur_->ps.push_back(s.ps);
        }
        if (cur_->bytes.size() == first && c.vs < 0 && c.ps < 0) return;
        c.data = uint32_t(first);
        c.size = uint32_t(cur_->bytes.size() - first);
        cur_->cmds.push_back(c);
    }

    // resources by guest header: the batch that last read them
    void Use(uint32_t header) {
        if (!header) return;
        Recent<uint64_t>& r = recent_uses_[(header >> 3) & 63];
        if (r.key != header) r = {header, &last_use_[header]};
        *r.value = cur_->id;
    }
    void Written(const Surface& s) {
        if (s.header) written_.insert(mem::VirtualFromPhysical(s.data));
    }

    uint64_t Submit() {
        uint64_t id = cur_->id;
        {
            std::lock_guard lock(m_);
            queue_.push_back(cur_);
        }
        cv_.notify_one();
        cur_ = NewBatch();
        return id;
    }

    void Wait(uint64_t id, WaitFor kind, const char* why) {
        if (!id || done_.load() >= id) return;
        if (id >= cur_->id) id = Submit();
        auto t = Clock::now();
        {
            std::unique_lock lock(m_);
            done_cv_.wait(lock, [&] {
                return done_.load() >= id || stop_ || !worker_running_ || state::AbortRequested();
            });
            // A load abort stops the render worker without draining queued batches: unwind the waiting guest thread
            // instead of blocking WaitUnwound forever.
            if (done_.load() < id && (stop_ || !worker_running_ || state::AbortRequested())) throw X86LoadAbort{};
        }
        uint64_t ns = Ns(t);
        g_perf_wait_ns += ns;
        g_perf_wait_kind_ns[size_t(kind)] += ns;
        if (why) {
            g_perf_waits++;
            if (diag::Perf()) LOG_FIRST(32, "render thread: the title waited %.2f ms for a %s", ns / 1e6, why);
        }
    }

    void Run() {
        using SetDescription = HRESULT(WINAPI*)(HANDLE, PCWSTR);
        if (auto set = reinterpret_cast<SetDescription>(
                reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "SetThreadDescription"))))
            set(GetCurrentThread(), L"render");
        X86Context ctx{};
        ctx.fcw = 0x27F;
        ctx.mxcsr = 0x1F80;
        bool registered = false;
        try {
            state::HostWorkerBegin(ctx, "render");
            registered = true;
            for (;;) {
                if (state::AbortRequested()) break;
                {
                    std::lock_guard lock(m_);
                    if (stop_) break;
                }
                if (state::FastPending()) {
                    try {
                        state::HostPauseService(ctx, [this] {
                            {
                                std::lock_guard lock(m_);
                                if (stop_ || stopping_) return false;
                            }
                            ServiceControl();
                            return true;
                        });
                    } catch (const X86LoadAbort&) {
                        break;
                    }
                    continue;
                }
                if (ServiceControl()) continue;
                Batch* b = nullptr;
                {
                    std::unique_lock lock(m_);
                    if (control_.empty()) {
                        cv_.wait_for(lock, std::chrono::milliseconds(2),
                                     [&] { return stop_ || !queue_.empty() || !control_.empty(); });
                    }
                    if (stop_) break;
                    if (!control_.empty()) continue;
                    if (!queue_.empty()) {
                        b = queue_.front();
                        queue_.pop_front();
                    }
                }
                if (b) ExecuteBatch(b);
            }
        } catch (const X86LoadAbort&) {
            // load abort: unwind and unregister; RestoreState restarts the worker
        } catch (const std::exception& e) {
            LOGE("render thread failed: %s", e.what());
        } catch (...) {
            LOGE("render thread failed with an unknown exception");
        }
        {
            std::lock_guard lock(m_);
            worker_exiting_ = true;
        }
        if (registered) state::HostWorkerEnd(ctx);
        {
            std::lock_guard lock(m_);
            for (auto& req : control_) {
                std::lock_guard rl(req->mu);
                req->done = true;
                req->result = false;
                req->error = "render worker stopped";
                req->cv.notify_all();
            }
            control_.clear();
            worker_running_ = false;
            worker_exiting_ = false;
            exited_ = true;
        }
        done_cv_.notify_all();
    }

    void Execute(const Batch& b, const Cmd& c) {
        const uint8_t* data = b.bytes.data() + c.data;
        switch (c.op) {
            case Op::State: {
                uint8_t* s = reinterpret_cast<uint8_t*>(&state_);
                for (const uint8_t* p = data; p < data + c.size;) {
                    uint32_t head[2];
                    std::memcpy(head, p, 8);
                    std::memcpy(s + head[0], p + 8, head[1]);
                    p += 8 + head[1];
                }
                if (c.vs >= 0) state_.vs = b.vs[size_t(c.vs)];
                if (c.ps >= 0) state_.ps = b.ps[size_t(c.ps)];
                break;
            }
            case Op::Draw: inner_->Draw(state_, c.a, c.b, c.c, c.d ? data : nullptr); break;
            case Op::Clear: inner_->Clear(state_, c.a, c.size ? data : nullptr, c.b, c.c, c.f, c.d); break;
            case Op::Copy: inner_->Copy(c.s1, c.s2, c.a, c.b, c.c); break;
            case Op::Present: inner_->Present(c.s1); break;
            case Op::Sync: inner_->Sync(c.a, 0); break;
            case Op::RecordLate: inner_->RecordLate(c.a); break;
            case Op::Flush: inner_->Flush(); break;
            case Op::Gamma: inner_->SetGamma(data); break;
            case Op::ClearReport: inner_->ClearReport(); break;
            case Op::GetReport: inner_->GetReport(c.a); break;
        }
    }

    std::unique_ptr<Backend> inner_;
    std::vector<Range> ranges_;

    // the title's thread
    struct HeaderCopy {
        uint32_t at = 0;
        uint64_t made = 0;  // ring_pos_ after it was written
        uint8_t bytes[kHeaderBytes];
    };
    std::unordered_map<uint32_t, HeaderCopy> headers_;
    // the last few lookups, in front of the maps (their elements stay put)
    template <typename T>
    struct Recent {
        uint32_t key = 0;
        T* value = nullptr;
    };
    std::array<Recent<HeaderCopy>, 64> recent_headers_{};
    std::array<Recent<uint64_t>, 64> recent_uses_{};
    uint32_t ring_ = 0;
    uint64_t ring_pos_ = 0;
    Batch* cur_ = nullptr;
    State sent_;  // the state as the render thread will have it
    std::unordered_map<uint32_t, uint64_t> last_use_;
    std::unordered_set<uint32_t> written_;  // surfaces drawn since their last read-back, by data address
    std::unordered_set<uint64_t> logged_;   // perf diagnostic: read-backs named once, by address and kind
    uint64_t next_id_ = 0, last_present_ = 0;
    uint64_t presents_ = 0;

    // the render thread
    State state_;

    std::mutex m_;
    std::condition_variable cv_, done_cv_;
    std::deque<Batch*> queue_;
    std::vector<Batch*> free_;
    std::deque<std::shared_ptr<ControlRequest>> control_;
    std::thread worker_;
    std::atomic<uint64_t> done_{0};
    bool stop_ = false, exited_ = false, worker_running_ = false, worker_exiting_ = false, stopping_ = false;
};

}  // namespace

std::unique_ptr<Backend> CreateThreadedBackend(std::unique_ptr<Backend> inner) { return std::make_unique<Threaded>(std::move(inner)); }

}  // namespace gpu
