#pragma once
#include <cstdint>
#include <functional>

namespace audio {

constexpr uint32_t kRate = 48000;

// the platform output pulls interleaved stereo float frames from render
void StartOutput(std::function<void(float* out, uint32_t frames)> render);
// Test/alternate sink: submit receives rendered frames, flush is called on FlushOutputForRestore.
void StartOutputWithSink(std::function<void(float*, uint32_t)> render,
                         std::function<void(const float*, uint32_t)> submit, std::function<void()> flush);

// M3 pause/idle/flush/resume handshake. The output worker is a pause-aware host worker; PauseOutput stops it from
// calling render and waits for any in-flight render to finish; FlushOutputForRestore drops queued output buffers and
// resets the queue depth/slot state on the audio worker thread; ResumeOutput re-registers/resumes it after a load.
bool PauseOutput(uint32_t timeout_ms = 5000);
bool WaitOutputIdle(uint32_t timeout_ms = 5000);
bool FlushOutputForRestore(uint32_t timeout_ms = 5000);
bool ResumeOutput(uint32_t timeout_ms = 5000);
bool OutputStarted();
void StopOutput();

}  // namespace audio
