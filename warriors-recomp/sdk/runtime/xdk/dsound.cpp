// DirectSound (XDK 4831 and 5849) on a host software mixer. Buffers and streams are read from guest memory as they play.
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <functional>
#include <map>
#include <optional>
#include <vector>

#include "app/app.h"
#include "audio/audio.h"
#include "state/exec.h"
#include "state/gamestate.h"
#include "xbe/xbe.h"
#include "xdk/hle.h"
#include "xdk/dsp_image.h"
#include "xdk/layout.h"

using namespace kernel;

namespace kernel {
extern const xbe::Image* g_image;
}
namespace dispatch {
X86Func* Find(uint32_t guest);
}

// configs written before the SDK knew the name
#ifndef SYM_IDirectSound_SynchPlayback
#define SYM_IDirectSound_SynchPlayback FFFFFF00
#define HAS_IDirectSound_SynchPlayback 0
#endif
#ifndef SYM_IDirectSound_DownloadEffectsImage
#define SYM_IDirectSound_DownloadEffectsImage FFFFFF01
#define HAS_IDirectSound_DownloadEffectsImage 0
#endif
#ifndef SYM_IDirectSound_GetEffectData
#define SYM_IDirectSound_GetEffectData FFFFFF02
#define HAS_IDirectSound_GetEffectData 0
#endif
#ifndef SYM_IDirectSound_CommitEffectData
#define SYM_IDirectSound_CommitEffectData FFFFFF03
#define HAS_IDirectSound_CommitEffectData 0
#endif
#ifndef SYM_IDirectSound_GetOutputLevels
#define SYM_IDirectSound_GetOutputLevels FFFFFF04
#define HAS_IDirectSound_GetOutputLevels 0
#endif
#ifndef SYM_IDirectSoundBuffer_SetPlayRegion
#define SYM_IDirectSoundBuffer_SetPlayRegion FFFFFF05
#define HAS_IDirectSoundBuffer_SetPlayRegion 0
#endif
#ifndef SYM_IDirectSoundBuffer_SetAllParameters
#define SYM_IDirectSoundBuffer_SetAllParameters FFFFFF06
#define HAS_IDirectSoundBuffer_SetAllParameters 0
#endif
#ifndef SYM_IDirectSoundBuffer_SetFormat
#define SYM_IDirectSoundBuffer_SetFormat FFFFFF07
#define HAS_IDirectSoundBuffer_SetFormat 0
#endif
#ifndef SYM_IDirectSoundBuffer_SetOutputBuffer
#define SYM_IDirectSoundBuffer_SetOutputBuffer FFFFFF08
#define HAS_IDirectSoundBuffer_SetOutputBuffer 0
#endif
#ifndef SYM_IDirectSoundBuffer_SetRolloffCurve
#define SYM_IDirectSoundBuffer_SetRolloffCurve FFFFFF09
#define HAS_IDirectSoundBuffer_SetRolloffCurve 0
#endif
#ifndef SYM_IDirectSoundBuffer_StopEx
#define SYM_IDirectSoundBuffer_StopEx FFFFFF0A
#define HAS_IDirectSoundBuffer_StopEx 0
#endif
#ifndef SYM_DirectSoundUseLightHRTF
#define SYM_DirectSoundUseLightHRTF FFFFFF0B
#define HAS_DirectSoundUseLightHRTF 0
#endif
#ifndef SYM_IDirectSoundStream_SetEG
#define SYM_IDirectSoundStream_SetEG FFFFFF0C
#define HAS_IDirectSoundStream_SetEG 0
#endif
#ifndef SYM_IDirectSoundBuffer_Pause
#define SYM_IDirectSoundBuffer_Pause FFFFFF0D
#define HAS_IDirectSoundBuffer_Pause 0
#endif
#ifndef SYM_IDirectSoundBuffer_SetEG
#define SYM_IDirectSoundBuffer_SetEG FFFFFF0E
#define HAS_IDirectSoundBuffer_SetEG 0
#endif

namespace {

constexpr uint32_t kStreamVtable = SYM(DSound_StreamVtable);  // CDirectSoundStream XMediaObject vtable
constexpr uint32_t kStreamVtable2 = SYM(DSound_StreamVtable2);
constexpr uint32_t kPacketPending = 0x8000000A, kFlushed = 0x80004004;  // E_PENDING, E_ABORT
struct Packet {
    uint32_t data, size, completed_ptr, status_ptr, context;
    uint32_t used = 0;
};

// DSMIXBIN numbers the host mixes by name
enum MixBin : uint32_t {
    kFrontLeft,
    kFrontRight,
    kCentre,
    kSub,
    kBackLeft,
    kBackRight,
    kCrosstalkFrontLeft,
    kCrosstalkFrontRight,
    kCrosstalkBackLeft,
    kCrosstalkBackRight,
    kI3dl2,
    kFirstSend = kI3dl2,  // effect sends from here up
};
// Voice with an output buffer plays into the mix-in through the multipass bin.
constexpr uint32_t kMultipass = 31;
constexpr uint32_t kBins = dsp::kBins;
constexpr uint32_t kInvalidCall = 0x88780032u;  // DSERR_INVALIDCALL
constexpr uint32_t kMaxChannels = 8;
constexpr uint16_t kFormatPcm = 1;              // WAVE_FORMAT_PCM
constexpr uint16_t kFormatXboxAdpcm = 0x69;     // WAVE_FORMAT_XBOX_ADPCM
constexpr uint32_t kAdpcmBlockBytes = 36;       // per channel, 64 frames
constexpr uint32_t kMaxRate = 384000;
// rows of a voice's mix: its channels, then a mono 3D voice's two ears
constexpr uint32_t kLeftEar = kMaxChannels;
constexpr uint32_t kRightEar = kMaxChannels + 1;
constexpr uint32_t kRows = kMaxChannels + 2;
constexpr uint32_t kEarLength = 64;  // past the longest interaural delay, 31 samples
constexpr uint32_t kMixIn = 0x2000;  // DSBCAPS_MIXIN
// XACT DS3DVOICE data fields (offsets into the dword array after the flags word)
enum VoiceDataField : uint32_t {
    kVdDistance = 1,
    kVdCone = 2,
    kVdFront = 3,
    kVdRear = 4,
    kVdFrontOnly = 5,
    kVdCentre = 6,
    kVdAll = 7,
    kVdI3dl2 = 8,
    kVdDoppler = 9,
    kVdAzimuth = 10,
    kVdElevation = 11,
    kVdFilter = 12,
    kVdCount = 14,
};
constexpr uint32_t kDirectionFlag = 0x40;

// gain of each row on each mix bin
struct Gains {
    float bin[kRows][kBins];
};

struct Voice {
    uint32_t obj = 0;
    bool stream = false;
    int refs = 1;
    uint32_t caps = 0;  // DSBCAPS
    // format
    uint16_t tag = 1, channels = 1, bits = 16, align = 2;
    uint32_t rate = 48000;
    // buffer
    // play region in bytes from data, loop region in bytes from the play region
    uint32_t data = 0, bytes = 0, loop_start = 0, loop_len = 0, play_start = 0, play_len = 0;
    uint32_t owned = 0;  // memory the library made for the buffer
    bool playing = false, looping = false, paused = false;
    bool sync = false;  // held until IDirectSound_SynchPlayback
    bool active = false, ending = false;  // stream: took a packet since it went quiet, quiet again once they run out
    // XACT stream stop rules (library voice 0x3B1EBD / FlushEx 0x3B1353): PAUSENOACTIVATE + async flush
    // hold packets until Pause(0). Without this, late Process after skip restarts cutscene dialogue/music.
    bool hold = false;
    bool flushing = false;
    double pos = 0;  // frames
    uint32_t freq = 0;
    // stream
    uint32_t max_packets = 1, callback = 0, context = 0;
    std::deque<Packet> packets;
    // mix-in: sources SetOutputBuffer here; mixin plays the sum
    uint32_t output = 0;
    std::vector<float> input;
    bool fed = false;
    float send_gain = 0;
    // levels
    float volume = 1, headroom = 1;
    int32_t volume_mb = 0;
    uint8_t nbins = 0, bin[8] = {};
    bool speakers = true;  // no DSMIXBINS: speakers in order; list or mix-in replaces that
    int32_t bin_mb[32] = {};  // by mix bin
    std::vector<float> curve;  // rolloff
    bool is3d = false;
    uint32_t mode = 0;  // DS3DMODE: 1 head relative, 2 disabled
    float p[3] = {}, min_dist = 1, max_dist = 1e9f;
    bool use_data = false;  // Use3DVoiceData
    bool has_direction = false;
    int32_t voice_data[kVdCount] = {};
    Gains gain = {};  // the last block's gains, the next block ramps from them
    bool has_gain = false;
    // a mono 3D voice's interaural delay in samples and its recent samples
    float itd = 0;
    float ear[kEarLength] = {};
    uint32_t ear_pos = 0;
    // ADPCM block cache: the block read last and the one read before it, a frame between two blocks reads both
    int64_t block[2] = {-1, -1};
    uint8_t last = 0;  // decoded[last] holds block[last]
    int16_t decoded[2][65 * 8];
    // SilenceAll stamps this; Play after a stamp shows cutscene buffers resurrecting under gameplay.
    uint32_t silence_gen = 0;
    // SetEG while looping: short soft release then stop (console envelopes not fully modelled).
    uint32_t eg_release_left = 0;
    // Last host touch (Play / vol / 3D / pos). Stale placed mixin loops get reaped — title often
    // drops them without Buffer_Stop.
    int64_t touch_ms = 0;

    bool mixin() const { return caps & kMixIn; }
};

struct Done {
    uint32_t voice, callback, context, packet_context, status;
};

std::recursive_mutex g_lock;
std::map<uint32_t, Voice> g_voices;

// After PlayMovie skip/end: Bink may still Process() leftover packets. Drop them briefly.
// Do NOT hold/block post-movie XACT for long: after Bink (l99_in) the title continues an in-engine
// cutscene (Coney Island card) that needs those streams/beds — a 25s hold muted the whole scene.
using SilenceClock = std::chrono::steady_clock;
std::atomic<SilenceClock::time_point> g_silence_until{SilenceClock::time_point{}};
std::atomic<SilenceClock::time_point> g_audio_watch_until{SilenceClock::time_point{}};
std::atomic<uint32_t> g_silence_gen{0};
std::atomic<int> g_watch_play_logs{0};
std::atomic<int> g_watch_pause_logs{0};
std::atomic<int> g_watch_stop_logs{0};
std::atomic<int> g_watch_data_logs{0};
std::atomic<int> g_watch_vol_logs{0};
std::atomic<int> g_watch_eg_logs{0};
std::atomic<int> g_watch_pos_logs{0};
std::atomic<int> g_watch_3d_logs{0};
std::atomic<int> g_watch_mix_logs{0};
std::atomic<int> g_watch_out_logs{0};
bool SilenceActive() { return SilenceClock::now() < g_silence_until.load(std::memory_order_relaxed); }
bool AudioWatchActive() {
    return SilenceClock::now() < g_audio_watch_until.load(std::memory_order_relaxed);
}
void ArmSilence(std::chrono::milliseconds ms) {
    g_silence_until.store(SilenceClock::now() + ms, std::memory_order_relaxed);
}
void ArmAudioWatch(std::chrono::milliseconds ms) {
    g_audio_watch_until.store(SilenceClock::now() + ms, std::memory_order_relaxed);
    g_watch_play_logs.store(0, std::memory_order_relaxed);
    g_watch_pause_logs.store(0, std::memory_order_relaxed);
    g_watch_stop_logs.store(0, std::memory_order_relaxed);
    g_watch_data_logs.store(0, std::memory_order_relaxed);
    g_watch_vol_logs.store(0, std::memory_order_relaxed);
    g_watch_eg_logs.store(0, std::memory_order_relaxed);
    g_watch_pos_logs.store(0, std::memory_order_relaxed);
    g_watch_3d_logs.store(0, std::memory_order_relaxed);
    g_watch_mix_logs.store(0, std::memory_order_relaxed);
    g_watch_out_logs.store(0, std::memory_order_relaxed);
}
// Train/ambient watch: prefer logging voices that are currently looping+playing.
bool WatchInteresting(const Voice& v) { return v.looping && v.playing && !v.stream; }
bool WatchTake(std::atomic<int>& counter, int cap, const Voice& v) {
    if (!AudioWatchActive()) return false;
    // Always keep room for looping voices; non-loop traffic shares the same cap.
    int n = counter.load(std::memory_order_relaxed);
    if (n >= cap && !WatchInteresting(v)) return false;
    if (n >= cap * 2) return false;  // hard ceiling even for loops
    counter.fetch_add(1, std::memory_order_relaxed);
    return true;
}

struct VoiceCensus {
    size_t total = 0, buffers = 0, streams = 0;
    size_t playing = 0, paused = 0, sync = 0, active = 0;
    size_t with_data = 0, with_packets = 0, vol_on = 0, mixable = 0;
    size_t resurrect = 0;  // buffers with data tagged by current silence gen
};

VoiceCensus MakeCensus(uint32_t gen) {
    VoiceCensus c;
    c.total = g_voices.size();
    for (auto& [obj, v] : g_voices) {
        if (v.stream) c.streams++;
        else c.buffers++;
        if (v.playing) c.playing++;
        if (v.paused) c.paused++;
        if (v.sync) c.sync++;
        if (v.active) c.active++;
        if (v.data && v.bytes) c.with_data++;
        if (!v.packets.empty()) c.with_packets++;
        if (v.volume > 1e-4f) c.vol_on++;
        bool mix = !v.paused && !v.sync && (v.stream ? (!v.hold && !v.flushing) : v.playing);
        if (mix) c.mixable++;
        if (!v.stream && v.data && v.bytes && v.silence_gen == gen && gen) c.resurrect++;
        (void)obj;
    }
    return c;
}

void LogCensus(const char* tag, uint32_t gen) {
    VoiceCensus c = MakeCensus(gen);
    LOGR("dsound: %s n=%zu buf=%zu strm=%zu play=%zu pause=%zu sync=%zu active=%zu data=%zu pkts=%zu "
         "vol=%zu mix=%zu tagged=%zu sil=%d watch=%d gen=%u",
         tag, c.total, c.buffers, c.streams, c.playing, c.paused, c.sync, c.active, c.with_data, c.with_packets,
         c.vol_on, c.mixable, c.resurrect, SilenceActive() ? 1 : 0, AudioWatchActive() ? 1 : 0, gen);
}
float g_listener[3] = {}, g_front[3] = {0, 0, 1}, g_top[3] = {0, 1, 0};
// Completed packets' callbacks, run as the XDK runs them: in DirectSoundDoWork on the title's thread, so they never
// overlap the title's own stream code. A stream flushed or released runs its own at once, before it is gone.
std::deque<Done> g_done;
std::condition_variable_any g_done_cv;
thread_local std::vector<Done> t_flushed;  // run by the STREAM call that flushed them, once g_lock is let go
std::atomic<int64_t> g_pumped{0};          // the last DirectSoundDoWork, steady ms
bool g_started = false;
std::atomic<bool> g_pump_started{false};   // host pump worker (separate from audio output lifecycle, M3)
uint32_t g_ds = 0;
// IDirectSound_SetMixBinHeadroom: the voice processor halves a bin per step, 1 for every bin but the last by default
uint8_t g_bin_headroom[kBins] = {1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
                                 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0};
struct Segment {
    uint32_t at;
    uint32_t bytes;
};
std::vector<Segment> g_effect_states;  // each effect's state segment of the downloaded image

void ForgetBlocks(Voice& v) {
    v.block[0] = -1;
    v.block[1] = -1;
}

float Db(int32_t hundredths) { return hundredths <= -10000 ? 0.0f : std::pow(10.0f, hundredths / 2000.0f); }
int32_t ClampMb(int64_t mb) { return int32_t(std::clamp<int64_t>(mb, -10000, 0)); }

uint32_t FramesOf(const Voice& v, uint32_t bytes) {
    if (v.tag == kFormatXboxAdpcm) return bytes / (kAdpcmBlockBytes * v.channels) * 64;
    return bytes / std::max<uint32_t>(v.align, 1);
}
uint32_t BytesOf(const Voice& v, uint32_t frames) {
    if (v.tag == kFormatXboxAdpcm) return frames / 64 * kAdpcmBlockBytes * v.channels;
    return frames * v.align;
}

const int kIndex[16] = {-1, -1, -1, -1, 2, 4, 6, 8, -1, -1, -1, -1, 2, 4, 6, 8};
const int kStep[89] = {7,     8,     9,     10,    11,    12,    13,    14,    16,    17,    19,    21,    23,    25,    28,
                       31,    34,    37,    41,    45,    50,    55,    60,    66,    73,    80,    88,    97,    107,   118,
                       130,   143,   157,   173,   190,   209,   230,   253,   279,   307,   337,   371,   408,   449,   494,
                       544,   598,   658,   724,   796,   876,   963,   1060,  1166,  1282,  1411,  1552,  1707,  1878,  2066,
                       2272,  2499,  2749,  3024,  3327,  3660,  4026,  4428,  4871,  5358,  5894,  6484,  7132,  7845,  8630,
                       9493,  10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767};

// one 36 byte per channel IMA block, the voice plays 64 of its 65 frames
void DecodeBlock(const uint8_t* b, int ch, int16_t* out) {
    for (int c = 0; c < ch; c++) {
        int pred = int16_t(b[c * 4] | b[c * 4 + 1] << 8), idx = std::min<int>(b[c * 4 + 2], 88);
        out[c] = int16_t(pred);
        const uint8_t* d = b + ch * 4;
        for (int k = 0; k < 8; k++)
            for (int j = 0; j < 8; j++) {
                int n = (d[(k * ch + c) * 4 + j / 2] >> ((j & 1) * 4)) & 15;
                int step = kStep[idx], diff = step >> 3;
                if (n & 1) diff += step >> 2;
                if (n & 2) diff += step >> 1;
                if (n & 4) diff += step;
                pred = std::clamp(n & 8 ? pred - diff : pred + diff, -32768, 32767);
                idx = std::clamp(idx + kIndex[n], 0, 88);
                out[(1 + k * 8 + j) * ch + c] = int16_t(pred);
            }
    }
}

// the decoded ADPCM block at guest address at, decoded once while it stays in the cache
const int16_t* DecodedBlock(Voice& v, int64_t at) {
    for (uint8_t k = 0; k < 2; k++) {
        if (v.block[k] != at) continue;
        v.last = k;
        return v.decoded[k];
    }
    uint8_t k = v.last ^ 1;  // the slot not read last
    DecodeBlock(static_cast<const uint8_t*>(HostPtr(uint32_t(at))), std::min<int>(v.channels, 8), v.decoded[k]);
    v.block[k] = at;
    v.last = k;
    return v.decoded[k];
}

// sample of channel c at frame f of memory starting at data
float Sample(Voice& v, uint32_t data, uint32_t f, int c) {
    c = std::min<int>(c, v.channels - 1);
    const uint8_t* p = static_cast<const uint8_t*>(HostPtr(data));
    if (v.tag == kFormatXboxAdpcm) {
        int64_t at = int64_t(data) + int64_t(f / 64) * int64_t(kAdpcmBlockBytes) * v.channels;
        return DecodedBlock(v, at)[(f % 64) * v.channels + c] / 32768.0f;
    }
    if (v.bits == 8) return (p[f * v.align + c] - 128) / 128.0f;
    int16_t s;
    std::memcpy(&s, p + f * v.align + c * 2, 2);
    return s / 32768.0f;
}

bool AudioHqResampler() {
    const std::string& r = app::Get().audio_resampler;
    return r.size() >= 2 && (r[0] == 'h' || r[0] == 'H') && (r[1] == 'q' || r[1] == 'Q');
}

// Catmull-Rom / Hermite between xm1,x0,x1,x2 at t in [0,1] — opt-in HQ path (baseline stays linear).
float Hermite(float xm1, float x0, float x1, float x2, float t) {
    float c0 = x0;
    float c1 = 0.5f * (x1 - xm1);
    float c2 = xm1 - 2.5f * x0 + 2.0f * x1 - 0.5f * x2;
    float c3 = 0.5f * (x2 - xm1) + 1.5f * (x0 - x1);
    return ((c3 * t + c2) * t + c1) * t + c0;
}

int64_t NowMs();  // defined near the mixer pump

void TouchVoice(Voice& v) { v.touch_ms = NowMs(); }

void TouchMixinFeeders(uint32_t mixin) {
    if (!mixin) return;
    int64_t t = NowMs();
    for (auto& [obj, o] : g_voices) {
        if (o.output == mixin) o.touch_ms = t;
        (void)obj;
    }
}

void StopFeedersOf(uint32_t mixin) {
    if (!mixin) return;
    for (auto& [obj, o] : g_voices) {
        if (o.output != mixin || !o.playing) continue;
        o.playing = false;
        o.looping = false;
        o.eg_release_left = 0;
        LOGR("dsound: stop feeder obj=%08X (mixin %08X stopped)", obj, mixin);
    }
}

void BeginSoftRelease(Voice& v, const char* why) {
    if (!v.playing || v.stream) return;
    if (v.eg_release_left) return;
    v.eg_release_left = 12000;  // ~0.25 s @ 48 kHz
    LOGR("dsound: soft-release obj=%08X bytes=%u out=%08X (%s)", v.obj, v.bytes, v.output, why);
}

bool BusIsPlaced(const Voice& bus) {
    // "Placed" = rides world position / VoiceData (ambience, train, SFX). 2D music beds stay off this path.
    return bus.is3d || bus.use_data || bus.has_direction;
}

void HardStopLoop(Voice& v, const char* why) {
    if (!v.playing && !v.looping) return;
    LOGR("dsound: hard-stop obj=%08X bytes=%u out=%08X (%s)", v.obj, v.bytes, v.output, why);
    v.playing = false;
    v.looping = false;
    v.eg_release_left = 0;
}

// After XACT Stop: hard-kill every looping mixin feeder. 2D beds with no mix-in output stay
// (mass-reaping those restarted music every frame). Soft-fade left small SFX looping.
void WindDownPlacedLoopsLocked() {
    int n = 0;
    for (auto& [obj, v] : g_voices) {
        if (!v.playing || !v.looping || v.stream || !v.output) continue;
        HardStopLoop(v, "xact-stop mixin");
        n++;
        (void)obj;
    }
    if (n) LOGR("dsound: WindDownPlacedLoops stopped %d looping feeder(s)", n);
}

// Title often abandons placed ambients without Stop (source leaves, cue table cleared in guest
// XACT we do not own). No host touch for a few seconds → retire the feeder.
void ReapStaleMixinLoopsLocked() {
    constexpr int64_t kStaleMs = 2800;
    constexpr uint32_t kLargeBed = 120000;
    const int64_t now = NowMs();
    int n = 0;
    for (auto& [obj, v] : g_voices) {
        if (!v.playing || !v.looping || v.stream || !v.output) continue;
        if (v.touch_ms == 0 || now - v.touch_ms < kStaleMs) continue;
        auto it = g_voices.find(v.output);
        const bool orphan = it == g_voices.end() || !it->second.mixin();
        const bool placed = !orphan && (BusIsPlaced(it->second) || BusIsPlaced(v));
        const bool large = v.bytes >= kLargeBed;
        if (!orphan && !placed && !large) continue;
        HardStopLoop(v, "stale mixin loop");
        n++;
        (void)obj;
    }
    if (n) LOGR("dsound: ReapStaleMixinLoops stopped %d", n);
}

void StopSiblingMixinLoopers(Voice& self) {
    if (!self.output || !self.looping) return;
    for (auto& [obj, o] : g_voices) {
        if (obj == self.obj || o.stream) continue;
        if (o.output == self.output && o.playing && o.looping) {
            o.playing = false;
            o.looping = false;
            o.eg_release_left = 0;
            LOGR("dsound: stop sibling loop obj=%08X (mixin %08X retaken by %08X)", obj, self.output, self.obj);
        }
    }
}

void Complete(Voice& v, Packet& pk, uint32_t status) {
    if (pk.completed_ptr) W32(pk.completed_ptr, status == 0 ? pk.size : pk.used);
    if (pk.status_ptr) W32(pk.status_ptr, status);
    if (v.callback) {
        g_done.push_back({v.obj, v.callback, v.context, pk.context, status});
        g_done_cv.notify_one();
    } else if (pk.context) {
        if (ObjectRef e = FromHandle(pk.context)) SetEvent(*e);
    }
}

// the console's stereo downmix of the speaker bins: centre and back pair at -3 dB, the sub dropped
constexpr float kFold = 0.707f;

// A voice with no speaker bin and no effects image plays its loudest bin on the front pair; with speaker bins the
// crosstalk bins join their speakers and effect sends are dropped. Without the title's image nothing reads them.
void RouteWithoutImage(const Voice& v, Gains& g) {
    bool speakers = false;
    for (uint32_t s = 0; s < v.nbins; s++) speakers |= v.bin[s] < kFirstSend && v.bin[s] != kSub;
    if (!v.nbins) speakers = true;
    for (auto& row : g.bin) {
        if (!speakers) {
            float loudest = *std::max_element(row, row + kBins);
            std::fill(row, row + kBins, 0.0f);
            row[kFrontLeft] = loudest;
            row[kFrontRight] = loudest;
            continue;
        }
        row[kFrontLeft] += row[kCrosstalkFrontLeft];
        row[kFrontRight] += row[kCrosstalkFrontRight];
        row[kBackLeft] += row[kCrosstalkBackLeft];
        row[kBackRight] += row[kCrosstalkBackRight];
        std::fill(row + kCrosstalkFrontLeft, row + kBins, 0.0f);
    }
}

// The library gives every hardware voice (two channels) a run of n / voices slots. A stereo voice plays its left
// channel on even slots and its right on odd ones.
uint32_t ChannelOfSlot(const Voice& v, uint32_t voice, uint32_t slot) {
    uint32_t voice_channels = std::min<uint32_t>(v.channels - voice * 2, 2);
    return voice * 2 + slot % voice_channels;
}

// each channel's level on each bin; the voice processor divides a bin by 2^headroom, which the image may undo
Gains SlotGains(const Voice& v) {
    static const uint8_t kSpeakerBins[6] = {0, 1, 2, 3, 4, 5};  // no mix bins given: the speakers in order
    uint32_t channels = std::min<uint32_t>(v.channels, kMaxChannels);
    uint32_t voices = (channels - 1) / 2 + 1;
    const uint8_t* bin = v.nbins ? v.bin : kSpeakerBins;
    uint32_t n = v.nbins ? v.nbins : std::min<uint32_t>(voices * 2, 6);
    uint32_t per = std::max<uint32_t>(n / voices, 1);
    bool image = dsp::Loaded();
    Gains g = {};
    // Mix-in sources have no speaker bins — they only feed the multipass send.
    if (!v.nbins && !v.speakers) return g;
    for (uint32_t k = 0; k < voices; k++) {
        for (uint32_t s = k * per; s < (k + 1) * per && s < n; s++) {
            uint32_t b = bin[s];
            float level = Db(v.bin_mb[b]) * v.volume * v.headroom;
            if (image) level = std::ldexp(level, -g_bin_headroom[b]);
            g.bin[ChannelOfSlot(v, k, s)][b] += level;
        }
    }
    return g;
}

// What a bin loses to XACT's 3D voice data (library 0x3B2FF5): distance/cone on every bin, front/rear/centre,
// I3DL2 on the reverb send. Multipass send uses the distance+cone base alone.
float VoiceDataScale(const Voice& v, uint32_t b) {
    if (!v.use_data) return 1;
    const int32_t* d = v.voice_data;
    int32_t base = ClampMb(int64_t(d[kVdDistance]) + d[kVdCone]);
    int64_t mb = base;
    if (b == kCentre) {
        mb = int64_t(d[kVdAll]) + d[kVdCentre] + d[kVdFront] + base;
    } else if (b == kCrosstalkFrontLeft || b == kCrosstalkFrontRight) {
        mb = int64_t(d[kVdAll]) + d[kVdFrontOnly] + d[kVdFront] + base;
    } else if (b == kCrosstalkBackLeft || b == kCrosstalkBackRight) {
        mb = int64_t(d[kVdAll]) + d[kVdRear] + base;
    } else if (b == kI3dl2) {
        mb = int64_t(d[kVdI3dl2]) + base;
    }
    return Db(ClampMb(mb));
}

// A 3D voice as the library's 3D pass sees it. Its levels have no left/right term: a mono voice's two ears differ
// by the interaural delay, and on a stereo console the back crosstalk pair is silent.
struct Place {
    bool on = false;
    bool data = false;  // placed by XACT voice data direction
    float att = 1;      // distance, every bin
    float front = 1;    // crosstalk front pair
    float centre = 1;   // centre bin
    float azimuth = 0;  // degrees, plus to the right
    float elevation = 0;
};

float Dot(const float a[3], const float b[3]) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

// the library's octant estimate of the angle of along from across: 45 degrees where they are equal
float OctantAngle(float along, float across) {
    float a = std::fabs(along);
    float s = std::fabs(across);
    if (a > s) return 45 * s / a;
    if (s > 0) return 90 - 45 * a / s;
    return 0;
}

float Azimuth(const float d[3], const float front[3], const float right[3]) {
    float ahead = Dot(d, front);
    float side = Dot(d, right);
    float deg = OctantAngle(ahead, side);
    if (ahead < 0) deg = 180 - deg;
    return side < 0 ? -deg : deg;
}

float Elevation(const float d[3], const float front[3], const float right[3], const float top[3]) {
    float flat = std::hypot(Dot(d, front), Dot(d, right));
    float up = Dot(d, top);
    float deg = OctantAngle(flat, up);
    return up < 0 ? -deg : deg;
}

// interaural delay in samples by azimuth in steps of 3 degrees at elevation 0, the far ear's HRTF delay
float Itd(float azimuth) {
    static const uint8_t kDelay[61] = {0,  2,  3,  4,  4,  5,  6,  9,  10, 11, 12, 12, 13, 14, 17, 18,
                                       19, 20, 21, 21, 22, 23, 24, 25, 26, 28, 29, 29, 31, 30, 30, 31,
                                       30, 28, 27, 28, 27, 25, 24, 23, 22, 21, 20, 19, 18, 17, 16, 15,
                                       14, 13, 13, 12, 11, 8,  7,  6,  6,  3,  2,  2,  0};
    constexpr int kStep = 3;
    if (!(std::fabs(azimuth) <= 180)) return 0;
    int deg = int(std::fabs(azimuth) + kStep / 2.0f) / kStep * kStep;
    float delay = kDelay[deg / kStep];
    return azimuth < 0 ? -delay : delay;
}

// A voice whose fifth bin is the centre shares the front with it below 45 degrees: 0.7071 cos^2(2a) and
// 0.8409 cos(2a) by whole degrees of azimuth and elevation
void ShareCentre(Place& at) {
    constexpr float kRadiansPerDegree = 0.017453293f;
    constexpr int kCentreLimit = 45;
    int az = int(std::fabs(at.azimuth));
    int el = int(std::fabs(at.elevation));
    if (az >= kCentreLimit || el >= kCentreLimit) {
        at.centre = 0;
        return;
    }
    float both = std::cos(2 * az * kRadiansPerDegree) * std::cos(2 * el * kRadiansPerDegree);
    at.centre *= 0.7071f * both;
    at.front *= 1 - 0.5f * both * both;
}

// distance attenuation, 1.0 inside the min distance: min / distance, or the voice's rolloff curve
float Attenuation(const Voice& v, float dist) {
    if (dist <= v.min_dist) return 1;
    if (v.curve.empty()) return v.min_dist / std::min(dist, v.max_dist);
    if (v.max_dist <= v.min_dist) return 1;
    // points spread evenly from min to max distance, 1.0 at min
    float at = (std::min(dist, v.max_dist) - v.min_dist) / (v.max_dist - v.min_dist) * v.curve.size();
    size_t i = std::min(size_t(at), v.curve.size() - 1);
    float from = i ? v.curve[i - 1] : 1.0f;
    return from + (v.curve[i] - from) * (at - i);
}

Place Locate(const Voice& v) {
    static const float kAhead[3] = {0, 0, 1};
    static const float kRight[3] = {1, 0, 0};
    static const float kUp[3] = {0, 1, 0};
    Place at;
    if (v.has_direction) {
        at.on = at.data = true;
        uint32_t az = uint32_t(v.voice_data[kVdAzimuth]), el = uint32_t(v.voice_data[kVdElevation]);
        std::memcpy(&at.azimuth, &az, 4);
        std::memcpy(&at.elevation, &el, 4);
        if (!std::isfinite(at.azimuth) || !std::isfinite(at.elevation)) at.azimuth = at.elevation = 0;
        return at;
    }
    if (!v.is3d || v.mode == 2) return at;
    at.on = true;
    bool relative = v.mode == 1;  // the position is already in listener space
    float d[3] = {v.p[0], v.p[1], v.p[2]};
    for (int i = 0; i < 3 && !relative; i++) d[i] -= g_listener[i];
    at.att = Attenuation(v, std::sqrt(Dot(d, d)));
    float right[3] = {g_top[1] * g_front[2] - g_top[2] * g_front[1], g_top[2] * g_front[0] - g_top[0] * g_front[2],
                      g_top[0] * g_front[1] - g_top[1] * g_front[0]};
    const float* front = relative ? kAhead : g_front;
    const float* side = relative ? kRight : right;
    const float* top = relative ? kUp : g_top;
    at.azimuth = Azimuth(d, front, side);
    at.elevation = Elevation(d, front, side, top);
    at.centre = at.front;
    if (v.nbins >= 5 && v.bin[4] == kCentre) ShareCentre(at);
    return at;
}

float BinScale(const Place& at, uint32_t b) {
    if (!at.on || at.data) return 1;
    if (b == kCentre) return at.att * at.centre;
    if (b == kCrosstalkFrontLeft || b == kCrosstalkFrontRight) return at.att * at.front;
    if (b == kCrosstalkBackLeft || b == kCrosstalkBackRight) return 0;
    return at.att;
}

// a mono 3D voice's crosstalk bins play its ears: the left bins the left ear, the right bins the right one
void SplitEars(Gains& g) {
    static const uint32_t kLeft[2] = {kCrosstalkFrontLeft, kCrosstalkBackLeft};
    static const uint32_t kRight[2] = {kCrosstalkFrontRight, kCrosstalkBackRight};
    for (int k = 0; k < 2; k++) {
        std::swap(g.bin[0][kLeft[k]], g.bin[kLeftEar][kLeft[k]]);
        std::swap(g.bin[0][kRight[k]], g.bin[kRightEar][kRight[k]]);
    }
}

Gains Levels(const Voice& v, const Place& at) {
    Gains g = SlotGains(v);
    float scale[kBins];
    for (uint32_t b = 0; b < kBins; b++) scale[b] = BinScale(at, b) * VoiceDataScale(v, b);
    for (auto& row : g.bin) {
        for (uint32_t b = 0; b < kBins; b++) row[b] *= scale[b];
    }
    if (at.on && v.channels == 1) SplitEars(g);
    if (!dsp::Loaded()) RouteWithoutImage(v, g);
    // a sound placed at NaN goes silent alone; its NaN gain would silence the whole mix
    for (auto& row : g.bin) {
        for (float& gain : row) {
            if (!std::isfinite(gain)) gain = 0;
        }
    }
    return g;
}

// what a voice plays into its mix-in through the multipass bin
float SendLevel(const Voice& v) {
    float level = v.volume * v.headroom * VoiceDataScale(v, kMultipass);
    return std::isfinite(level) ? level : 0.0f;
}

// a row's level on one bin, ramped across the block: levels follow the game once a frame, stepped a fast turn clicks
struct Lane {
    uint32_t row;
    uint32_t bin;
    float gain;
    float step;
};

// the levels the block can hear; one zero at both ends of its ramp adds nothing to the mix
std::vector<Lane> AudibleLanes(const Gains& from, const Gains& to, uint32_t frames) {
    std::vector<Lane> lanes;
    for (uint32_t r = 0; r < kRows; r++) {
        for (uint32_t b = 0; b < kBins; b++) {
            float a = from.bin[r][b];
            float z = to.bin[r][b];
            if (a != 0 || z != 0) lanes.push_back({r, b, a, (z - a) / float(frames)});
        }
    }
    return lanes;
}

// the voice's recent samples, the ear further from the sound reads them later
void PushEar(Voice& v, float x) {
    v.ear[v.ear_pos % kEarLength] = x;
    v.ear_pos = (v.ear_pos + 1) % kEarLength;  // ring cursor stays in range for state validation
}
float EarAt(const Voice& v, float delay) {
    float back = std::max(delay, 0.0f);
    uint32_t whole = uint32_t(back);
    float part = back - float(whole);
    float now = v.ear[(v.ear_pos - 1 - whole) % kEarLength];
    float before = v.ear[(v.ear_pos - 2 - whole) % kEarLength];
    return now + (before - now) * part;
}

// a stream goes quiet: the synch hold ends, a started one loses its pause as well
void Deactivate(Voice& v) {
    v.sync = false;
    if (v.active) v.active = v.paused = v.ending = false;
}

// stream playing its packets: PAUSENOACTIVATE hold or async FlushEx is not live
bool Live(const Voice& v) { return v.active && !v.hold && !v.flushing; }

bool Audible(const Voice& v) {
    if (v.paused || v.sync) return false;
    if (v.stream) return !v.hold && !v.flushing;
    return v.playing;
}

// the stream's callbacks still queued and those of its flushed packets, in order, go to the calling thread
void FlushStream(Voice& v) {
    for (auto& pk : v.packets) Complete(v, pk, kFlushed);
    v.packets.clear();
    v.pos = 0;
    v.flushing = false;
    // hold stays until Pause(0) — same as console PAUSENOACTIVATE after XACT Stop
    for (auto it = g_done.begin(); it != g_done.end();) {
        if (it->voice != v.obj) {
            ++it;
            continue;
        }
        t_flushed.push_back(*it);
        it = g_done.erase(it);
    }
    Deactivate(v);
}

// where a frame and the one after it are read from, for interpolation
struct Cursor {
    uint32_t data;
    uint32_t f;
    uint32_t next_data;
    uint32_t next_f;
};

// the stream's frame at its position, none once its packets ran out
std::optional<Cursor> StreamFrame(Voice& v) {
    uint32_t f = uint32_t(v.pos);
    while (!v.packets.empty() && f >= FramesOf(v, v.packets.front().size)) {
        Packet pk = v.packets.front();
        v.packets.pop_front();
        pk.used = pk.size;
        Complete(v, pk, 0);
        v.pos -= FramesOf(v, pk.size);
        f = uint32_t(v.pos);
    }
    if (v.packets.empty()) {
        v.pos = 0;
        if (v.ending) Deactivate(v);
        return std::nullopt;
    }
    Packet& pk = v.packets.front();
    Cursor at = {pk.data, f, pk.data, f};
    if (f + 1 < FramesOf(v, pk.size)) {
        at.next_f = f + 1;
    } else if (v.packets.size() > 1) {
        at.next_data = v.packets[1].data;
        at.next_f = 0;
    }
    return at;
}

// the buffer's frame at its position, looping or stopping at the end of its region; none once stopped
std::optional<Cursor> BufferFrame(Voice& v) {
    uint32_t f = uint32_t(v.pos);
    uint32_t start = v.looping ? FramesOf(v, v.loop_start) : 0;
    uint32_t end = FramesOf(v, v.looping ? v.loop_start + v.loop_len : v.play_len);
    if (f >= end) {
        if (!v.looping || end <= start) {
            v.playing = false;
            v.pos = 0;
            return std::nullopt;
        }
        v.pos = start + std::fmod(v.pos - start, double(end - start));
        f = uint32_t(v.pos);
    }
    // No sample memory → treat as finished so XACT can reap the cue (sticky "playing" otherwise).
    if (!v.data) {
        v.playing = false;
        v.looping = false;
        v.pos = 0;
        return std::nullopt;
    }
    uint32_t base = v.data + v.play_start;
    Cursor at = {base, f, base, f};
    if (f + 1 < end) {
        at.next_f = f + 1;
    } else if (v.looping) {
        at.next_f = start;
    }
    return at;
}

double PlayRate(const Voice& v, const Voice* to) {
    double rate = double(v.freq ? v.freq : v.rate) / audio::kRate;
    int32_t pitch = v.use_data ? v.voice_data[kVdDoppler] : 0;
    if (to && to->use_data) pitch += to->voice_data[kVdDoppler];
    if (pitch) rate *= std::exp2(std::clamp(pitch, -32767, 8191) / 4096.0);
    return rate;
}

// adds the voice to the bins, frames of kBins interleaved, its levels ramped across the block.
// `to` is the DSBCAPS_MIXIN submix this voice feeds (XACT 3D path); null plays only into `bins`.
void MixVoice(Voice& v, float* bins, uint32_t frames, Voice* to) {
    Place at = Locate(v);
    Gains target = Levels(v, at);
    float itd = Itd(at.azimuth);
    // XACT often parks distance/cone on the mix-in bus; feeders stay use3d=0. Inherit the
    // mixin's VoiceData + 3D attenuation on the multipass send (distance often lives on the bus).
    float send_to = 0.0f;
    if (to) {
        send_to = SendLevel(v) * VoiceDataScale(*to, kMultipass);
        Place mout = Locate(*to);
        if (mout.on) send_to *= mout.att;
        if (!std::isfinite(send_to)) send_to = 0.0f;
    }
    if (v.eg_release_left) {
        float fade = std::clamp(v.eg_release_left / 12000.f, 0.f, 1.f);
        for (auto& row : target.bin)
            for (float& g : row) g *= fade;
        send_to *= fade;
        if (v.eg_release_left > frames)
            v.eg_release_left -= frames;
        else {
            v.eg_release_left = 0;
            v.playing = false;
            v.looping = false;
        }
    }
    if (!v.has_gain) {
        v.gain = target;
        v.itd = itd;
        v.send_gain = send_to;
    }
    v.has_gain = true;
    std::vector<Lane> lanes = AudibleLanes(v.gain, target, frames);
    bool ears = at.on && v.channels == 1;
    float itd_step = (itd - v.itd) / float(frames);
    float send_step = (send_to - v.send_gain) / float(frames);
    float* send = to ? to->input.data() : nullptr;
    uint32_t channels = std::min<uint32_t>(v.channels, kMaxChannels);
    uint32_t read = ears ? 1u : 0u;  // the channels a lane plays, a bit each
    for (const Lane& lane : lanes) {
        if (lane.row < kMaxChannels) read |= 1u << lane.row;
    }
    if (send) read |= (1u << channels) - 1;
    double rate = PlayRate(v, to);
    const bool hq = AudioHqResampler() && !v.stream;
    v.block[v.last ^ 1] = -1;  // the title may have rewritten that block's memory since the last mix
    for (uint32_t i = 0; i < frames; i++) {
        float row[kRows] = {};
        if (v.mixin()) {
            row[0] = v.input[i];
        } else {
            std::optional<Cursor> cursor = v.stream ? StreamFrame(v) : BufferFrame(v);
            if (!cursor) break;
            float t = float(v.pos - cursor->f);
            for (uint32_t c = 0; c < channels; c++) {
                if (!(read >> c & 1)) continue;
                float x0 = Sample(v, cursor->data, cursor->f, int(c));
                float x1 = Sample(v, cursor->next_data, cursor->next_f, int(c));
                if (hq && v.tag != kFormatXboxAdpcm && cursor->f > 0) {
                    float xm1 = Sample(v, cursor->data, cursor->f - 1, int(c));
                    // next+1 may sit past the region — fall back to x1 (still better than linear).
                    float x2 = x1;
                    row[c] = Hermite(xm1, x0, x1, x2, t);
                } else {
                    row[c] = x0 + (x1 - x0) * t;
                }
            }
        }
        if (ears) {
            v.itd += itd_step;
            PushEar(v, row[0]);
            row[kLeftEar] = EarAt(v, v.itd);
            row[kRightEar] = EarAt(v, -v.itd);
        }
        float* frame = bins + size_t(i) * kBins;
        for (Lane& lane : lanes) {
            lane.gain += lane.step;
            frame[lane.bin] += row[lane.row] * lane.gain;
        }
        if (send) {
            v.send_gain += send_step;
            float sum = 0;
            for (uint32_t c = 0; c < channels; c++) sum += row[c];
            send[i] += sum * v.send_gain;
        }
        if (!v.mixin()) v.pos += rate;
    }
    v.gain = target;
    v.itd = itd;
    v.send_gain = send_to;
}

void Render(float* out, uint32_t frames) {
    static std::vector<float> bins;  // the output thread alone renders
    bins.assign(size_t(frames) * kBins, 0.0f);
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    // Only drop late Bink stream packets briefly — do not mute the in-engine cutscene that follows.
    if (SilenceActive()) {
        for (auto& [obj, v] : g_voices) {
            if (!v.stream || v.packets.empty()) continue;
            v.packets.clear();
            v.pos = 0;
            Deactivate(v);
            (void)obj;
        }
    }
    for (auto& [obj, v] : g_voices) {
        if (!v.mixin()) continue;
        v.input.assign(frames, 0.0f);
        v.fed = false;
        (void)obj;
    }
    size_t mixed = 0;
    float peak = 0;
    // XACT routes player / ambience through mix-in targets that are often not marked
    // "playing" themselves — only skip a missing mix-in object, never Audible()-gate it.
    for (auto& [obj, v] : g_voices) {
        if (v.mixin() || !Audible(v)) continue;
        Voice* to = nullptr;
        if (v.output) {
            auto it = g_voices.find(v.output);
            if (it != g_voices.end() && it->second.mixin()) {
                to = &it->second;
            } else if (v.looping && v.playing) {
                HardStopLoop(v, "orphan-mixin");
            }
        }
        MixVoice(v, bins.data(), frames, to);
        if (to) to->fed = true;
        mixed++;
        (void)obj;
    }
    for (auto& [obj, v] : g_voices) {
        if (!v.mixin() || !v.fed || v.paused) continue;
        MixVoice(v, bins.data(), frames, nullptr);
        mixed++;
        (void)obj;
    }
    ReapStaleMixinLoopsLocked();
    if (dsp::Loaded()) dsp::Run(bins.data(), frames);
    for (uint32_t i = 0; i < frames; i++) {
        const float* b = &bins[size_t(i) * kBins];
        float L = std::clamp(b[kFrontLeft] + kFold * (b[kCentre] + b[kBackLeft]), -1.0f, 1.0f);
        float R = std::clamp(b[kFrontRight] + kFold * (b[kCentre] + b[kBackRight]), -1.0f, 1.0f);
        out[i * 2] = L;
        out[i * 2 + 1] = R;
        peak = std::max(peak, std::max(std::fabs(L), std::fabs(R)));
    }
    // After movie skip: periodic mixer snapshot so we see who starts playing under the tutorial.
    if (AudioWatchActive()) {
        static SilenceClock::time_point next_snap{};
        auto now = SilenceClock::now();
        if (now >= next_snap) {
            next_snap = now + std::chrono::milliseconds(500);
            uint32_t gen = g_silence_gen.load(std::memory_order_relaxed);
            LogCensus("mix", gen);
            LOGR("dsound: mix-peak=%.4f mixed=%zu", peak, mixed);
            // Top mixable buffers (by bytes * volume) — who is the soundtrack.
            struct Hit {
                uint32_t obj;
                uint32_t bytes;
                float vol;
                double pos;
                bool looping;
                uint32_t gen;
            };
            Hit top[4]{};
            int ntop = 0;
            for (auto& [obj, v] : g_voices) {
                if (!Audible(v) || v.stream) continue;
                Hit h{obj, v.bytes, v.volume, v.pos, v.looping, v.silence_gen};
                int slot = ntop < 4 ? ntop++ : -1;
                if (slot < 0) {
                    slot = 0;
                    for (int i = 1; i < 4; i++)
                        if (top[i].bytes * top[i].vol < top[slot].bytes * top[slot].vol) slot = i;
                    if (h.bytes * h.vol <= top[slot].bytes * top[slot].vol) continue;
                }
                top[slot] = h;
            }
            for (int i = 0; i < ntop; i++) {
                LOGR("dsound: mix-buf[%d] obj=%08X bytes=%u vol=%.3f pos=%.0f loop=%d tagged=%u", i, top[i].obj,
                     top[i].bytes, top[i].vol, top[i].pos, top[i].looping ? 1 : 0, top[i].gen);
            }
            // Train/ambient diagnosis: list every looping buffer still Audible (not just top-by-size).
            int nloop = 0;
            for (auto& [obj, v] : g_voices) {
                if (v.stream || !v.looping || !Audible(v)) continue;
                float vd = VoiceDataScale(v, kMultipass);
                LOGR("dsound: mix-loop[%d] obj=%08X bytes=%u vol=%.3f mb=%d pos=%.0f play=%d pause=%d "
                     "out=%08X is3d=%d mode=%u use3d=%d vd=%.3f p=(%.1f,%.1f,%.1f) min=%.1f max=%.1f",
                     nloop++, obj, v.bytes, v.volume, v.volume_mb, v.pos, v.playing ? 1 : 0, v.paused ? 1 : 0,
                     v.output, v.is3d ? 1 : 0, v.mode, v.use_data ? 1 : 0, vd, v.p[0], v.p[1], v.p[2], v.min_dist,
                     v.max_dist);
                if (nloop >= 12) break;
            }
            if (nloop == 0) LOGR("dsound: mix-loop none");
        }
    }
}

int64_t NowMs() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

void Run(X86Context& ctx, const std::vector<Done>& done) {
    for (const Done& d : done) CallGuest(ctx, d.callback, {d.context, d.packet_context, d.status});
}

// Async FlushEx completes here (title thread / pump): hand packets back, then run callbacks so the next
// XACT cue's Pause(0) is not held by leftover cutscene Process traffic.
std::vector<Done> TakeDone() {
    for (auto& [obj, v] : g_voices) {
        if (v.stream && v.flushing) FlushStream(v);
        (void)obj;
    }
    std::vector<Done> done;
    done.swap(t_flushed);
    done.insert(done.end(), g_done.begin(), g_done.end());
    g_done.clear();
    return done;
}

// for a title that never calls DirectSoundDoWork: its callbacks come from here instead
void PumpWorker(X86Context& ctx) {
    constexpr int64_t kPumpMs = 250;
    for (;;) {
        state::HostPausePoint(ctx);
        std::vector<Done> done;
        {
            std::unique_lock<std::recursive_mutex> lock(g_lock);
            g_done_cv.wait_for(lock, std::chrono::milliseconds(50));
            if (state::FastPending()) continue;
            if (NowMs() - g_pumped < kPumpMs) continue;
            done = TakeDone();
        }
        Run(ctx, done);
    }
}

void StartPumpWorker() {
    bool expected = false;
    if (!g_pump_started.compare_exchange_strong(expected, true)) return;
    bool ok = StartHostThread("dsound", PumpWorker, [] { g_pump_started.store(false, std::memory_order_release); });
    if (!ok) g_pump_started.store(false, std::memory_order_release);
}

void Start() {
    if (g_started) return;
    g_started = true;
    audio::StartOutput(Render);
    StartPumpWorker();
}

// The runtime plays 8/16-bit PCM (block align channels * bytes per sample) and Xbox ADPCM
// (a 36-byte IMA block per channel: mono 36, stereo 72, ...). Keep live voices in those bounds so
// every captured voice passes AUDIO state validation.
bool ValidFormat(uint16_t tag, uint16_t channels, uint16_t bits, uint16_t align, uint32_t rate) {
    if (channels < 1 || channels > kMaxChannels || rate < 1 || rate > kMaxRate) return false;
    if (tag == kFormatPcm) {
        if (bits != 8 && bits != 16) return false;
        return uint32_t(align) == uint32_t(channels) * (bits / 8);
    }
    if (tag == kFormatXboxAdpcm) return bits == 4 && uint32_t(align) == kAdpcmBlockBytes * channels;
    return false;
}

// WAVEFORMATEX
void ReadFormat(Voice& v, uint32_t wfx) {
    if (!wfx) return;
    v.tag = R16(wfx);
    v.channels = std::clamp<uint16_t>(R16(wfx + 2), 1, kMaxChannels);
    v.rate = std::clamp<uint32_t>(R32(wfx + 4), 1, kMaxRate);
    v.align = R16(wfx + 12);
    v.bits = R16(wfx + 14);
    if (v.tag == kFormatPcm) {
        if (v.bits != 8 && v.bits != 16) v.bits = 16;  // mixer decodes every non-8-bit PCM as 16-bit
        v.align = uint16_t(v.channels * (v.bits / 8));
    } else if (v.tag == kFormatXboxAdpcm) {
        v.bits = 4;
        v.align = uint16_t(kAdpcmBlockBytes * v.channels);
    } else {
        v.align = std::max<uint16_t>(v.align, 1);
        LOG_FIRST(8, "dsound: format tag %X not supported", v.tag);
    }
}

// DSMIXBINS: the voice's bins and their volumes. Multipass (31) is the output-buffer send — kept off the list.
void SetBins(Voice& v, uint32_t mixbins) {
    v.nbins = 0;
    v.speakers = !mixbins;
    if (!mixbins) return;
    uint32_t n = std::min<uint32_t>(R32(mixbins), 8), pairs = R32(mixbins + 4);
    uint8_t kept = 0;
    for (uint32_t i = 0; i < n; i++) {
        uint32_t b = R32(pairs + i * 8) & 31;
        if (b == kMultipass) continue;
        v.bin[kept++] = uint8_t(b);
        v.bin_mb[b] = int32_t(R32(pairs + i * 8 + 4));
    }
    v.nbins = kept;
}
// volumes only, the bins stay
void SetBinVolumes(Voice& v, uint32_t mixbins) {
    if (!mixbins) return;
    uint32_t n = std::min<uint32_t>(R32(mixbins), 32), pairs = R32(mixbins + 4);
    for (uint32_t i = 0; i < n; i++) v.bin_mb[R32(pairs + i * 8) & 31] = int32_t(R32(pairs + i * 8 + 4));
}
// 600 mB unless 3D or a mix in or effect in buffer
float DefaultHeadroom(uint32_t flags) { return flags & 0x382010 ? 1.0f : Db(-600); }

Voice* Find(uint32_t obj) {
    auto it = g_voices.find(obj);
    return it == g_voices.end() ? nullptr : &it->second;
}

// SetOutputBuffer: a voice given a mix-in loses its own mix bins for the mix-in's multipass send.
void ConnectOutput(Voice& v, uint32_t mixin) {
    // XACT often tears a cue down by clearing the mix-in link; without Stop the loop would hang.
    if (!mixin && v.output && v.playing && v.looping && !v.stream)
        HardStopLoop(v, "SetOutputBuffer(0)");
    if (mixin && mixin != v.output) {
        v.nbins = 0;
        v.speakers = false;
    }
    v.output = mixin;
    TouchVoice(v);
    if (mixin) TouchMixinFeeders(mixin);
}

uint32_t NewBuffer(uint32_t desc, uint32_t out) {
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    Start();
    uint32_t obj = mem::AllocSystem(0x40);
    std::memset(HostPtr(obj), 0, 0x40);
    Voice& v = g_voices[obj];
    v.obj = obj;
    uint32_t flags = R32(desc + 4), bytes = R32(desc + 8);  // DSBUFFERDESC: size, flags, bytes, format, mix bins
    v.caps = flags;
    ReadFormat(v, R32(desc + 12));
    SetBins(v, R32(desc + 16));
    v.is3d = flags & 0x10;  // DSBCAPS_CTRL3D
    v.headroom = DefaultHeadroom(flags);
    // Mix-in buffers have no sample memory — they sum what other voices send.
    if (bytes && !v.mixin()) {
        v.data = v.owned = mem::AllocContiguous(bytes, 0, 0xFFFFFFFF, 4);
        v.bytes = v.play_len = v.loop_len = bytes;
    }
    W32(out, obj);
    return 0;
}

// the effect's state segment when offset and size lie inside it, else 0
uint32_t EffectState(uint32_t effect, uint32_t offset, uint32_t size) {
    if (effect >= g_effect_states.size()) return 0;
    const Segment& state = g_effect_states[effect];
    if (offset > state.bytes || size > state.bytes - offset) return 0;
    return state.at;
}

float F32(uint32_t v) {
    float f;
    std::memcpy(&f, &v, 4);
    return f;
}

}  // namespace

// device

// DSOUND objects are the host's; .XTLID names linked exports that would still run console code on them
static void AuditExports() {
    static const uint32_t handled[] = {
        SYM(DirectSoundCreate), SYM(IDirectSound_Release), SYM(DirectSoundUseFullHRTF), SYM(DirectSoundUseLightHRTF),
        SYM(IDirectSound_GetSpeakerConfig),
        SYM(IDirectSound_SetEffectData), SYM(IDirectSound_EnableHeadphones), SYM(IDirectSound_SetMixBinHeadroom),
        SYM(IDirectSound_CommitDeferredSettings), SYM(IDirectSound_SetDopplerFactor), SYM(IDirectSound_SetRolloffFactor),
        SYM(IDirectSound_SetDistanceFactor), SYM(IDirectSound_SetVelocity), SYM(IDirectSound_SetI3DL2Listener),
        SYM(IDirectSound_SetPosition), SYM(IDirectSound_SetOrientation), SYM(IDirectSound_SynchPlayback), SYM(DirectSoundDoWork),
        SYM(IDirectSound_DownloadEffectsImage), SYM(IDirectSound_GetEffectData), SYM(IDirectSound_CommitEffectData),
        SYM(IDirectSound_GetOutputLevels), SYM(IDirectSoundBuffer_SetPlayRegion), SYM(IDirectSoundBuffer_SetAllParameters),
        SYM(IDirectSoundBuffer_SetFormat), SYM(IDirectSoundBuffer_SetOutputBuffer), SYM(IDirectSoundBuffer_SetRolloffCurve),
        SYM(IDirectSoundBuffer_StopEx), SYM(IDirectSoundBuffer_Pause), SYM(IDirectSoundBuffer_SetEG),
        SYM(XAudioDownloadEffectsImage), SYM(DirectSoundCreateBuffer), SYM(IDirectSound_CreateSoundBuffer),
        SYM(IDirectSoundBuffer_Release), SYM(IDirectSoundBuffer_Unlock), SYM(IDirectSoundBuffer_SetBufferData),
        SYM(IDirectSoundBuffer_Play), SYM(IDirectSoundBuffer_Stop), SYM(IDirectSoundBuffer_SetLoopRegion),
        SYM(IDirectSoundBuffer_GetStatus), SYM(IDirectSoundBuffer_GetCurrentPosition), SYM(IDirectSoundBuffer_SetCurrentPosition),
        SYM(IDirectSoundBuffer_Lock), SYM(IDirectSoundBuffer_SetVolume), SYM(IDirectSoundBuffer_SetFrequency),
        SYM(IDirectSoundBuffer_SetFilter), SYM(IDirectSoundBuffer_SetHeadroom), SYM(IDirectSoundBuffer_SetMixBinVolumes),
        SYM(IDirectSoundBuffer_SetMixBins), SYM(IDirectSoundBuffer_SetMaxDistance), SYM(IDirectSoundBuffer_SetMinDistance),
        SYM(IDirectSoundBuffer_SetPosition), SYM(IDirectSoundBuffer_SetVelocity), SYM(IDirectSoundBuffer_SetI3DL2Source),
        SYM(DirectSoundCreateStream), SYM(CDirectSoundStream_AddRef), SYM(CDirectSoundStream_SetFormat),
        SYM(CDirectSoundStream_Release), SYM(CDirectSoundStream_GetInfo), SYM(CDirectSoundStream_GetStatus),
        SYM(CDirectSoundStream_Process), SYM(CDirectSoundStream_Discontinuity), SYM(CDirectSoundStream_Flush),
        SYM(CDirectSoundStream_FlushEx), SYM(CDirectSoundStream_Pause), SYM(CDirectSoundStream_SetVolume),
        SYM(CDirectSoundStream_SetFrequency), SYM(CDirectSoundStream_SetFilter), SYM(CDirectSoundStream_SetHeadroom),
        SYM(CDirectSoundStream_SetMixBinVolumes), SYM(CDirectSoundStream_SetMixBins), SYM(CDirectSoundStream_SetMaxDistance),
        SYM(CDirectSoundStream_SetMinDistance), SYM(CDirectSoundStream_SetPosition), SYM(CDirectSoundStream_SetVelocity),
        SYM(CDirectSoundStream_SetI3DL2Source), SYM(IDirectSoundStream_SetEG)};
    std::string left;
    // the library's own section: the WMA decoder shares the export ids and touches no DSOUND object
    uint32_t lo = 0, hi = 0;
    for (auto& s : g_image->sections)
        if (SYM(DirectSoundCreate) - s.va < s.vsize) lo = s.va, hi = s.va + s.vsize;
    for (auto& s : g_image->sections)
        for (uint32_t o = 0; s.name == ".XTLID" && o + 8 <= std::min(s.vsize, s.rsize); o += 8) {
            uint32_t id = g_image->U32(s.raw + o), va = g_image->U32(s.raw + o + 4);
            auto done = [&](uint32_t f) { return std::find(std::begin(handled), std::end(handled), f) != std::end(handled); };
            // a jmp to a host version is covered by it
            if (id >> 16 != 0xB || va < lo || va >= hi || !dispatch::Find(va) || done(va) ||  // 0xB: DSOUND's library id
                (G<uint8_t>(va) == 0xE9 && done(va + 5 + R32(va + 1))))
                continue;
            char b[24];
            std::snprintf(b, sizeof b, " %05X at %08X", id, va);
            left += b;
        }
    if (!left.empty()) LOGW("dsound: exports running their original code:%s", left.c_str());
}

HLE_STDCALL(DirectSoundCreate, 3) {
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    Start();
    if (!g_ds) {
        AuditExports();
        g_ds = mem::AllocSystem(0x40);
        std::memset(HostPtr(g_ds), 0, 0x40);
    }
    W32(a[1], g_ds);
    return 0;
}
HLE_STDCALL(IDirectSound_Release, 1) { return 0; }
HLE_STDCALL(DirectSoundUseFullHRTF, 0) { return 0; }
HLE_STDCALL(DirectSoundUseLightHRTF, 0) { return 0; }
HLE_STDCALL(IDirectSound_GetSpeakerConfig, 2) {
    W32(a[1], 0);  // DSSPEAKER_STEREO
    return 0;
}
// (this, effect, offset, data, size, flags): writes the effect's state
HLE_STDCALL(IDirectSound_SetEffectData, 6) {
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    uint32_t state = EffectState(a[1], a[2], a[4]);
    if (!state || !a[3]) return kInvalidCall;
    std::memcpy(HostPtr(state + a[2]), HostPtr(a[3]), a[4]);
    return 0;
}
HLE_STDCALL(IDirectSound_EnableHeadphones, 2) { return 0; }
// (this, mix bin, headroom)
HLE_STDCALL(IDirectSound_SetMixBinHeadroom, 3) {
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    if (a[1] < kBins) g_bin_headroom[a[1]] = a[2] & 7;
    return 0;
}
HLE_STDCALL(IDirectSound_CommitDeferredSettings, 1) { return 0; }
HLE_STDCALL(IDirectSound_SetDopplerFactor, 3) { return 0; }
HLE_STDCALL(IDirectSound_SetRolloffFactor, 3) { return 0; }
HLE_STDCALL(IDirectSound_SetDistanceFactor, 3) { return 0; }
HLE_STDCALL(IDirectSound_SetVelocity, 5) { return 0; }
// (this, DSI3DL2LISTENER, apply): room, room HF, reflections and reverb are integers
HLE_STDCALL(IDirectSound_SetI3DL2Listener, 3) {
    float p[12];
    for (int i = 0; i < 12; i++) {
        uint32_t v = R32(a[1] + i * 4);
        bool integer = i < 2 || i == 5 || i == 7;
        p[i] = integer ? float(int32_t(v)) : F32(v);
    }
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    dsp::SetListener(p);
    return 0;
}
HLE_STDCALL(IDirectSound_SetPosition, 5) {
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    for (int i = 0; i < 3; i++) g_listener[i] = F32(a[1 + i]);
    return 0;
}
HLE_STDCALL(IDirectSound_SetOrientation, 8) {
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    for (int i = 0; i < 3; i++) {
        g_front[i] = F32(a[1 + i]);
        g_top[i] = F32(a[4 + i]);
    }
    return 0;
}
HLE_STDCALL(DirectSoundDoWork, 0) {
    g_pumped = NowMs();
    std::vector<Done> done;
    {
        std::lock_guard<std::recursive_mutex> lock(g_lock);
        done = TakeDone();
    }
    Run(ctx, done);
    return 0;
}
// starts together every voice played or unpaused with the synch playback flag
HLE_STDCALL(IDirectSound_SynchPlayback, 1) {
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    for (auto& [obj, v] : g_voices) v.sync = false;
    return 0;
}

// The descriptor keeps the image's effect list so the title finds its indices. State segments hold the image's plain
// state, which the host effects read (xdk/dsp_image.cpp); code, Y memory and scratch point at zeroed memory.
// loc: DSEFFECTIMAGELOC, the I3DL2 reverb's index first
static uint32_t EffectsDesc(const std::vector<uint8_t>& img, const char* name, uint32_t loc) {
    constexpr int kStateSegment = 1;
    XDK_REQUIRE("dsound", XDK_KEY(EffectsImage_Skip0), XDK_KEY(EffectsImage_Skip1), XDK_KEY(EffectsImage_Desc));
    auto u32 = [&](size_t o) { uint32_t v = 0; if (o + 4 <= img.size()) std::memcpy(&v, &img[o], 4); return v; };
    size_t t = XDK_EffectsImage_Desc + size_t(u32(XDK_EffectsImage_Skip0) + u32(XDK_EffectsImage_Skip1)) * 4;
    uint32_t count = std::min<uint32_t>(u32(t), 64);
    LOGI("dsound: effects image %s, %u effects", name, count);
    uint32_t desc = mem::AllocSystem(8 + std::max(count, 1u) * 32);
    W32(desc, count);
    W32(desc + 4, u32(t + 4));
    std::vector<Segment> states;
    for (uint32_t i = 0; i < count; i++) {
        size_t m = t + 8 + i * 32;
        uint32_t d = desc + 8 + i * 32;
        for (int k = 0; k < 4; k++) {
            uint32_t size = u32(m + k * 8 + 4);
            uint32_t seg = mem::AllocSystem(std::max(size, 0x40u));
            std::memset(HostPtr(seg), 0, std::max(size, 0x40u));
            uint32_t at = u32(m + k * 8);
            bool inside = at <= img.size() && size <= img.size() - at;
            if (k == kStateSegment && inside) std::memcpy(HostPtr(seg), img.data() + at, size);
            if (k == kStateSegment) states.push_back({seg, size});
            W32(d + k * 8, seg);
            W32(d + k * 8 + 4, size);
        }
    }
    int32_t reverb = loc ? int32_t(R32(loc)) : -1;
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    g_effect_states = states;
    std::vector<uint32_t> addresses;
    for (const Segment& s : states) addresses.push_back(s.at);
    dsp::Load(img, t, addresses, reverb);
    return desc;
}

HLE_STDCALL(XAudioDownloadEffectsImage, 4) {
    std::string name = ReadCString(a[0]);
    std::vector<uint8_t> img;
    if (a[2] & 1) {
        for (auto& sec : g_image->sections)
            if (sec.name == name) img.assign(static_cast<uint8_t*>(HostPtr(sec.va)), static_cast<uint8_t*>(HostPtr(sec.va)) + sec.vsize);
    } else {
        ReadGameFile(name, img);
    }
    uint32_t desc = EffectsDesc(img, name.c_str(), a[1]);
    if (a[3]) W32(a[3], desc);
    return 0;
}

// (this, image, size, location, descriptor out): the title loaded the image itself
HLE_STDCALL(IDirectSound_DownloadEffectsImage, 5) {
    std::vector<uint8_t> img(static_cast<uint8_t*>(HostPtr(a[1])), static_cast<uint8_t*>(HostPtr(a[1])) + a[2]);
    uint32_t desc = EffectsDesc(img, "from memory", a[3]);
    if (a[4]) W32(a[4], desc);
    return 0;
}
// (this, effect, offset, data, size): reads the effect's state
HLE_STDCALL(IDirectSound_GetEffectData, 5) {
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    uint32_t state = EffectState(a[1], a[2], a[4]);
    if (!state || !a[3]) return kInvalidCall;
    std::memcpy(HostPtr(a[3]), HostPtr(state + a[2]), a[4]);
    return 0;
}
HLE_STDCALL(IDirectSound_CommitEffectData, 1) { return 0; }
// (this, DSOUTPUTLEVELS out, reset peaks): 16 dwords of meters, silent
HLE_STDCALL(IDirectSound_GetOutputLevels, 3) {
    if (a[1]) std::memset(HostPtr(a[1]), 0, 64);
    return 0;
}

// buffers

HLE_STDCALL(DirectSoundCreateBuffer, 2) { return NewBuffer(a[0], a[1]); }
HLE_STDCALL(IDirectSound_CreateSoundBuffer, 4) { return NewBuffer(a[1], a[2]); }

#define BUFFER(name, nargs)                                 \
    static uint32_t buf_##name(Voice& v, const Args& a);    \
    HLE_STDCALL(IDirectSoundBuffer_##name, nargs) {         \
        std::lock_guard<std::recursive_mutex> lock(g_lock); \
        Voice* v = Find(a[0]);                              \
        return v ? buf_##name(*v, a) : 0x80004005u;         \
    }                                                       \
    static uint32_t buf_##name([[maybe_unused]] Voice& v, [[maybe_unused]] const Args& a)

BUFFER(Release, 1) {
    if (--v.refs > 0) return uint32_t(v.refs);
    if (v.mixin()) {
        StopFeedersOf(v.obj);
        // The mix-in is gone; clear stale links so the remaining voices still form a valid snapshot.
        for (auto& [obj, o] : g_voices)
            if (o.output == v.obj) o.output = 0;
    }
    if (v.owned) mem::FreeContiguous(v.owned);
    uint32_t obj = v.obj;
    g_voices.erase(obj);
    mem::FreeSystem(obj);
    return 0;
}
BUFFER(Unlock, 5) { return 0; }
BUFFER(SetBufferData, 3) {
    if (a[1] == v.data && a[2] == v.bytes) return 0;
    // the library frees its own memory, and makes it again for a size with no data
    if (v.owned && v.owned != a[1]) {
        mem::FreeContiguous(v.owned);
        v.owned = 0;
    }
    v.data = a[1];
    if (!a[1] && a[2]) v.data = v.owned = mem::AllocContiguous(a[2], 0, 0xFFFFFFFF, 4);
    v.bytes = v.play_len = v.loop_len = a[2];
    v.play_start = v.loop_start = 0;
    v.pos = 0;
    ForgetBlocks(v);
    if (AudioWatchActive()) {
        v.silence_gen = 0;
        int n = g_watch_data_logs.fetch_add(1, std::memory_order_relaxed);
        if (n < 40)
            LOGR("dsound: SetBufferData obj=%08X ptr=%08X bytes=%u play=%d (watch #%d)", v.obj, v.data, v.bytes,
                 v.playing ? 1 : 0, n);
    }
    return 0;
}
BUFFER(Play, 4) {
    v.has_gain = false;  // a new sound does not ramp from the last one's levels
    v.playing = true;
    v.looping = a[3] & 1;
    v.eg_release_left = 0;
    if (a[3] & 2) v.pos = 0;
    v.sync = a[3] & 4;
    TouchVoice(v);
    if (v.output) TouchMixinFeeders(v.output);
    if (v.looping) StopSiblingMixinLoopers(v);
    if (AudioWatchActive()) {
        uint32_t gen = g_silence_gen.load(std::memory_order_relaxed);
        int n = g_watch_play_logs.fetch_add(1, std::memory_order_relaxed);
        if (n < 80)
            LOGR("dsound: Play obj=%08X flags=%X bytes=%u vol=%.3f pos=%.0f loop=%d sync=%d tagged=%u%s (watch #%d)",
                 v.obj, a[3], v.bytes, v.volume, v.pos, v.looping ? 1 : 0, v.sync ? 1 : 0, v.silence_gen,
                 (v.silence_gen && v.silence_gen == gen) ? " RESURRECT" : "", n);
    }
    return 0;
}

BUFFER(Stop, 1) {
    if (WatchTake(g_watch_stop_logs, 120, v) || (AudioWatchActive() && WatchInteresting(v))) {
        int n = g_watch_stop_logs.load(std::memory_order_relaxed);
        LOGR("dsound: Stop obj=%08X was_play=%d loop=%d pos=%.0f (watch #%d)", v.obj, v.playing ? 1 : 0,
             v.looping ? 1 : 0, v.pos, n);
    }
    v.playing = false;
    v.looping = false;
    v.eg_release_left = 0;
    if (v.mixin()) StopFeedersOf(v.obj);
    return 0;
}
// (this, time low, time high, flags): stops now, the release envelope is not reproduced
BUFFER(StopEx, 4) {
    if (WatchTake(g_watch_stop_logs, 120, v) || (AudioWatchActive() && WatchInteresting(v))) {
        int n = g_watch_stop_logs.load(std::memory_order_relaxed);
        LOGR("dsound: StopEx obj=%08X was_play=%d loop=%d pos=%.0f (watch #%d)", v.obj, v.playing ? 1 : 0,
             v.looping ? 1 : 0, v.pos, n);
    }
    v.playing = false;
    v.looping = false;
    v.eg_release_left = 0;
    if (v.mixin()) StopFeedersOf(v.obj);
    return 0;
}
// (this, flags): 0 resumes, 1 pauses, 2 holds until IDirectSound_SynchPlayback
BUFFER(Pause, 2) {
    if (WatchTake(g_watch_pause_logs, 120, v) || (AudioWatchActive() && WatchInteresting(v))) {
        int n = g_watch_pause_logs.load(std::memory_order_relaxed);
        LOGR("dsound: Pause obj=%08X flags=%u play=%d loop=%d pos=%.0f tagged=%u (watch #%d)", v.obj, a[1],
             v.playing ? 1 : 0, v.looping ? 1 : 0, v.pos, v.silence_gen, n);
    }
    v.paused = a[1] == 1;
    v.sync = a[1] == 2;
    // XACT PAUSENOACTIVATE on a looping mixin feeder — treat as stop so the bed cannot resume alone.
    if (a[1] == 1 && v.playing && v.looping && !v.stream && v.output) {
        v.playing = false;
        v.looping = false;
        v.eg_release_left = 0;
        v.paused = false;
        LOGR("dsound: Pause→stop looping feeder obj=%08X out=%08X", v.obj, v.output);
    }
    return 0;
}
// Full EG curves are not modelled; a SetEG on an active loop starts a short soft stop (XACT release).
BUFFER(SetEG, 2) {
    if (v.playing && v.looping && !v.stream) {
        HardStopLoop(v, "SetEG");
    } else if (WatchTake(g_watch_eg_logs, 80, v) || (AudioWatchActive() && WatchInteresting(v))) {
        int n = g_watch_eg_logs.load(std::memory_order_relaxed);
        LOGR("dsound: SetEG obj=%08X eg=%08X play=%d loop=%d vol=%.3f (watch #%d)", v.obj, a[1],
             v.playing ? 1 : 0, v.looping ? 1 : 0, v.volume, n);
    }
    return 0;
}
// (this, start, length) in bytes, 0 length plays to the end. The loop becomes the whole region.
BUFFER(SetPlayRegion, 3) {
    if (a[1] > v.bytes || a[2] > v.bytes - a[1]) return 0x88780032u;  // DSERR_INVALIDCALL
    v.play_start = a[1];
    v.play_len = v.loop_len = a[2] ? a[2] : v.bytes - a[1];
    v.loop_start = 0;
    v.pos = 0;
    ForgetBlocks(v);
    return 0;
}
BUFFER(SetLoopRegion, 3) {
    if (a[1] > v.play_len || a[2] > v.play_len - a[1]) return 0x88780032u;
    v.loop_start = a[1];
    v.loop_len = a[2] ? a[2] : v.play_len - a[1];
    return 0;
}
BUFFER(GetStatus, 2) {
    W32(a[1], (v.playing ? 1u : 0u) | (v.playing && v.looping ? 4u : 0u));  // DSBSTATUS_PLAYING, DSBSTATUS_LOOPING
    return 0;
}
BUFFER(GetCurrentPosition, 3) {
    uint32_t p = BytesOf(v, uint32_t(v.pos));
    if (a[1]) W32(a[1], p);
    if (a[2]) W32(a[2], v.play_len ? (p + BytesOf(v, 64 * 4)) % v.play_len : 0);
    return 0;
}
BUFFER(SetCurrentPosition, 2) {
    v.pos = FramesOf(v, a[1]);
    return 0;
}
BUFFER(Lock, 8) {
    uint32_t off = a[1], n = a[2];
    if (a[7] & 1) n = v.bytes;  // DSBLOCK_ENTIREBUFFER
    if (!v.bytes) return 0x80004005u;  // E_FAIL
    off %= v.bytes;
    uint32_t first = std::min(n, v.bytes - off);
    W32(a[3], v.data + off);
    W32(a[4], first);
    if (a[5]) W32(a[5], n > first ? v.data : 0);
    if (a[6]) W32(a[6], n > first ? n - first : 0);
    return 0;
}
BUFFER(SetVolume, 2) {
    int32_t prev_mb = v.volume_mb;
    v.volume_mb = int32_t(a[1]);
    v.volume = Db(v.volume_mb);
    TouchVoice(v);
    if (v.mixin()) TouchMixinFeeders(v.obj);
    // Title often mutes a looping feeder instead of Stop — treat floor silence as a release.
    if (v.playing && v.looping && !v.stream && v.volume_mb <= -10000 && prev_mb > -10000)
        HardStopLoop(v, "SetVolume mute");

    if (WatchTake(g_watch_vol_logs, 120, v) || (AudioWatchActive() && WatchInteresting(v) && prev_mb != v.volume_mb)) {
        int n = g_watch_vol_logs.load(std::memory_order_relaxed);
        LOGR("dsound: SetVolume obj=%08X mb=%d->%d vol=%.3f play=%d loop=%d (watch #%d)", v.obj, prev_mb,
             v.volume_mb, v.volume, v.playing ? 1 : 0, v.looping ? 1 : 0, n);
    }
    return 0;
}
BUFFER(SetFrequency, 2) {
    v.freq = a[1];
    return 0;
}
BUFFER(SetFilter, 2) { return 0; }
BUFFER(SetHeadroom, 2) {
    v.headroom = Db(-int32_t(a[1]));
    return 0;
}
BUFFER(SetMixBinVolumes, 2) {
    SetBinVolumes(v, a[1]);
    if (WatchTake(g_watch_mix_logs, 80, v) || (AudioWatchActive() && WatchInteresting(v))) {
        int n = g_watch_mix_logs.load(std::memory_order_relaxed);
        LOGR("dsound: SetMixBinVolumes obj=%08X bins=%08X play=%d loop=%d vol=%.3f (watch #%d)", v.obj, a[1],
             v.playing ? 1 : 0, v.looping ? 1 : 0, v.volume, n);
    }
    return 0;
}
BUFFER(SetMixBins, 2) {
    SetBins(v, a[1]);
    if (WatchTake(g_watch_mix_logs, 80, v) || (AudioWatchActive() && WatchInteresting(v))) {
        int n = g_watch_mix_logs.load(std::memory_order_relaxed);
        LOGR("dsound: SetMixBins obj=%08X bins=%08X play=%d loop=%d (watch #%d)", v.obj, a[1], v.playing ? 1 : 0,
             v.looping ? 1 : 0, n);
    }
    return 0;
}
BUFFER(SetMaxDistance, 3) {
    v.max_dist = F32(a[1]);
    if (WatchTake(g_watch_pos_logs, 80, v) || (AudioWatchActive() && WatchInteresting(v))) {
        int n = g_watch_pos_logs.load(std::memory_order_relaxed);
        LOGR("dsound: SetMaxDistance obj=%08X max=%.1f play=%d loop=%d (watch #%d)", v.obj, v.max_dist,
             v.playing ? 1 : 0, v.looping ? 1 : 0, n);
    }
    return 0;
}
BUFFER(SetMinDistance, 3) {
    v.min_dist = F32(a[1]);
    if (WatchTake(g_watch_pos_logs, 80, v) || (AudioWatchActive() && WatchInteresting(v))) {
        int n = g_watch_pos_logs.load(std::memory_order_relaxed);
        LOGR("dsound: SetMinDistance obj=%08X min=%.1f play=%d loop=%d (watch #%d)", v.obj, v.min_dist,
             v.playing ? 1 : 0, v.looping ? 1 : 0, n);
    }
    return 0;
}
BUFFER(SetPosition, 5) {
    for (int i = 0; i < 3; i++) v.p[i] = F32(a[1 + i]);
    v.is3d = true;
    TouchVoice(v);
    if (v.mixin()) TouchMixinFeeders(v.obj);
    if (WatchTake(g_watch_pos_logs, 120, v) || (AudioWatchActive() && WatchInteresting(v))) {
        int n = g_watch_pos_logs.load(std::memory_order_relaxed);
        LOGR("dsound: SetPosition obj=%08X p=(%.1f,%.1f,%.1f) play=%d loop=%d vol=%.3f (watch #%d)", v.obj, v.p[0],
             v.p[1], v.p[2], v.playing ? 1 : 0, v.looping ? 1 : 0, v.volume, n);
    }
    return 0;
}
BUFFER(SetVelocity, 5) { return 0; }
BUFFER(SetI3DL2Source, 3) { return 0; }
// (this, DS3DBUFFER, apply): position at +4, distances at +0x34 and +0x38, mode at +0x3C
BUFFER(SetAllParameters, 3) {
    for (int i = 0; i < 3; i++) v.p[i] = F32(R32(a[1] + 4 + i * 4));
    v.min_dist = F32(R32(a[1] + 0x34));
    v.max_dist = F32(R32(a[1] + 0x38));
    v.mode = R32(a[1] + 0x3C);
    v.is3d = true;
    TouchVoice(v);
    if (v.mixin()) TouchMixinFeeders(v.obj);
    if (WatchTake(g_watch_pos_logs, 120, v) || (AudioWatchActive() && WatchInteresting(v))) {
        int n = g_watch_pos_logs.load(std::memory_order_relaxed);
        LOGR("dsound: SetAllParameters obj=%08X p=(%.1f,%.1f,%.1f) min=%.1f max=%.1f mode=%u play=%d loop=%d "
             "(watch #%d)",
             v.obj, v.p[0], v.p[1], v.p[2], v.min_dist, v.max_dist, v.mode, v.playing ? 1 : 0, v.looping ? 1 : 0, n);
    }
    return 0;
}
// (this, points, count, apply)
BUFFER(SetRolloffCurve, 4) {
    v.curve.clear();
    for (uint32_t i = 0; a[1] && i < std::min<uint32_t>(a[2], 64); i++) v.curve.push_back(F32(R32(a[1] + i * 4)));
    return 0;
}
BUFFER(SetOutputBuffer, 2) {
    ConnectOutput(v, a[1]);
    if (WatchTake(g_watch_out_logs, 80, v) || (AudioWatchActive() && WatchInteresting(v))) {
        int n = g_watch_out_logs.load(std::memory_order_relaxed);
        LOGR("dsound: SetOutputBuffer obj=%08X out=%08X play=%d loop=%d (watch #%d)", v.obj, a[1],
             v.playing ? 1 : 0, v.looping ? 1 : 0, n);
    }
    return 0;
}
BUFFER(SetFormat, 2) {
    ReadFormat(v, a[1]);
    v.freq = 0;
    ForgetBlocks(v);
    return 0;
}

// streams, the object carries the XDK's own vtable

HLE_STDCALL(DirectSoundCreateStream, 2) {
    XDK_REQUIRE("dsound", XDK_KEY(CDirectSoundStream_Vtable), XDK_KEY(CDirectSoundStream_Vtable2),
                XDK_DATA(DSound_StreamVtable), XDK_DATA(DSound_StreamVtable2));
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    Start();
    uint32_t desc = a[0];
    uint32_t obj = mem::AllocSystem(0x80);
    std::memset(HostPtr(obj), 0, 0x80);
    W32(obj + XDK_CDirectSoundStream_Vtable, kStreamVtable);
    W32(obj + XDK_CDirectSoundStream_Vtable2, kStreamVtable2);
    Voice& v = g_voices[obj];
    v.obj = obj;
    v.stream = true;
    uint32_t flags = R32(desc);
    v.max_packets = std::max<uint32_t>(R32(desc + 4), 1);
    ReadFormat(v, R32(desc + 8));
    v.callback = R32(desc + 12);
    v.context = R32(desc + 16);
    SetBins(v, R32(desc + 20));
    v.is3d = flags & 0x10;  // DSBCAPS_CTRL3D
    v.headroom = DefaultHeadroom(flags);
    W32(a[1], obj);
    return 0;
}

#define STREAM(name, nargs)                                     \
    static uint32_t str_##name(Voice& v, const Args& a);        \
    HLE_STDCALL(CDirectSoundStream_##name, nargs) {             \
        uint32_t r;                                             \
        std::vector<Done> flushed;                              \
        {                                                       \
            std::lock_guard<std::recursive_mutex> lock(g_lock); \
            Voice* v = Find(a[0]);                              \
            r = v ? str_##name(*v, a) : 0x80004005u;            \
            flushed.swap(t_flushed);                            \
        }                                                       \
        Run(ctx, flushed);                                      \
        return r;                                               \
    }                                                           \
    static uint32_t str_##name([[maybe_unused]] Voice& v, [[maybe_unused]] const Args& a)

STREAM(AddRef, 1) { return uint32_t(++v.refs); }
STREAM(SetFormat, 2) {
    FlushStream(v);
    ReadFormat(v, a[1]);
    v.freq = 0;  // the XDK sets the pitch back to the new format's own rate
    ForgetBlocks(v);
    return 0;
}
STREAM(Release, 1) {
    if (--v.refs > 0) return uint32_t(v.refs);
    FlushStream(v);
    uint32_t obj = v.obj;
    g_voices.erase(obj);
    mem::FreeSystem(obj);
    return 0;
}
STREAM(GetInfo, 2) {
    uint32_t info = a[1];
    W32(info, 0x3);  // fixed sample size, fixed packet alignment
    W32(info + 4, v.tag == kFormatXboxAdpcm ? kAdpcmBlockBytes * v.channels : v.align);
    W32(info + 8, 0);
    W32(info + 12, 0);
    return 0;
}
STREAM(GetStatus, 2) {
    W32(a[1], v.packets.size() < v.max_packets ? 1u : 0u);  // XMEDIASTATUS_ACCEPT_INPUT
    return 0;
}
STREAM(Process, 3) {
    uint32_t in = a[1];
    if (!in) return 0;
    Packet pk{R32(in), R32(in + 4), R32(in + 8), R32(in + 12), R32(in + 16)};
    // Movie just ended/skipped: acknowledge packets but do not mix them (stops Bink audio bleed).
    if (SilenceActive()) {
        if (pk.completed_ptr) W32(pk.completed_ptr, 1);
        if (pk.status_ptr) W32(pk.status_ptr, kFlushed);
        return 0;
    }
    if (pk.completed_ptr) W32(pk.completed_ptr, 0);
    if (pk.status_ptr) W32(pk.status_ptr, kPacketPending);
    v.packets.push_back(pk);
    if (!v.active) v.has_gain = false;  // after going quiet a stream starts its levels fresh
    v.active = true;
    v.ending = false;
    return 0;
}
STREAM(Discontinuity, 1) {
    if (!v.packets.empty()) v.ending = true;
    else if (v.active) FlushStream(v);
    return 0;
}
STREAM(Flush, 1) {
    FlushStream(v);
    return 0;
}
// (this, time low, time high, flags). 0 flushes now. Else async stop: hold until Pause(0).
// XACT Stop → FlushEx then later Pause(0) for the next cue. Late Process after skip must not
// restart the old cue (Antriksh/XBERecomp cutscene-audio fix — same rules, our mixer).
STREAM(FlushEx, 4) {
    uint32_t flags = a[3];
    if (!flags) {
        FlushStream(v);
        return 0;
    }
    bool live = Live(v);
    // Envelope release (flag 4) not modelled yet — still hold + async flush like a hard stop.
    v.hold = true;
    if ((flags & 4) && !live) return 0;
    v.flushing = true;
    if (AudioWatchActive()) {
        int n = g_watch_stop_logs.fetch_add(1, std::memory_order_relaxed);
        if (n < 40)
            LOGR("dsound: FlushEx async obj=%08X flags=%u live=%d hold=1 flushing=1 pkts=%zu (watch #%d)", v.obj,
                 flags, live ? 1 : 0, v.packets.size(), n);
    }
    return 0;
}
// (this, mode): 0 resume (clears hold), 1 pause, 2 sync, 3 PAUSENOACTIVATE
STREAM(Pause, 2) {
    if (AudioWatchActive()) {
        int n = g_watch_pause_logs.fetch_add(1, std::memory_order_relaxed);
        if (n < 80)
            LOGR("dsound: StreamPause obj=%08X flags=%u pkts=%zu hold=%d flush=%d (watch #%d)", v.obj, a[1],
                 v.packets.size(), v.hold ? 1 : 0, v.flushing ? 1 : 0, n);
    }
    switch (a[1]) {
        case 0:
            v.hold = v.paused = v.sync = false;
            break;
        case 1:
            v.paused = true;
            v.sync = false;
            break;
        case 2:
            v.sync = true;
            v.paused = false;
            break;
        case 3:
            if (Live(v)) {
                v.paused = v.sync = false;
            } else {
                v.hold = true;
            }
            break;
        default:
            return 0x80004005u;
    }
    return 0;
}
STREAM(SetVolume, 2) {
    v.volume_mb = int32_t(a[1]);
    v.volume = Db(v.volume_mb);
    return 0;
}
STREAM(SetFrequency, 2) {
    v.freq = a[1];
    return 0;
}
STREAM(SetFilter, 2) { return 0; }
// the library's own writes voice registers a host stream does not have; envelopes are not played
HLE_STDCALL(IDirectSoundStream_SetEG, 2) { return 0; }
STREAM(SetHeadroom, 2) {
    v.headroom = Db(-int32_t(a[1]));
    return 0;
}
STREAM(SetMixBinVolumes, 2) {
    SetBinVolumes(v, a[1]);
    return 0;
}
STREAM(SetMixBins, 2) {
    SetBins(v, a[1]);
    return 0;
}
STREAM(SetMaxDistance, 3) {
    v.max_dist = F32(a[1]);
    return 0;
}
STREAM(SetMinDistance, 3) {
    v.min_dist = F32(a[1]);
    return 0;
}
STREAM(SetPosition, 5) {
    for (int i = 0; i < 3; i++) v.p[i] = F32(a[1 + i]);
    return 0;
}
STREAM(SetVelocity, 5) { return 0; }
STREAM(SetI3DL2Source, 3) { return 0; }

// After a skipped Bink movie the title may leave stream packets queued; streams mix without
// DSBSTATUS_PLAYING, so audio keeps playing under gameplay until the queue drains.
namespace xdk {
// M1/M2 worker lifecycle: the pump parks at HostPausePoint and unwinds on load abort. Reset clears the stale started
// flag after WaitUnwound; RestartPumpAfterLoad is exposed for M3 (audio output state is not restored yet).
void DirectSoundResetPumpForRestore() { g_pump_started.store(false, std::memory_order_release); }
bool DirectSoundRestartPumpAfterLoad() {
    StartPumpWorker();
    return g_pump_started.load(std::memory_order_acquire);
}

void DirectSoundSilenceAll() {
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    uint32_t gen = g_silence_gen.fetch_add(1, std::memory_order_relaxed) + 1;
    LogCensus("SilenceAll-before", gen);
    size_t n = g_voices.size(), streams = 0, stopped = 0, with_data = 0;
    for (auto& [obj, v] : g_voices) {
        // Hard stop + rewind. Pausing left mid-cue buffers that Pause(0) resumed as
        // cutscene "character presentation" music under the tutorial (65 buffers, 0 streams).
        bool live = v.playing || v.active || (v.stream && !v.packets.empty());
        if (v.stream) {
            FlushStream(v);
            streams++;
        }
        if (live || v.playing) stopped++;
        if (v.data && v.bytes) with_data++;
        v.playing = false;
        v.looping = false;
        v.eg_release_left = 0;
        v.paused = false;
        v.sync = false;
        v.pos = 0;
        v.silence_gen = gen;  // Play on these = cutscene buffer resurrect
        ForgetBlocks(v);
        Deactivate(v);
        (void)obj;
    }
    ArmSilence(std::chrono::milliseconds(2000));
    ArmAudioWatch(std::chrono::milliseconds(20000));
    LOGR("dsound: SilenceAll voices=%zu streams=%zu stopped=%zu with_data=%zu gen=%u (hard stop, not pause)", n,
         streams, stopped, with_data, gen);
    LogCensus("SilenceAll-after", gen);
}

void DirectSoundArmAudioWatch(uint32_t ms) {
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    if (ms < 1000) ms = 1000;
    if (ms > 300000) ms = 300000;
    ArmAudioWatch(std::chrono::milliseconds(ms));
    uint32_t gen = g_silence_gen.load(std::memory_order_relaxed);
    LOGR("dsound: AudioWatch armed %ums (Play/Stop/Pause/Vol/EG/Pos/3D/Mix + mix-loop)", ms);
    LogCensus("AudioWatch-arm", gen);
}

void DirectSoundWindDownPlacedLoops() {
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    WindDownPlacedLoopsLocked();
}

void DirectSoundSetOutputBuffer(uint32_t voice, uint32_t mixin) {
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    Voice* v = Find(voice);
    if (!v) return;
    ConnectOutput(*v, mixin);
    if (WatchTake(g_watch_out_logs, 80, *v) || (AudioWatchActive() && WatchInteresting(*v))) {
        int n = g_watch_out_logs.load(std::memory_order_relaxed);
        LOGR("dsound: SetOutputBuffer(host) obj=%08X out=%08X play=%d loop=%d (watch #%d)", v->obj, mixin,
             v->playing ? 1 : 0, v->looping ? 1 : 0, n);
    }
}

void DirectSoundSet3DVoiceData(uint32_t voice, uint32_t data) {
    static const struct {
        uint32_t flag, first, count;
    } kFields[] = {{0x01, kVdDistance, 1}, {0x02, kVdCone, 1},    {0x04, kVdFront, 2}, {0x08, kVdFrontOnly, 2},
                   {0x10, kVdAll, 2},       {0x20, kVdDoppler, 1}, {kDirectionFlag, kVdAzimuth, 2},
                   {0x80, kVdFilter, 2}};
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    Voice* v = Find(voice);
    if (!v || !data) return;
    uint32_t flags = R32(data) & 0xFF;
    for (const auto& f : kFields) {
        if (!(flags & f.flag)) continue;
        for (uint32_t k = 0; k < f.count; k++) v->voice_data[f.first + k] = int32_t(R32(data + (f.first + k) * 4));
    }
    if (flags & kDirectionFlag) v->has_direction = true;
    TouchVoice(*v);
    if (v->mixin()) TouchMixinFeeders(v->obj);
    if (WatchTake(g_watch_3d_logs, 120, *v) || (AudioWatchActive() && WatchInteresting(*v))) {
        int n = g_watch_3d_logs.load(std::memory_order_relaxed);
        float vd = VoiceDataScale(*v, kMultipass);
        LOGR("dsound: Set3DVoiceData obj=%08X flags=%02X dist=%d cone=%d use=%d vd=%.3f play=%d loop=%d vol=%.3f "
             "(watch #%d)",
             v->obj, flags, v->voice_data[kVdDistance], v->voice_data[kVdCone], v->use_data ? 1 : 0, vd,
             v->playing ? 1 : 0, v->looping ? 1 : 0, v->volume, n);
    }
}

void DirectSoundUse3DVoiceData(uint32_t voice, bool use) {
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    Voice* v = Find(voice);
    if (!v) return;
    v->use_data = use;
    TouchVoice(*v);
    if (v->mixin()) TouchMixinFeeders(v->obj);
    if (WatchTake(g_watch_3d_logs, 120, *v) || (AudioWatchActive() && WatchInteresting(*v))) {
        int n = g_watch_3d_logs.load(std::memory_order_relaxed);
        LOGR("dsound: Use3DVoiceData obj=%08X use=%d play=%d loop=%d vol=%.3f (watch #%d)", v->obj, use ? 1 : 0,
             v->playing ? 1 : 0, v->looping ? 1 : 0, v->volume, n);
    }
}

void DirectSoundSetPitch(uint32_t voice, int32_t pitch) {
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    if (Voice* v = Find(voice)) v->freq = uint32_t(std::lround(48000.0 * std::exp2(pitch / 4096.0)));
}

void DirectSoundGetVoiceProperties(uint32_t voice, uint32_t props) {
    constexpr uint32_t kSize = 92;
    constexpr uint32_t kPairs = 8;
    if (!props) return;
    std::memset(HostPtr(props), 0, kSize);
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    Voice* v = Find(voice);
    if (!v) return;
    W32(props, v->nbins);
    for (uint32_t i = 0; i < kPairs; i++) {
        bool used = i < v->nbins;
        W32(props + 4 + i * 8, used ? v->bin[i] : kMultipass);
        W32(props + 8 + i * 8, uint32_t(used ? v->bin_mb[v->bin[i]] : -10000));
    }
    double hz = v->freq ? v->freq : v->rate;
    W32(props + 0x44, uint32_t(int32_t(std::lround(4096.0 * std::log2(std::max(hz, 1.0) / 48000.0)))));
    W32(props + 0x48, uint32_t(v->volume_mb));
}

// M3 DirectSound state: voices, pending callbacks, listener/headroom/effect segments and DSP state.
namespace {

constexpr uint32_t kDsoundStateFormat = 0x44534E44u;  // "DSND"
constexpr uint32_t kDsoundStateVersion = 1;
constexpr uint32_t kAudioChunkFormat = 1;
constexpr uint32_t kDsoundMaxVoices = 65536;
constexpr uint32_t kDsoundMaxPackets = 65536;
constexpr uint32_t kDsoundMaxInput = 1u << 20;
constexpr uint32_t kDsoundMaxCurve = 64;
constexpr uint32_t kDsoundMaxDone = 65536;
constexpr uint32_t kDsoundMaxSegments = 65536;

struct DsoundSavedState {
    std::map<uint32_t, Voice> voices;
    std::deque<Done> done;
    float listener[3] = {};
    float front[3] = {0, 0, 1};
    float top[3] = {0, 1, 0};
    uint32_t silence_gen = 0;
    uint8_t bin_headroom[kBins] = {};
    int64_t pumped = 0;
    std::vector<Segment> effect_states;
};

void WriteAudioPart(state::SnapshotWriter& w, const std::function<void(state::SnapshotWriter&)>& fn) {
    state::SnapshotWriter tw(0, {});
    tw.BeginChunk(state::SnapshotChunkId('A', 'P', 'R', 'T'));
    fn(tw);
    tw.EndChunk();
    state::Snapshot tmp = tw.Finish(state::Identity{}, state::AbiFingerprint{}, 1);
    const auto& data = tmp.chunks.front().data;
    w.U32(uint32_t(data.size()));
    if (!data.empty()) w.Raw(data.data(), data.size());
}

bool ReadAudioPart(state::SnapshotReader& r, state::SnapshotReader& sub, std::string* error) {
    uint32_t len = r.U32();
    if (len > r.Remaining()) {
        if (error) *error = "AUDIO chunk part length exceeds chunk";
        return false;
    }
    sub = r.Sub(len);
    return true;
}

bool ReadFinite(state::SnapshotReader& r, float& f, const char* what, std::string* error) {
    r.Raw(&f, 4);
    if (!std::isfinite(f)) {
        if (error) *error = std::string("DirectSound state has a non-finite ") + what;
        return false;
    }
    return true;
}

void WriteVoice(state::SnapshotWriter& w, const Voice& v) {
    w.U32(v.obj);
    w.U8(v.stream ? 1 : 0);
    w.I32(v.refs);
    w.U32(v.caps);
    w.U16(v.tag);
    w.U16(v.channels);
    w.U16(v.bits);
    w.U16(v.align);
    w.U32(v.rate);
    w.U32(v.data);
    w.U32(v.bytes);
    w.U32(v.loop_start);
    w.U32(v.loop_len);
    w.U32(v.play_start);
    w.U32(v.play_len);
    w.U32(v.owned);
    uint32_t flags = 0;
    if (v.playing) flags |= 1u << 0;
    if (v.looping) flags |= 1u << 1;
    if (v.paused) flags |= 1u << 2;
    if (v.sync) flags |= 1u << 3;
    if (v.active) flags |= 1u << 4;
    if (v.ending) flags |= 1u << 5;
    if (v.hold) flags |= 1u << 6;
    if (v.flushing) flags |= 1u << 7;
    if (v.fed) flags |= 1u << 8;
    if (v.speakers) flags |= 1u << 9;
    if (v.is3d) flags |= 1u << 10;
    if (v.use_data) flags |= 1u << 11;
    if (v.has_direction) flags |= 1u << 12;
    if (v.has_gain) flags |= 1u << 13;
    w.U32(flags);
    w.Raw(&v.pos, sizeof(v.pos));
    w.U32(v.freq);
    w.U32(v.max_packets);
    w.U32(v.callback);
    w.U32(v.context);
    w.U32(uint32_t(v.packets.size()));
    for (const Packet& p : v.packets) {
        w.U32(p.data);
        w.U32(p.size);
        w.U32(p.completed_ptr);
        w.U32(p.status_ptr);
        w.U32(p.context);
        w.U32(p.used);
    }
    w.U32(v.output);
    w.U32(uint32_t(v.input.size()));
    if (!v.input.empty()) w.Raw(v.input.data(), v.input.size() * sizeof(float));
    w.Raw(&v.send_gain, sizeof(v.send_gain));
    w.Raw(&v.volume, sizeof(v.volume));
    w.Raw(&v.headroom, sizeof(v.headroom));
    w.I32(v.volume_mb);
    w.U8(v.nbins);
    w.Raw(v.bin, sizeof(v.bin));
    w.Raw(v.bin_mb, sizeof(v.bin_mb));
    w.U32(uint32_t(v.curve.size()));
    if (!v.curve.empty()) w.Raw(v.curve.data(), v.curve.size() * sizeof(float));
    w.U32(v.mode);
    w.Raw(v.p, sizeof(v.p));
    w.Raw(&v.min_dist, sizeof(v.min_dist));
    w.Raw(&v.max_dist, sizeof(v.max_dist));
    w.Raw(v.voice_data, sizeof(v.voice_data));
    w.Raw(&v.gain, sizeof(v.gain));
    w.Raw(&v.itd, sizeof(v.itd));
    w.Raw(v.ear, sizeof(v.ear));
    w.U32(v.ear_pos);
    w.Raw(v.block, sizeof(v.block));
    w.U8(v.last);
    w.Raw(v.decoded, sizeof(v.decoded));
    w.U32(v.silence_gen);
    w.U32(v.eg_release_left);
    w.Raw(&v.touch_ms, sizeof(v.touch_ms));
}

bool ReadVoice(state::SnapshotReader& r, Voice& v, const mem::GuestMemoryMap* map, std::string* error) {
    auto fail = [&](const std::string& msg) {
        if (error) *error = msg;
        return false;
    };
    auto committed = [&](uint32_t va, uint32_t size) {
        return !map || mem::IsRangeCommitted(*map, va, size);
    };
    v = Voice{};
    v.obj = r.U32();
    uint8_t stream = r.U8();
    if (stream > 1) return fail("DirectSound voice has an invalid stream flag");
    v.stream = stream != 0;
    v.refs = r.I32();
    if (v.refs < 0) return fail("DirectSound voice has a negative reference count");
    v.caps = r.U32();
    v.tag = r.U16();
    v.channels = r.U16();
    v.bits = r.U16();
    v.align = r.U16();
    v.rate = r.U32();
    if (!ValidFormat(v.tag, v.channels, v.bits, v.align, v.rate))
        return fail("DirectSound voice format is invalid");
    v.data = r.U32();
    v.bytes = r.U32();
    v.loop_start = r.U32();
    v.loop_len = r.U32();
    v.play_start = r.U32();
    v.play_len = r.U32();
    v.owned = r.U32();
    uint32_t flags = r.U32();
    if (flags & ~0x3FFFu) return fail("DirectSound voice has invalid flags");
    v.playing = flags & (1u << 0);
    v.looping = flags & (1u << 1);
    v.paused = flags & (1u << 2);
    v.sync = flags & (1u << 3);
    v.active = flags & (1u << 4);
    v.ending = flags & (1u << 5);
    v.hold = flags & (1u << 6);
    v.flushing = flags & (1u << 7);
    v.fed = flags & (1u << 8);
    v.speakers = flags & (1u << 9);
    v.is3d = flags & (1u << 10);
    v.use_data = flags & (1u << 11);
    v.has_direction = flags & (1u << 12);
    v.has_gain = flags & (1u << 13);
    r.Raw(&v.pos, sizeof(v.pos));
    if (!std::isfinite(v.pos)) return fail("DirectSound voice position is not finite");
    v.freq = r.U32();
    v.max_packets = r.U32();
    v.callback = r.U32();
    v.context = r.U32();
    uint32_t packet_count = r.U32();
    if (packet_count > kDsoundMaxPackets) return fail("DirectSound voice packet count exceeds limit");
    for (uint32_t i = 0; i < packet_count; i++) {
        Packet p{};
        p.data = r.U32();
        p.size = r.U32();
        p.completed_ptr = r.U32();
        p.status_ptr = r.U32();
        p.context = r.U32();
        p.used = r.U32();
        if (p.size > (1u << 30)) return fail("DirectSound packet size exceeds limit");
        if (p.used > p.size) return fail("DirectSound packet used byte count exceeds its size");
        if (p.size && (!p.data || !committed(p.data, p.size)))
            return fail("DirectSound packet data is not committed in snapshot memory");
        if (p.completed_ptr && !committed(p.completed_ptr, 4))
            return fail("DirectSound packet completion pointer is not committed");
        if (p.status_ptr && !committed(p.status_ptr, 4))
            return fail("DirectSound packet status pointer is not committed");
        v.packets.push_back(p);
    }
    v.output = r.U32();
    uint32_t input_count = r.U32();
    if (input_count > kDsoundMaxInput) return fail("DirectSound voice input buffer exceeds limit");
    v.input.resize(input_count);
    if (input_count) r.Raw(v.input.data(), input_count * sizeof(float));
    for (float f : v.input)
        if (!std::isfinite(f)) return fail("DirectSound voice input has non-finite samples");
    if (!ReadFinite(r, v.send_gain, "send gain", error) || !ReadFinite(r, v.volume, "volume", error) ||
        !ReadFinite(r, v.headroom, "headroom", error))
        return false;
    v.volume_mb = r.I32();
    v.nbins = r.U8();
    if (v.nbins > 8) return fail("DirectSound voice bin count is invalid");
    r.Raw(v.bin, sizeof(v.bin));
    for (uint8_t b : v.bin)
        if (b >= kBins) return fail("DirectSound voice mix bin is out of range");
    r.Raw(v.bin_mb, sizeof(v.bin_mb));
    uint32_t curve_count = r.U32();
    if (curve_count > kDsoundMaxCurve) return fail("DirectSound voice rolloff curve exceeds limit");
    v.curve.resize(curve_count);
    if (curve_count) r.Raw(v.curve.data(), curve_count * sizeof(float));
    for (float f : v.curve)
        if (!std::isfinite(f)) return fail("DirectSound voice rolloff curve has non-finite values");
    v.mode = r.U32();
    if (v.mode > 3) return fail("DirectSound voice 3D mode is invalid");
    r.Raw(v.p, sizeof(v.p));
    for (float f : v.p)
        if (!std::isfinite(f)) return fail("DirectSound voice position is not finite");
    if (!ReadFinite(r, v.min_dist, "minimum distance", error) || !ReadFinite(r, v.max_dist, "maximum distance", error))
        return false;
    r.Raw(v.voice_data, sizeof(v.voice_data));
    r.Raw(&v.gain, sizeof(v.gain));
    for (const auto& row : v.gain.bin)
        for (float f : row)
            if (!std::isfinite(f)) return fail("DirectSound voice gain cache has non-finite values");
    if (!ReadFinite(r, v.itd, "interaural delay", error)) return false;
    r.Raw(v.ear, sizeof(v.ear));
    for (float f : v.ear)
        if (!std::isfinite(f)) return fail("DirectSound voice ear cache has non-finite values");
    v.ear_pos = r.U32();
    if (v.ear_pos >= kEarLength) return fail("DirectSound voice ear cursor is out of range");
    r.Raw(v.block, sizeof(v.block));
    for (int64_t b : v.block)
        if (b < -1) return fail("DirectSound voice ADPCM block cache is invalid");
    v.last = r.U8();
    if (v.last > 1) return fail("DirectSound voice ADPCM cache cursor is invalid");
    r.Raw(v.decoded, sizeof(v.decoded));
    v.silence_gen = r.U32();
    v.eg_release_left = r.U32();
    r.Raw(&v.touch_ms, sizeof(v.touch_ms));
    if (!v.obj || !committed(v.obj, 4)) return fail("DirectSound voice object address is not committed");
    if (map) {
        auto it = map->system_used.find(v.obj);
        if (it == map->system_used.end() || it->second < 0x40)
            return fail("DirectSound voice object is not a system allocation");
    }
    if (v.bytes) {
        if (!v.data || !committed(v.data, v.bytes))
            return fail("DirectSound voice buffer data is not committed in snapshot memory");
    } else if (v.data && !committed(v.data, 4)) {
        return fail("DirectSound voice data pointer is not committed");
    }
    if (v.owned) {
        if (!committed(v.owned, v.bytes ? v.bytes : 4))
            return fail("DirectSound voice owned buffer is not committed in snapshot memory");
        if (map) {
            auto it = map->contig_used.find(v.owned);
            if (it == map->contig_used.end() || it->second < (v.bytes ? v.bytes : 4))
                return fail("DirectSound voice owned buffer is not a contiguous allocation");
        }
    }
    if (uint64_t(v.loop_start) + v.loop_len > v.bytes || uint64_t(v.play_start) + v.play_len > v.bytes)
        return fail("DirectSound voice play/loop region is out of range");
    if (v.output && !committed(v.output, 4))
        return fail("DirectSound voice output buffer is not committed");
    if (v.callback && !dispatch::Find(v.callback))
        return fail("DirectSound voice callback is not a valid guest function entry");
    return true;
}

void WriteDsoundPart(state::SnapshotWriter& w) {
    w.U32(kDsoundStateFormat);
    w.U32(kDsoundStateVersion);
    w.U32(uint32_t(g_voices.size()));
    for (const auto& [obj, v] : g_voices) WriteVoice(w, v);
    w.U32(uint32_t(g_done.size()));
    for (const Done& d : g_done) {
        w.U32(d.voice);
        w.U32(d.callback);
        w.U32(d.context);
        w.U32(d.packet_context);
        w.U32(d.status);
    }
    w.Raw(g_listener, sizeof(g_listener));
    w.Raw(g_front, sizeof(g_front));
    w.Raw(g_top, sizeof(g_top));
    w.U32(g_silence_gen.load());
    w.Raw(g_bin_headroom, sizeof(g_bin_headroom));
    int64_t pumped = g_pumped.load();
    w.Raw(&pumped, sizeof(pumped));
    w.U32(uint32_t(g_effect_states.size()));
    for (const Segment& s : g_effect_states) {
        w.U32(s.at);
        w.U32(s.bytes);
    }
}

bool ReadDsoundPart(state::SnapshotReader& r, DsoundSavedState& s, const mem::GuestMemoryMap* map, std::string* error) {
    auto fail = [&](const std::string& msg) {
        if (error) *error = msg;
        return false;
    };
    auto committed = [&](uint32_t va, uint32_t size) {
        return !map || mem::IsRangeCommitted(*map, va, size);
    };
    try {
        if (r.U32() != kDsoundStateFormat) return fail("DirectSound state has an unsupported format");
        if (r.U32() != kDsoundStateVersion) return fail("DirectSound state has an unsupported version");
        uint32_t voice_count = r.U32();
        if (voice_count > kDsoundMaxVoices) return fail("DirectSound voice count exceeds limit");
        for (uint32_t i = 0; i < voice_count; i++) {
            Voice v;
            if (!ReadVoice(r, v, map, error)) return false;
            if (!s.voices.emplace(v.obj, std::move(v)).second)
                return fail("DirectSound state has a duplicate voice object");
        }
        uint32_t done_count = r.U32();
        if (done_count > kDsoundMaxDone) return fail("DirectSound done-callback count exceeds limit");
        for (uint32_t i = 0; i < done_count; i++) {
            Done d{};
            d.voice = r.U32();
            d.callback = r.U32();
            d.context = r.U32();
            d.packet_context = r.U32();
            d.status = r.U32();
            if (d.callback && !dispatch::Find(d.callback))
                return fail("DirectSound done callback is not a valid guest function entry");
            s.done.push_back(d);
        }
        r.Raw(s.listener, sizeof(s.listener));
        r.Raw(s.front, sizeof(s.front));
        r.Raw(s.top, sizeof(s.top));
        for (float f : s.listener)
            if (!std::isfinite(f)) return fail("DirectSound listener has non-finite values");
        for (float f : s.front)
            if (!std::isfinite(f)) return fail("DirectSound front vector has non-finite values");
        for (float f : s.top)
            if (!std::isfinite(f)) return fail("DirectSound top vector has non-finite values");
        s.silence_gen = r.U32();
        r.Raw(s.bin_headroom, sizeof(s.bin_headroom));
        for (uint8_t h : s.bin_headroom)
            if (h > 7) return fail("DirectSound mix-bin headroom is out of range");
        r.Raw(&s.pumped, sizeof(s.pumped));
        uint32_t seg_count = r.U32();
        if (seg_count > kDsoundMaxSegments) return fail("DirectSound effect segment count exceeds limit");
        for (uint32_t i = 0; i < seg_count; i++) {
            Segment seg{};
            seg.at = r.U32();
            seg.bytes = r.U32();
            if (seg.bytes && (!seg.at || !committed(seg.at, seg.bytes)))
                return fail("DirectSound effect state segment is not committed in snapshot memory");
            s.effect_states.push_back(seg);
        }
        for (const auto& [obj, v] : s.voices) {
            if (!v.output) continue;
            if (v.output == obj) return fail("DirectSound voice outputs to itself");
            auto it = s.voices.find(v.output);
            if (it == s.voices.end()) return fail("DirectSound voice output buffer is not in the snapshot");
            if (!it->second.mixin()) return fail("DirectSound voice output buffer is not a mix-in voice");
        }
        if (!r.AtEnd()) return fail("DirectSound state has trailing bytes");
        return true;
    } catch (const state::SnapshotError& e) {
        return fail(std::string("DirectSound state: ") + e.what());
    }
}

void ApplyDsoundState(DsoundSavedState&& s) {
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    g_voices = std::move(s.voices);
    g_done = std::move(s.done);
    std::memcpy(g_listener, s.listener, sizeof(g_listener));
    std::memcpy(g_front, s.front, sizeof(g_front));
    std::memcpy(g_top, s.top, sizeof(g_top));
    g_silence_gen.store(s.silence_gen, std::memory_order_relaxed);
    std::memcpy(g_bin_headroom, s.bin_headroom, sizeof(g_bin_headroom));
    g_pumped.store(s.pumped, std::memory_order_relaxed);
    g_effect_states = std::move(s.effect_states);
    g_silence_until.store(SilenceClock::time_point{}, std::memory_order_relaxed);
    g_audio_watch_until.store(SilenceClock::time_point{}, std::memory_order_relaxed);
    g_watch_play_logs.store(0, std::memory_order_relaxed);
    g_watch_pause_logs.store(0, std::memory_order_relaxed);
    g_watch_stop_logs.store(0, std::memory_order_relaxed);
    g_watch_data_logs.store(0, std::memory_order_relaxed);
    g_watch_vol_logs.store(0, std::memory_order_relaxed);
    g_watch_eg_logs.store(0, std::memory_order_relaxed);
    g_watch_pos_logs.store(0, std::memory_order_relaxed);
    g_watch_3d_logs.store(0, std::memory_order_relaxed);
    g_watch_mix_logs.store(0, std::memory_order_relaxed);
    g_watch_out_logs.store(0, std::memory_order_relaxed);
    t_flushed.clear();
}

}  // namespace

bool SaveAudioState(state::SnapshotWriter& w, std::string* error) {
    try {
        std::lock_guard<std::recursive_mutex> lock(g_lock);
        w.U32(kAudioChunkFormat);
        WriteAudioPart(w, [](state::SnapshotWriter& p) { WriteDsoundPart(p); });
        bool dsp_ok = false;
        WriteAudioPart(w, [&](state::SnapshotWriter& p) { dsp_ok = dsp::SaveState(p, error); });
        if (!dsp_ok) return false;
        return true;
    } catch (const std::exception& e) {
        if (error) *error = e.what();
        return false;
    }
}

bool ValidateAudioState(state::SnapshotReader& r, const mem::GuestMemoryMap* map, std::string* error) {
    try {
        if (r.U32() != kAudioChunkFormat) {
            if (error) *error = "AUDIO chunk has an unsupported format";
            return false;
        }
        state::SnapshotReader ds_part, dsp_part;
        if (!ReadAudioPart(r, ds_part, error) || !ReadAudioPart(r, dsp_part, error)) return false;
        if (!r.AtEnd()) {
            if (error) *error = "AUDIO chunk has trailing bytes";
            return false;
        }
        DsoundSavedState ds;
        if (!ReadDsoundPart(ds_part, ds, map, error)) return false;
        if (!dsp::ValidateState(dsp_part, map, error)) return false;
        return true;
    } catch (const state::SnapshotError& e) {
        if (error) *error = std::string("AUDIO chunk: ") + e.what();
        return false;
    }
}

bool RestoreAudioState(state::SnapshotReader& r, const mem::GuestMemoryMap* map, std::string* error) {
    try {
        if (r.U32() != kAudioChunkFormat) {
            if (error) *error = "AUDIO chunk has an unsupported format";
            return false;
        }
        state::SnapshotReader ds_part, dsp_part;
        if (!ReadAudioPart(r, ds_part, error) || !ReadAudioPart(r, dsp_part, error)) return false;
        if (!r.AtEnd()) {
            if (error) *error = "AUDIO chunk has trailing bytes";
            return false;
        }
        DsoundSavedState ds;
        if (!ReadDsoundPart(ds_part, ds, map, error)) return false;
        state::SnapshotReader dsp_check = dsp_part;
        if (!dsp::ValidateState(dsp_check, map, error)) return false;
        std::lock_guard<std::recursive_mutex> lock(g_lock);
        ApplyDsoundState(std::move(ds));
        if (!dsp::RestoreState(dsp_part, map, error)) return false;
        return true;
    } catch (const state::SnapshotError& e) {
        if (error) *error = std::string("AUDIO chunk: ") + e.what();
        return false;
    }
}

}  // namespace xdk

// M3 host state: whether the DirectSound pump worker and audio output were running at snapshot time. The pump
// worker is prepared paused on a gate before commit and released after commit; audio output is flushed and resumed
// after the restored voice/DSP state is committed.
namespace {
constexpr uint32_t kDsoundPumpModule = state::SnapshotChunkId('D', 'S', 'N', 'D');
constexpr uint32_t kDsoundPumpPayloadFormat = 2;
struct DsnpFlags {
    uint8_t pump = 0;
    uint8_t audio = 0;
    uint32_t ds = 0;
};
bool ParseDsnp(const uint8_t* data, size_t size, DsnpFlags& f, std::string* error) {
    try {
        state::SnapshotReader r(data, size);
        uint32_t format = r.U32();
        f.pump = r.U8();
        f.audio = r.U8();
        f.ds = r.U32();
        if (format != kDsoundPumpPayloadFormat || f.pump > 1 || f.audio > 1 || !r.AtEnd()) {
            if (error) *error = "dsound module payload is invalid";
            return false;
        }
        return true;
    } catch (const state::SnapshotError& e) {
        if (error) *error = e.what();
        return false;
    }
}
bool SaveDsoundPump(std::vector<uint8_t>& out, std::string* error) {
    return state::SaveHostModulePayload(
        kDsoundPumpModule,
        [](state::SnapshotWriter& w) {
            w.U32(kDsoundPumpPayloadFormat);
            w.U8(g_pump_started.load(std::memory_order_acquire) ? 1 : 0);
            w.U8(g_started ? 1 : 0);
            w.U32(g_ds);
        },
        out, error);
}
bool ValidateDsoundPump(const uint8_t* data, size_t size, const mem::GuestMemoryMap* map, std::string* error) {
    DsnpFlags f;
    if (!ParseDsnp(data, size, f, error)) return false;
    if (map && f.ds) {
        if (!mem::IsRangeCommitted(*map, f.ds, 0x40)) {
            if (error) *error = "dsound module DirectSound object is not committed in snapshot memory";
            return false;
        }
        auto it = map->system_used.find(f.ds);
        if (it == map->system_used.end() || it->second < 0x40) {
            if (error) *error = "dsound module DirectSound object is not a system allocation";
            return false;
        }
    }
    return true;
}
bool PrepareDsoundPump(const uint8_t* data, size_t size, const mem::GuestMemoryMap*, std::string* error) {
    DsnpFlags f;
    return ParseDsnp(data, size, f, error);
}
bool CommitDsoundPump(const uint8_t* data, size_t size, std::string* error) {
    DsnpFlags f;
    if (!ParseDsnp(data, size, f, error)) return false;
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    // Restore the host-side DirectSound lifecycle flags together: a pre-DirectSoundCreate snapshot must leave
    // g_started=false and g_ds=0 so a later DirectSoundCreate starts audio and allocates a fresh object.
    g_pump_started.store(false, std::memory_order_release);
    g_started = f.audio != 0;
    g_ds = f.ds;
    return true;
}
std::shared_ptr<kernel::HostThreadStart> g_dsnp_prepared;
bool g_dsnp_restore_pump = false;
bool g_dsnp_restore_audio = false;
bool PrepareDsoundPumpStart(const uint8_t* data, size_t size, std::string* error) {
    DsnpFlags f;
    if (!ParseDsnp(data, size, f, error)) return false;
    if (g_dsnp_prepared) kernel::CancelHostThread(g_dsnp_prepared);
    g_dsnp_prepared.reset();
    g_dsnp_restore_pump = f.pump != 0;
    g_dsnp_restore_audio = f.audio != 0;
    if (!g_dsnp_restore_pump) return true;
    if (!kernel::PrepareHostThread("dsound", PumpWorker, g_dsnp_prepared, error,
                                   [] { g_pump_started.store(false, std::memory_order_release); }))
        return false;
    return true;
}
bool StartDsoundPumpAfterRestore(std::string* error) {
    if (g_dsnp_prepared) {
        g_pump_started.store(true, std::memory_order_release);
        kernel::CommitHostThread(std::move(g_dsnp_prepared));
        g_dsnp_prepared.reset();
    }
    if (g_dsnp_restore_audio) {
        // A fresh process restoring a snapshot where DirectSound was active has no output thread yet; start it so
        // the restored g_started=true state is consistent with a running mixer.
        if (!audio::OutputStarted()) audio::StartOutput(Render);
        if (!audio::OutputStarted()) {
            if (error) *error = "audio output could not be started for restore";
            return false;
        }
        if (!audio::FlushOutputForRestore(5000)) {
            if (error) *error = "audio output could not be flushed for restore";
            return false;
        }
        if (!audio::ResumeOutput(5000)) {
            if (error) *error = "audio output could not be resumed";
            return false;
        }
    } else {
        // Restoring a snapshot taken before DirectSound started: stop any suspended live output worker so a later
        // DirectSoundCreate -> Start() can start audio again from a clean state.
        audio::StopOutput();
    }
    return true;
}
void CancelDsoundPumpStart(std::string*) {
    if (g_dsnp_prepared) kernel::CancelHostThread(std::move(g_dsnp_prepared));
    g_dsnp_prepared.reset();
    g_dsnp_restore_pump = g_dsnp_restore_audio = false;
}
void StopDsoundPump(std::string*) {
    CancelDsoundPumpStart(nullptr);
    g_pump_started.store(false, std::memory_order_release);
    g_started = false;
    // Stop (not just pause) the output worker: recovery leaves DirectSound not started, so a later
    // DirectSoundCreate -> Start() must be able to create a fresh output thread. The caller requests abort before
    // module stop, so a paused/active worker unwinds promptly instead of blocking here.
    audio::StopOutput();
}
const state::HostStateModule kDsoundPumpState = {kDsoundPumpModule, "dsound-pump", SaveDsoundPump, ValidateDsoundPump,
                                                 CommitDsoundPump, StartDsoundPumpAfterRestore, PrepareDsoundPump,
                                                 CommitDsoundPump, PrepareDsoundPumpStart, CancelDsoundPumpStart,
                                                 StopDsoundPump};
const bool kDsoundPumpRegistered = state::RegisterHostStateModule(&kDsoundPumpState);
}  // namespace
