#pragma once
#include <mutex>

#include "gpu/state.h"

namespace d3d {

gpu::State& State();
std::recursive_mutex& Lock();

// VBlank worker lifecycle for in-process load (M1/M2): the worker parks at pause points and unwinds on load abort;
// the controller resets the stale started flag before restoring and restarts it after the guest clock is restored.
bool VBlankWorkerStarted();
void ResetVBlankWorker();
bool StartVBlankWorker();

}  // namespace d3d
