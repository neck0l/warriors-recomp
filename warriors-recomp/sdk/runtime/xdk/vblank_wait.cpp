// Replayable D3DDevice_BlockUntilVerticalBlank HLE wait. Kept in its own translation unit so the savestate tests can
// link and exercise the real wait/replay path without the GPU backend.
#include <algorithm>
#include <chrono>
#include <stdexcept>
#include <thread>

#include "app/app.h"
#include "kernel/kernel.h"
#include "state/exec.h"
#include "xdk/hle.h"
#include "xdk/layout.h"
#include "xdk/vblank_wait.h"

using namespace kernel;

namespace d3d {
namespace {

constexpr uint32_t kDevice = SYM(D3D_Device);
constexpr bool kVBlank = XDK_CDevice_VBlankCount != xdk::kUnknown && XDK_CDevice_VBlankEvent != xdk::kUnknown &&
                         XDK_CDevice_VBlankCallback != xdk::kUnknown;

void ReplayBlockUntilVerticalBlank(X86Context& ctx, uint8_t* base, int64_t remaining_ns) {
    (void)base;
    uint32_t r = BlockUntilVerticalBlankWait(ctx, remaining_ns, false);
    kernel::Return(ctx, r, 0);
}

const bool kHostWaitRegistered =
    state::RegisterHostWaitHandler(state::kHostWaitD3DBlockUntilVBlank, ReplayBlockUntilVerticalBlank);

}  // namespace

uint32_t BlockUntilVerticalBlankWait(X86Context& ctx, int64_t timeout_ns, bool note) {
    if (note) app::NoteBlockUntilVBlank();
    timeout_ns = state::NormalizeHostWaitTimeout(timeout_ns);
    if (timeout_ns == 0) return 0;
    state::HostWaitScope wait(ctx, state::kHostWaitD3DBlockUntilVBlank, timeout_ns);
    if (kVBlank) {
        ObjectRef event = FromPointer(kDevice + XDK_CDevice_VBlankEvent);
        // relative timeout in 100 ns units, rounded up without overflowing
        int64_t ticks = timeout_ns / 100 + (timeout_ns % 100 != 0 ? 1 : 0);
        if (ticks < 1) ticks = 1;
        Wait({event}, false, -ticks, false);
    } else {
        auto deadline = std::chrono::steady_clock::now() + std::chrono::nanoseconds(timeout_ns);
        state::RestoreResumeBlocked(ctx);
        while (std::chrono::steady_clock::now() < deadline) {
            if (state::FastPending()) state::KernelWaitPauseCheck(&ctx);
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }
    return 0;
}

}  // namespace d3d
