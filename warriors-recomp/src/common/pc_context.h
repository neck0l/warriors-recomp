#pragma once
#include <cstdint>

// Shared signals between the recompiled-game hooks and the host input/prompt layer.
namespace pcx {

// Live HUD action labels (Get Weapon / Swap Weapons / Steal / $20 For Flash, all languages).
void NoteActionPrompt();
bool EActionContextActive();

// 3D gameplay activity: the world update and the local player's camera stick update.
void NoteWorldUpdate();
void NotePlayCamera();
bool In3DGameplay();

// M2 load: clear transient timestamps/action windows so a restored snapshot does not inherit host wall-clock windows.
void ResetTransient();

}  // namespace pcx
