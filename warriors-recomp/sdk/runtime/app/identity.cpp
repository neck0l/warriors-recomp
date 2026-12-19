#include "app/identity.h"

#include "image_symbols.h"
#include "state/exec.h"

extern const char kImageSha1[];  // the xbe recompiled into this executable, written by CMake

namespace app {

state::Identity SnapshotIdentity() {
    state::Identity id;
    id.xbe_sha1 = kImageSha1;
    id.xbe_name = IMAGE_XBE;
    id.title_id = 0;
    return id;
}

state::AbiFingerprint SnapshotAbiFingerprint() { return state::CurrentAbiFingerprint(); }

}  // namespace app
