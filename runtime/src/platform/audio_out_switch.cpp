// SwitchWakerHD (this fork): audout, the console's sound output, behind audio_out.cpp's marked hook
// (audio_out_switch.h).
#include "audio_out_switch.h"

#include <switch.h>
#include <atomic>

#include <cstdlib>
#include <cstring>
#include <thread>

#include "../runtime.h"
#include "controller_lost_switch.h"
#include "host.h"

namespace audio_switch {
namespace {
void (*g_pull)(int16_t*, uint32_t) = nullptr;
std::atomic<bool> g_stopping{false};  // (local, quit to hbmenu) stop(): the thread ends

// audout plays 48 kHz stereo s16 natively: a thread keeps four page-aligned buffers queued
constexpr uint32_t kBufferFrames = 1024;
void audout_thread() {
    host::set_thread_name("audout");
    host::raise_thread_priority();
    AudioOutBuffer bufs[4]{};
    for (auto& b : bufs) {
        b.buffer = aligned_alloc(0x1000, kBufferFrames * 4);
        b.buffer_size = kBufferFrames * 4;
        b.data_size = kBufferFrames * 4;
        g_pull((int16_t*)b.buffer, kBufferFrames);
        armDCacheFlush(b.buffer, b.buffer_size);
        audoutAppendAudioOutBuffer(&b);
    }
    for (;;) {
        AudioOutBuffer* released = nullptr;
        u32 count = 0;
        // (local, quit to hbmenu) audout closed by stop(): the wait fails from then on, and the thread ends (it
        // spun on the failed wait before)
        if (g_stopping.load(std::memory_order_acquire)) return;
        if (R_FAILED(audoutWaitPlayFinish(&released, &count, 100'000'000ull)) || !released) continue;
        if (g_stopping.load(std::memory_order_acquire)) return;
        g_pull((int16_t*)released->buffer, kBufferFrames);
        // (this fork) silence while the game is paused for a lost controller (controller_lost_switch.h)
        if (controller_lost::muted()) memset(released->buffer, 0, kBufferFrames * 4);
        armDCacheFlush(released->buffer, released->buffer_size);
        audoutAppendAudioOutBuffer(released);
    }
}
}  // namespace

bool start(void (*pull)(int16_t* out, uint32_t frames)) {
    if (R_FAILED(audoutInitialize()) || R_FAILED(audoutStartAudioOut())) {
        LOG("[audio] audout unavailable");
        return false;
    }
    g_pull = pull;
    std::thread(audout_thread).detach();
    LOG("[audio] audout started (%u Hz, %u channels)", audoutGetSampleRate(), audoutGetChannelCount());
    return true;
}
}  // namespace audio_switch

namespace audio_switch {
// (local, quit to hbmenu) the output stopped and audout closed at the return to the loader (quit_to_loader): its
// queued buffers stay locked to the audio service until then
void stop() {
    if (!g_pull || g_stopping.exchange(true)) return;
    audoutStopAudioOut();
    svcSleepThread(150'000'000);  // the thread sees g_stopping at its next wait (at most 100 ms) and ends
    audoutExit();
}
}  // namespace audio_switch
