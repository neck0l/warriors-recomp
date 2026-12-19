#pragma once
#include <cstdint>

#include "cpu/x86_context.h"

namespace d3d {

// Replayable HLE wait used by D3DDevice_BlockUntilVerticalBlank. timeout_ns is a finite non-negative duration in
// nanoseconds (negative values are rejected; values above kMaxHostWaitNs are clamped). The wait is recorded as an
// explicit HostWait descriptor so a snapshot taken while a thread rests here can resume after load.
uint32_t BlockUntilVerticalBlankWait(X86Context& ctx, int64_t timeout_ns, bool note);

}  // namespace d3d
