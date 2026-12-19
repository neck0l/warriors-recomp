// mixer output through XAudio2 with M3 pause/idle/flush/resume handshake
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <xaudio2.h>

#include <chrono>
#include <condition_variable>
#include <cstring>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#include "audio/audio.h"
#include "core/log.h"
#include "state/exec.h"

namespace audio {

namespace {

struct OutputSink {
    virtual ~OutputSink() = default;
    virtual bool Available() const = 0;
    virtual uint32_t Queued() = 0;
    virtual void Submit(const float* frames, uint32_t count) = 0;
    virtual void Flush() = 0;
};

struct XAudio2Sink final : OutputSink {
    IXAudio2* xa = nullptr;
    IXAudio2MasteringVoice* master = nullptr;
    IXAudio2SourceVoice* voice = nullptr;
    bool available = false;
    bool com_initialized = false;

    XAudio2Sink() {
        HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        com_initialized = SUCCEEDED(hr);
        WAVEFORMATEX wf{};
        wf.wFormatTag = WAVE_FORMAT_IEEE_FLOAT;
        wf.nChannels = 2;
        wf.nSamplesPerSec = kRate;
        wf.wBitsPerSample = 32;
        wf.nBlockAlign = 8;
        wf.nAvgBytesPerSec = kRate * 8;
        hr = XAudio2Create(&xa, 0, XAUDIO2_DEFAULT_PROCESSOR);
        if (SUCCEEDED(hr)) hr = xa->CreateMasteringVoice(&master);
        if (SUCCEEDED(hr)) hr = xa->CreateSourceVoice(&voice, &wf);
        if (FAILED(hr)) {
            LOGE("audio: XAudio2 unavailable (%08X), no sound", unsigned(hr));
            return;
        }
        voice->Start(0);
        available = true;
    }
    ~XAudio2Sink() override {
        if (voice) {
            voice->Stop(0);
            voice->FlushSourceBuffers();
            voice->DestroyVoice();
            voice = nullptr;
        }
        if (master) {
            master->DestroyVoice();
            master = nullptr;
        }
        if (xa) {
            xa->Release();
            xa = nullptr;
        }
        if (com_initialized) CoUninitialize();
    }
    bool Available() const override { return available; }
    uint32_t Queued() override {
        if (!voice) return 0;
        XAUDIO2_VOICE_STATE st{};
        voice->GetState(&st, XAUDIO2_VOICE_NOSAMPLESPLAYED);
        return st.BuffersQueued;
    }
    void Submit(const float* frames, uint32_t count) override {
        if (!voice) return;
        XAUDIO2_BUFFER xb{};
        xb.AudioBytes = count * 8;
        xb.pAudioData = reinterpret_cast<const BYTE*>(frames);
        voice->SubmitSourceBuffer(&xb);
    }
    void Flush() override {
        if (!voice) return;
        voice->Stop(0);
        voice->FlushSourceBuffers();
        voice->Start(0);
    }
};

struct TestSink final : OutputSink {
    std::function<void(const float*, uint32_t)> submit;
    std::function<void()> flush;
    bool Available() const override { return true; }
    uint32_t Queued() override { return 0; }
    void Submit(const float* frames, uint32_t count) override {
        if (submit) submit(frames, count);
    }
    void Flush() override {
        if (flush) flush();
    }
};

struct OutputState {
    std::mutex mu;
    std::condition_variable cv;
    std::function<void(float*, uint32_t)> render;
    std::function<std::unique_ptr<OutputSink>()> make_sink;
    std::thread thread;
    bool started = false;
    bool stop = false;
    bool paused = false;
    bool idle = true;
    bool suspended = false;
    bool worker_registered = false;
    bool flush_requested = false;
    bool flush_done = false;
    bool resume_requested = false;
};

OutputState& S() {
    static OutputState* s = new OutputState();
    return *s;
}

void WorkerLoop(OutputState* st) {
    X86Context ctx{};
    ctx.fcw = 0x27F;
    ctx.mxcsr = 0x1F80;
    bool registered = false;
    try {
        state::HostWorkerBegin(ctx, "audio");
        registered = true;
        {
            std::lock_guard lk(st->mu);
            st->worker_registered = true;
        }
        st->cv.notify_all();
    } catch (...) {
    }
    std::unique_ptr<OutputSink> sink;
    try {
        if (st->make_sink) sink = st->make_sink();
    } catch (const std::exception& e) {
        LOGE("audio: output sink failed: %s", e.what());
    } catch (...) {
        LOGE("audio: output sink failed");
    }
    constexpr uint32_t kFrames = kRate / 100;
    constexpr uint32_t kMinQueued = 3;
    constexpr uint32_t kMaxQueued = 10;
    constexpr uint32_t kSlots = kMaxQueued + 1;
    std::vector<float> bufs(kSlots * kFrames * 2);
    uint32_t n = 0, depth = kMinQueued;

    auto service_flush = [&] {
        bool do_flush = false;
        {
            std::lock_guard lk(st->mu);
            if (st->flush_requested) {
                st->flush_requested = false;
                do_flush = true;
            }
        }
        if (!do_flush) return;
        if (sink) sink->Flush();
        n = 0;
        depth = kMinQueued;
        {
            std::lock_guard lk(st->mu);
            st->flush_done = true;
        }
        st->cv.notify_all();
    };

    auto suspend_after_abort = [&]() -> bool {
        // Publish the suspended state before HostWorkerEnd: WaitUnwound returns as soon as HostWorkerEnd removes the
        // participant, and a ResumeOutput immediately after WaitUnwound must see suspended/not-registered and latch
        // resume_requested instead of observing the old registered state and returning while the worker parks.
        {
            std::lock_guard lk(st->mu);
            st->suspended = true;
            st->resume_requested = false;
            st->worker_registered = false;
            st->idle = true;
            st->cv.notify_all();
        }
        if (registered) {
            state::HostWorkerEnd(ctx);
            registered = false;
        }
        std::unique_lock lk(st->mu);
        for (;;) {
            st->cv.wait(lk, [&] { return st->stop || st->resume_requested || st->flush_requested; });
            if (st->stop) return false;
            if (st->flush_requested) {
                lk.unlock();
                service_flush();
                lk.lock();
                continue;
            }
            if (st->resume_requested) {
                st->resume_requested = false;
                st->suspended = false;
                lk.unlock();
                // Restore: drop whatever was queued before the load and reset the queue depth/slot ring.
                if (sink) sink->Flush();
                n = 0;
                depth = kMinQueued;
                try {
                    state::HostWorkerBegin(ctx, "audio");
                    registered = true;
                } catch (...) {
                }
                {
                    std::lock_guard lk2(st->mu);
                    st->worker_registered = registered;
                }
                st->cv.notify_all();
                return true;
            }
        }
    };

    auto wait_active = [&]() -> bool {
        for (;;) {
            service_flush();
            {
                std::unique_lock lk(st->mu);
                if (st->stop) return false;
                // Abort must win over both the pause barrier and the explicit PauseOutput state: otherwise a worker
                // parked in the paused wait never unregisters and WaitUnwound times out.
                if (state::AbortRequested()) {
                    st->idle = true;
                    st->cv.notify_all();
                    lk.unlock();
                    if (!suspend_after_abort()) return false;
                    continue;
                }
                if (state::PauseRequested()) {
                    st->idle = true;
                    st->cv.notify_all();
                    lk.unlock();
                    try {
                        state::HostPauseService(ctx, [&] {
                            service_flush();
                            std::lock_guard lk2(st->mu);
                            return !st->stop;
                        });
                    } catch (const X86LoadAbort&) {
                        if (!suspend_after_abort()) return false;
                    }
                    continue;
                }
                if (st->paused) {
                    st->idle = true;
                    st->cv.notify_all();
                    // Bounded wait: RequestAbort does not know about this CV, so re-check abort/pause periodically.
                    st->cv.wait_for(lk, std::chrono::milliseconds(5), [&] {
                        return st->stop || !st->paused || st->flush_requested || state::AbortRequested() ||
                               state::PauseRequested();
                    });
                    continue;
                }
                if (st->flush_requested) {
                    lk.unlock();
                    service_flush();
                    continue;
                }
                st->idle = false;
                return true;
            }
        }
    };

    for (;;) {
        if (!wait_active()) break;
        service_flush();
        if (!sink || !sink->Available()) {
            std::unique_lock lk(st->mu);
            st->idle = true;
            st->cv.notify_all();
            st->cv.wait_for(lk, std::chrono::milliseconds(10),
                        [&] { return st->stop || st->paused || st->flush_requested || state::FastPending(); });
            continue;
        }
        uint32_t queued = sink->Queued();
        if (n && !queued && depth < kMaxQueued) {
            depth++;
            LOGI("audio: output starved, queueing %u ms", depth * 10);
        }
        if (queued >= depth) {
            std::unique_lock lk(st->mu);
            st->cv.wait_for(lk, std::chrono::milliseconds(2),
                            [&] { return st->stop || st->paused || st->flush_requested || state::FastPending(); });
            continue;
        }
        {
            std::lock_guard lk(st->mu);
            if (st->stop || st->paused || st->flush_requested || state::AbortRequested() || state::PauseRequested())
                continue;
            st->idle = false;
        }
        float* b = &bufs[(n % kSlots) * kFrames * 2];
        st->render(b, kFrames);
        sink->Submit(b, kFrames);
        n++;
        if (sink->Queued() == 0) {
            std::unique_lock lk(st->mu);
            st->cv.wait_for(lk, std::chrono::milliseconds(2),
                            [&] { return st->stop || st->paused || st->flush_requested || state::FastPending(); });
        }
    }
    if (registered) state::HostWorkerEnd(ctx);
    {
        std::lock_guard lk(st->mu);
        st->worker_registered = false;
        st->idle = true;
    }
    st->cv.notify_all();
}

bool StartCommon(std::function<void(float*, uint32_t)> render,
                 std::function<std::unique_ptr<OutputSink>()> make_sink) {
    OutputState& st = S();
    std::lock_guard lk(st.mu);
    if (st.started) return true;
    st.render = std::move(render);
    st.make_sink = std::move(make_sink);
    st.stop = false;
    st.paused = false;
    st.idle = true;
    st.suspended = false;
    st.worker_registered = false;
    st.flush_requested = false;
    st.flush_done = false;
    st.resume_requested = false;
    st.started = true;
    try {
        st.thread = std::thread([&st] { WorkerLoop(&st); });
    } catch (const std::exception& e) {
        LOGE("audio: output thread could not be started: %s", e.what());
        st.started = false;
        return false;
    }
    return true;
}

struct AudioCleanup {
    ~AudioCleanup() { StopOutput(); }
};
AudioCleanup g_cleanup;

}  // namespace

void StartOutput(std::function<void(float*, uint32_t)> render) {
    StartCommon(std::move(render), [] { return std::unique_ptr<OutputSink>(new XAudio2Sink()); });
}

void StartOutputWithSink(std::function<void(float*, uint32_t)> render,
                         std::function<void(const float*, uint32_t)> submit, std::function<void()> flush) {
    StartCommon(std::move(render), [submit = std::move(submit), flush = std::move(flush)] {
        auto s = std::make_unique<TestSink>();
        s->submit = submit;
        s->flush = flush;
        return std::unique_ptr<OutputSink>(std::move(s));
    });
}

bool OutputStarted() {
    OutputState& st = S();
    std::lock_guard lk(st.mu);
    return st.started;
}

bool PauseOutput(uint32_t timeout_ms) {
    OutputState& st = S();
    std::unique_lock lk(st.mu);
    if (!st.started) return true;
    st.paused = true;
    st.cv.notify_all();
    return st.cv.wait_for(lk, std::chrono::milliseconds(timeout_ms),
                          [&] { return st.idle || st.suspended || !st.started; });
}

bool WaitOutputIdle(uint32_t timeout_ms) {
    OutputState& st = S();
    std::unique_lock lk(st.mu);
    if (!st.started) return true;
    return st.cv.wait_for(lk, std::chrono::milliseconds(timeout_ms),
                          [&] { return st.idle || st.suspended || !st.started; });
}

bool FlushOutputForRestore(uint32_t timeout_ms) {
    OutputState& st = S();
    std::unique_lock lk(st.mu);
    if (!st.started) return true;
    st.flush_done = false;
    st.flush_requested = true;
    st.cv.notify_all();
    return st.cv.wait_for(lk, std::chrono::milliseconds(timeout_ms),
                          [&] { return st.flush_done || !st.started; }) &&
           st.flush_done;
}

bool ResumeOutput(uint32_t timeout_ms) {
    OutputState& st = S();
    std::unique_lock lk(st.mu);
    if (!st.started) return true;
    st.paused = false;
    // Sticky resume: a suspended or not-yet-registered worker must observe the request even if ResumeOutput races
    // with the abort transition.
    if (st.suspended || !st.worker_registered) st.resume_requested = true;
    st.cv.notify_all();
    if (!st.suspended && st.worker_registered) return true;
    return st.cv.wait_for(lk, std::chrono::milliseconds(timeout_ms),
                          [&] { return !st.suspended && st.worker_registered; });
}

void StopOutput() {
    OutputState& st = S();
    std::thread th;
    {
        std::lock_guard lk(st.mu);
        if (!st.started) return;
        st.stop = true;
        st.paused = false;
        st.resume_requested = true;
        st.cv.notify_all();
        th = std::move(st.thread);
    }
    if (th.joinable()) th.join();
    std::lock_guard lk(st.mu);
    st.started = false;
    st.worker_registered = false;
    st.suspended = false;
    st.idle = true;
}

}  // namespace audio
