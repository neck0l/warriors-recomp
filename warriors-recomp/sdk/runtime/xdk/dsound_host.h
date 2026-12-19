#pragma once

#include <cstdint>
#include <string>

#include "state/snapshot.h"

namespace mem {
struct GuestMemoryMap;
}

namespace xdk {

// Stop every buffer and flush every stream. Used when a Bink movie ends/skips so its
// DirectSound stream cannot keep mixing under the next scene.
void DirectSoundSilenceAll();

// After XACT SoundBank/SoundSource Stop: soft-fade looping feeders that ride a placed
// (3D / VoiceData) mix-in. Leaves 2D beds alone so music is not chopped and restarted.
void DirectSoundWindDownPlacedLoops();

// F8 / diag: log Play/Stop/Pause + mixer snapshots (incl. all looping buffers) for `ms`.
void DirectSoundArmAudioWatch(uint32_t ms);

// XACT routes every 3D SFX through DSBCAPS_MIXIN submixes + Set3DVoiceData.
// Stubs that ignore these leave music (2D) working and all effect cues silent.
void DirectSoundSetOutputBuffer(uint32_t voice, uint32_t mixin);
void DirectSoundSet3DVoiceData(uint32_t voice, uint32_t data);
void DirectSoundUse3DVoiceData(uint32_t voice, bool use);
void DirectSoundGetVoiceProperties(uint32_t voice, uint32_t props);
void DirectSoundSetPitch(uint32_t voice, int32_t pitch);

// M1/M2 worker lifecycle (M3 restarts audio output state): reset the pump's stale started flag after load abort and
// optionally restart the callback pump without touching the audio output thread.
void DirectSoundResetPumpForRestore();
bool DirectSoundRestartPumpAfterLoad();

// M3 AUDIO chunk: DirectSound voices/globals/pending callbacks + DSP effects/reverb/X memory.
bool SaveAudioState(state::SnapshotWriter& w, std::string* error);
bool ValidateAudioState(state::SnapshotReader& r, const mem::GuestMemoryMap* map, std::string* error);
bool RestoreAudioState(state::SnapshotReader& r, const mem::GuestMemoryMap* map, std::string* error);

}  // namespace xdk
