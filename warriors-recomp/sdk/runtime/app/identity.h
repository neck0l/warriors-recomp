#pragma once
#include "state/snapshot.h"

namespace app {
// XBE identity of the dump FindGame loaded (its actual SHA-1, image file name from image_symbols.h): EUR and USA
// dumps differ in hash, so snapshots do not cross regions.
state::Identity SnapshotIdentity();
// Generated-code DLL compatibility fingerprint (X86Context layout, resume/function/continuation counts, build stamp).
state::AbiFingerprint SnapshotAbiFingerprint();
}  // namespace app
