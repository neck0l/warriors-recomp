// Whole-function hooks for the gameplay-state signals used by automatic mouse capture.
#include "common/pc_context.h"
#include "state/exec.h"
#include "xdk/hle.h"

using namespace kernel;

// World simulation update timestamp. Auto-capture also requires the player camera signal below.
X86_EXTERN_FUNC(__imp__sub_0016D8D0);
X86_FUNC(sub_0016D8D0) {
    state::HostOverrideScope host_override(ctx);
    pcx::NoteWorldUpdate();
    __imp__sub_0016D8D0(ctx, base);
}

// Camera update reads the right stick for a player port (param_2 at [esp+4]).
// Port 0 marks the local player's gameplay camera; menus, cutscenes, and pause stop it.
X86_EXTERN_FUNC(__imp__sub_0003EEC0);
X86_FUNC(sub_0003EEC0) {
    state::HostOverrideScope host_override(ctx);
    const uint32_t port = R32(ctx.esp + 4);
    if (port == 0) pcx::NotePlayCamera();
    __imp__sub_0003EEC0(ctx, base);
}
