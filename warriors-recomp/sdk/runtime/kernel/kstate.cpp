// M2 kernel chunk orchestration: links, object table + handles + timers/DPCs, thread registry and the kernel-data
// allocation cursor. Each part is length-prefixed so its validator sees a self-contained sub-reader. Restore is
// two-phase: PrepareKernelRestorePlan parses and prepares temp objects (opening restored files) without touching live
// state; CommitKernelRestorePlan swaps live state with no remaining fallible operations; Rollback drops temp objects.
#include <string>
#include <unordered_set>
#include <vector>

#include "kernel/kernel.h"
#include "state/exec.h"

namespace kernel {

namespace {
constexpr uint32_t kKernelStateFormat = 2;

struct KernelPending {
    bool prepared = false;
    uint32_t cursor = 0;
};
KernelPending g_kernel_pending;
bool g_kernel_links_committed = false;

bool KFail(std::string* error, const std::string& msg) {
    if (error) *error = msg;
    return false;
}

template <class F>
void WritePart(state::SnapshotWriter& w, F&& write) {
    state::SnapshotWriter tw(0, {});
    tw.BeginChunk(state::SnapshotChunkId('K', 'P', 'R', 'T'));
    write(tw);
    tw.EndChunk();
    state::Snapshot tmp = tw.Finish(state::Identity{}, state::AbiFingerprint{}, 1);
    const auto& data = tmp.chunks.front().data;
    w.U32(uint32_t(data.size()));
    if (!data.empty()) w.Raw(data.data(), data.size());
}

bool ReadPart(state::SnapshotReader& r, state::SnapshotReader& sub, std::string* error) {
    uint32_t len = r.U32();
    if (len > r.Remaining()) return KFail(error, "kernel state: part length exceeds chunk");
    sub = r.Sub(len);
    return true;
}
}  // namespace

bool SaveKernelState(state::SnapshotWriter& w, std::string* error) {
    try {
        w.U32(kKernelStateFormat);
        WritePart(w, [](state::SnapshotWriter& p) { SaveLinkState(p); });
        WritePart(w, [](state::SnapshotWriter& p) { SaveObjectState(p); });
        WritePart(w, [](state::SnapshotWriter& p) { SaveThreadRegistry(p); });
        w.U32(KernelDataNext());
        return true;
    } catch (const std::exception& e) {
        return KFail(error, std::string("kernel state: ") + e.what());
    }
}

bool ValidateKernelState(state::SnapshotReader& r, const std::vector<state::SavedGuestState>& guests, std::string* error,
                         const mem::GuestMemoryMap* map) {
    try {
        state::SnapshotReader cur = r;
        uint32_t format = cur.U32();
        if (format != kKernelStateFormat) return KFail(error, "kernel state: unsupported format");
        state::SnapshotReader sub;
        if (!ReadPart(cur, sub, error) || !ValidateLinkState(sub, error)) return false;
        if (!ReadPart(cur, sub, error)) return false;
        std::vector<uint32_t> thread_object_ids, host_worker_ids;
        if (!ValidateObjectState(sub, error, &thread_object_ids, map, &host_worker_ids)) return false;
        if (!ReadPart(cur, sub, error)) return false;
        std::vector<uint32_t> active_ids, start_ids;
        if (!ValidateThreadRegistry(sub, thread_object_ids, error, &active_ids, &start_ids, &host_worker_ids)) return false;
        std::unordered_set<uint32_t> host_workers(host_worker_ids.begin(), host_worker_ids.end());
        uint32_t cursor = cur.U32();
        if (cursor < mem::kKernelDataBase || cursor > mem::kKernelDataBase + mem::kKernelDataSize || (cursor & 15))
            return KFail(error, "kernel state: kernel data cursor out of range");
        if (!cur.AtEnd()) return KFail(error, "kernel state: trailing bytes");
        std::unordered_set<uint32_t> active(active_ids.begin(), active_ids.end());
        std::unordered_set<uint32_t> starts(start_ids.begin(), start_ids.end());
        std::unordered_set<uint32_t> guest_ids;
        for (const auto& g : guests) {
            if (!active.count(g.thread_id))
                return KFail(error, "kernel state: saved guest state references an inactive thread " +
                                        std::to_string(g.thread_id));
            if (!guest_ids.insert(g.thread_id).second)
                return KFail(error, "kernel state: duplicate saved guest thread id");
            if (host_workers.count(g.thread_id))
                return KFail(error, "kernel state: host worker Thread " + std::to_string(g.thread_id) +
                                        " cannot have saved guest state");
            bool prestart = g.kind == uint32_t(state::SavedGuestKind::Prestart);
            if (prestart && !starts.count(g.thread_id))
                return KFail(error, "kernel state: prestart thread " + std::to_string(g.thread_id) +
                                        " has no start info");
            if (!prestart && starts.count(g.thread_id))
                return KFail(error, "kernel state: non-prestart thread " + std::to_string(g.thread_id) +
                                        " still has start info");
        }
        for (uint32_t id : active_ids)
            if (!guest_ids.count(id))
                return KFail(error, "kernel state: active thread " + std::to_string(id) + " has no saved guest state");
        return true;
    } catch (const state::SnapshotError& e) {
        return KFail(error, std::string("kernel state: ") + e.what());
    }
}

bool PrepareKernelLinks(state::SnapshotReader& r, std::string* error) {
    RollbackKernelRestorePlan();
    try {
        state::SnapshotReader cur = r;
        uint32_t format = cur.U32();
        if (format != kKernelStateFormat) return KFail(error, "kernel state: unsupported format");
        state::SnapshotReader sub;
        if (!ReadPart(cur, sub, error) || !PrepareLinkState(sub, error)) return false;
        CommitLinkState();
        g_kernel_links_committed = true;
        return true;
    } catch (const state::SnapshotError& e) {
        RollbackKernelRestorePlan();
        return KFail(error, std::string("kernel state: ") + e.what());
    }
}

bool PrepareKernelRestorePlan(state::SnapshotReader& r, const std::vector<state::SavedGuestState>& guests,
                              const mem::GuestMemoryMap* map, std::string* error) {
    if (g_kernel_pending.prepared) RollbackKernelRestorePlan();
    {
        state::SnapshotReader check = r;
        if (!ValidateKernelState(check, guests, error, map)) return false;
    }
    try {
        (void)r.U32();  // format
        state::SnapshotReader sub;
        if (!ReadPart(r, sub, error)) {
            RollbackKernelRestorePlan();
            return false;
        }
        if (!g_kernel_links_committed) {
            if (!PrepareLinkState(sub, error)) {
                RollbackKernelRestorePlan();
                return false;
            }
            // Links must be active before File::PrepareCommit resolves canonical Xbox paths; RollbackLinkState
            // restores the previous link table if any later preparation step fails.
            CommitLinkState();
            g_kernel_links_committed = true;
        }
        if (!ReadPart(r, sub, error) || !PrepareObjectState(sub, map, error)) {
            RollbackKernelRestorePlan();
            return false;
        }
        if (!ReadPart(r, sub, error) || !PrepareThreadRegistry(sub, error)) {
            RollbackKernelRestorePlan();
            return false;
        }
        uint32_t cursor = r.U32();
        if (!r.AtEnd()) {
            RollbackKernelRestorePlan();
            return KFail(error, "kernel state: trailing bytes");
        }
        g_kernel_pending.cursor = cursor;
        g_kernel_pending.prepared = true;
        return true;
    } catch (const state::SnapshotError& e) {
        RollbackKernelRestorePlan();
        return KFail(error, std::string("kernel state: ") + e.what());
    }
}

void CommitKernelRestorePlan() {
    if (!g_kernel_pending.prepared) return;
    uint32_t cursor = g_kernel_pending.cursor;
    g_kernel_pending = KernelPending{};
    g_kernel_links_committed = false;
    FinalizeLinkState();
    PrepareThreadsForRestore();
    CommitObjectState();
    CommitThreadRegistry();
    SetKernelDataNext(cursor);
}

void RollbackKernelRestorePlan() {
    RollbackThreadRegistry();
    RollbackObjectState();
    RollbackLinkState();
    g_kernel_links_committed = false;
    g_kernel_pending = KernelPending{};
}

bool RestoreKernelState(state::SnapshotReader& r, const std::vector<state::SavedGuestState>& guests, std::string* error,
                        const mem::GuestMemoryMap* map) {
    if (!PrepareKernelRestorePlan(r, guests, map, error)) return false;
    CommitKernelRestorePlan();
    return true;
}

void PrepareKernelRestore() {
    PrepareThreadsForRestore();
    PrepareObjectsForRestore();
    ResetTimerDpcWorkers();
    ResetKernelTickWorker();
}

bool StartRestoredGuestThreads(const std::vector<state::SavedGuestState>& guests, std::string* error) {
    return StartRestoredThreads(guests, error);
}

}  // namespace kernel
