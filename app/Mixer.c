#include "Mixer.h"
#include <math.h>
#include <stdatomic.h>
#include <string.h>

#define RING 32768u            // stereo frames, power of two
#define MASK (RING - 1)
#define OUT_RATE 48000.0

typedef struct {
    float ring[RING * 2];
    _Atomic uint64_t written;  // producer
    _Atomic uint32_t burst;    // largest write seen, in frames
    // consumer only
    double pos;                // fractional read position
    double base;               // input frames per output frame
    double drift;              // smoothed fill error
    bool   primed;
    float  smoothGain;
    // shared
    bool enabled;
    _Atomic float gain, peak;
} Source;

static Source gSources[2] = { { .gain = 1 }, { .gain = 1 } };

void RMSourceReset(RMSourceID id, double rate, bool enabled) {
    Source* s = &gSources[id];
    atomic_store(&s->written, 0);
    atomic_store(&s->burst, 0);
    atomic_store(&s->peak, 0);
    s->pos = 0; s->drift = 0; s->primed = false; s->smoothGain = 0;
    s->base = (rate > 0 ? rate : OUT_RATE) / OUT_RATE;
    s->enabled = enabled;
}
void  RMSourceSetGain(RMSourceID id, float g) { atomic_store(&gSources[id].gain, g); }
float RMSourceTakePeak(RMSourceID id) { return atomic_exchange(&gSources[id].peak, 0); }

void RMSourceWrite(RMSourceID id, const float* in, UInt32 ch, UInt32 frames) {
    Source* s = &gSources[id];
    if (!ch || !in) return;
    if (frames > RING / 4) frames = RING / 4;
    uint64_t w = atomic_load_explicit(&s->written, memory_order_relaxed);
    for (UInt32 i = 0; i < frames; i++, in += ch) {
        float l = in[0], r = ch > 1 ? in[1] : l;
        if (id == RMMic) l = r = (l + r) * 0.5f;   // a voice belongs in the centre
        float* d = &s->ring[((w + i) & MASK) * 2];
        d[0] = l; d[1] = r;
    }
    atomic_store_explicit(&s->written, w + frames, memory_order_release);
    if (frames > atomic_load(&s->burst)) atomic_store(&s->burst, frames);
}

static inline float hermite(float a, float b, float c, float d, float t) {
    float c1 = 0.5f * (c - a), c2 = a - 2.5f * b + 2 * c - 0.5f * d, c3 = 0.5f * (d - a) + 1.5f * (b - c);
    return ((c3 * t + c2) * t + c1) * t + b;
}

// Source and output run on different clocks. Keep the ring near a target fill by
// nudging the read speed (max 0.5 %), and re-buffer if it ever runs dry.
static void mixSource(Source* s, float* out, UInt32 frames) {
    if (!s->enabled) return;
    double written = (double)atomic_load_explicit(&s->written, memory_order_acquire);
    double need = frames * s->base;
    double target = 1.5 * (atomic_load(&s->burst) + need) + 64;
    double fill = written - s->pos;

    if (!s->primed) {
        if (written < target) return;
        s->pos = written - target; s->primed = true; s->drift = 0; s->smoothGain = 0;
        if (s->pos < 1) s->pos = 1;
        fill = written - s->pos;
    } else if (fill > target * 4 || fill > RING - 8192) {
        s->pos = written - target; fill = target; s->drift = 0;
    }
    s->drift += 0.02 * ((fill - target) / target - s->drift);
    double nudge = s->drift * 0.01;
    if (nudge > 0.005) nudge = 0.005; else if (nudge < -0.005) nudge = -0.005;
    double step = s->base * (1 + nudge);

    float gain = atomic_load(&s->gain), g = s->smoothGain, peak = 0;
    for (UInt32 i = 0; i < frames; i++) {
        uint64_t p = (uint64_t)s->pos;
        if (p + 2 >= (uint64_t)written) { s->primed = false; break; }
        float t = (float)(s->pos - (double)p);
        const float *a = &s->ring[((p - 1) & MASK) * 2], *b = &s->ring[(p & MASK) * 2],
                    *c = &s->ring[((p + 1) & MASK) * 2], *d = &s->ring[((p + 2) & MASK) * 2];
        g += (gain - g) * 0.004f;
        float l = hermite(a[0], b[0], c[0], d[0], t) * g, r = hermite(a[1], b[1], c[1], d[1], t) * g;
        out[i * 2] += l; out[i * 2 + 1] += r;
        peak = fmaxf(peak, fmaxf(fabsf(l), fabsf(r)));
        s->pos += step;
    }
    s->smoothGain = g;
    if (peak > atomic_load(&s->peak)) atomic_store(&s->peak, peak);
}

// Transparent up to 0.8, then rounds off instead of clipping.
static inline float limit(float x) {
    float m = fabsf(x);
    return m <= 0.8f ? x : copysignf(0.8f + 0.2f * tanhf((m - 0.8f) / 0.2f), x);
}

void RMRender(float* out, UInt32 frames) {
    memset(out, 0, frames * 2 * sizeof(float));
    mixSource(&gSources[RMApps], out, frames);
    mixSource(&gSources[RMMic], out, frames);
    for (UInt32 i = 0; i < frames * 2; i++) out[i] = limit(out[i]);
}

OSStatus RMInputProc(AudioObjectID dev, const AudioTimeStamp* now, const AudioBufferList* in, const AudioTimeStamp* inT,
                     AudioBufferList* out, const AudioTimeStamp* outT, void* client) {
    if (in && in->mNumberBuffers) {
        const AudioBuffer* b = &in->mBuffers[0];
        if (b->mNumberChannels) RMSourceWrite((RMSourceID)(uintptr_t)client, b->mData, b->mNumberChannels, b->mDataByteSize / (4 * b->mNumberChannels));
    }
    return 0;
}
OSStatus RMOutputProc(AudioObjectID dev, const AudioTimeStamp* now, const AudioBufferList* in, const AudioTimeStamp* inT,
                      AudioBufferList* out, const AudioTimeStamp* outT, void* client) {
    if (out && out->mNumberBuffers && out->mBuffers[0].mNumberChannels == 2)
        RMRender(out->mBuffers[0].mData, out->mBuffers[0].mDataByteSize / 8);
    return 0;
}
