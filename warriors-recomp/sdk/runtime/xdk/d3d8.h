#pragma once
#include <mutex>
#include <string>

#include "gpu/state.h"
#include "state/snapshot.h"

namespace mem {
struct GuestMemoryMap;
}

namespace d3d {

gpu::State& State();
std::recursive_mutex& Lock();

// VBlank worker lifecycle for in-process load (M1/M2): the worker parks at pause points and unwinds on load abort;
// the controller resets the stale started flag before restoring and restarts it after the guest clock is restored.
bool VBlankWorkerStarted();
void ResetVBlankWorker();
bool StartVBlankWorker();

// M3 GPU chunk access (renderer state + D3D8 host state is a separate HOST module).
bool GpuBackendAvailable();
bool CaptureGpuState(state::SnapshotWriter& w, std::string* error);
bool ValidateGpuState(state::SnapshotReader& r, const mem::GuestMemoryMap* map, std::string* error);
bool RestoreGpuState(state::SnapshotReader& r, const mem::GuestMemoryMap* map, std::string* error);

}  // namespace d3d
