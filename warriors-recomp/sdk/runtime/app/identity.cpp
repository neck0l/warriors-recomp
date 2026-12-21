#include "app/identity.h"

#include "app/app.h"
#include "image_symbols.h"
#include "state/exec.h"

extern const char kImageSha1[];  // build-time image hash (CMake), only the identity when no region table is linked

namespace app {

state::Identity SnapshotIdentity() {
    state::Identity id;
    // the SHA-1 of the dump FindGame loaded: EUR and USA differ only in their header, so the hash is what keeps a
    // quick save from one region (or an unknown release) from loading under another
    id.xbe_sha1 = ActiveXbeSha1();
    if (id.xbe_sha1.empty()) id.xbe_sha1 = kImageSha1;  // partial harness without the game's region table
    id.xbe_name = IMAGE_XBE;
    id.title_id = 0;  // kept 0: EUR snapshots written before region support carry 0, and the hash pins the dump
    return id;
}

state::AbiFingerprint SnapshotAbiFingerprint() { return state::CurrentAbiFingerprint(); }

}  // namespace app
