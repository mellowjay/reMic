// Offline checks: drives the built driver bundle directly and stress-tests the mixer.
#include "../app/Mixer.h"
#include <CoreAudio/AudioServerPlugIn.h>
#include <dlfcn.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static int fails;
#define CHECK(c, ...) do { int ok = !!(c); printf("%s  ", ok ? "ok  " : "FAIL"); printf(__VA_ARGS__); puts(""); fails += !ok; } while (0)

static AudioServerPlugInDriverRef D;
static OSStatus get(AudioObjectID o, UInt32 sel, UInt32 scope, UInt32 cap, void* out, UInt32* n) {
    AudioObjectPropertyAddress a = { sel, scope, 0 };
    return (*D)->GetPropertyData(D, o, 0, &a, 0, NULL, cap, n, out);
}

static void driver(const char* path) {
    void* h = dlopen(path, RTLD_NOW);
    CHECK(h, "driver binary loads"); if (!h) { puts(dlerror()); return; }
    void* (*create)(CFAllocatorRef, CFUUIDRef) = dlsym(h, "reMic_Create");
    D = create(NULL, kAudioServerPlugInTypeUUID);
    CHECK(D && (*D)->Initialize(D, (AudioServerPlugInHostRef)&fails) == 0, "factory + initialize");
    UInt32 n, v; AudioObjectID ids[4];
    CHECK(!get(1, kAudioPlugInPropertyDeviceList, kAudioObjectPropertyScopeGlobal, 16, ids, &n) && n == 8, "publishes two devices");
    // Every advertised property must report the same size it writes, without overrunning.
    UInt32 sels[] = { 'bcls','clas','stdv','lnam','lmak','ownd','ctrl','uid ','muid','tran','akin','clkd','livn','goin','dflt','sflt','ltnc','stm#','saft','nsrt','nsr#','hidn','dch2','srnd','ring','sact','sdir','term','schn','sfmt','sfma','pft ','pfta','dev#','rsrc' };
    int bad = 0, seen = 0;
    for (AudioObjectID o = 1; o <= 5; o++) for (unsigned i = 0; i < sizeof sels / 4; i++) {
        AudioObjectPropertyAddress a = { sels[i], kAudioObjectPropertyScopeGlobal, 0 };
        if (!(*D)->HasProperty(D, o, 0, &a)) continue;
        unsigned char buf[512]; memset(buf, 0xA5, 512); UInt32 size = 0, got = 0; seen++;
        if ((*D)->GetPropertyDataSize(D, o, 0, &a, 0, NULL, &size) || (*D)->GetPropertyData(D, o, 0, &a, 0, NULL, size, &got, buf) || got != size || buf[size] != 0xA5) bad++;
    }
    CHECK(!bad && seen > 50, "property sizes consistent (%d checked)", seen);
    get(2, kAudioDevicePropertyIsHidden, 'glob', 4, &v, &n); CHECK(v == 0, "mic is visible");
    get(4, kAudioDevicePropertyIsHidden, 'glob', 4, &v, &n); CHECK(v == 1, "feed is hidden");
    get(2, kAudioDevicePropertyStreams, 'outp', 16, ids, &n); CHECK(n == 0, "mic has no output side");

    float w[1024], r[1024]; int wrong = 0, dirty = 0;
    for (int i = 0; i < 1024; i++) w[i] = i + 1;
    (*D)->StartIO(D, 4, 1); (*D)->StartIO(D, 2, 2);
    for (SInt64 t = 0; t < 300000; t += 512) {       // several times round the ring
        AudioServerPlugInIOCycleInfo c = { 0 };
        c.mOutputTime.mSampleTime = t; c.mInputTime.mSampleTime = t;
        (*D)->DoIOOperation(D, 4, 5, 1, kAudioServerPlugInIOOperationWriteMix, 512, &c, w, NULL);
        (*D)->DoIOOperation(D, 2, 3, 2, kAudioServerPlugInIOOperationReadInput, 512, &c, r, NULL);
        wrong += memcmp(w, r, sizeof w) != 0;
        c.mInputTime.mSampleTime = t + 512;
        (*D)->DoIOOperation(D, 2, 3, 2, kAudioServerPlugInIOOperationReadInput, 512, &c, r, NULL);
        for (int i = 0; i < 1024; i++) dirty += r[i] != 0;
    }
    CHECK(!wrong, "mic returns exactly what the feed wrote"); CHECK(!dirty, "nothing stale past the write head");
    Float64 s1, s2; UInt64 h1, h2, seed;
    (*D)->GetZeroTimeStamp(D, 2, 2, &s1, &h1, &seed); usleep(700000); (*D)->GetZeroTimeStamp(D, 4, 1, &s2, &h2, &seed);
    CHECK(s2 - s1 >= 16384 && h2 > h1, "clock advances, shared by both devices");
    (*D)->StopIO(D, 4, 1); (*D)->StopIO(D, 2, 2);
}

// 1 kHz in at `rate` with a clock that is `ppm` off; returns via CHECK.
static void mixer(double rate, double ppm, UInt32 inN, UInt32 outN) {
    RMSourceReset(RMApps, rate, true); RMSourceReset(RMMic, 48000, false); RMSourceSetGain(RMApps, 0.5f);
    static float in[8192], out[8192]; double phase = 0, tin = 0, tout = 0, maxJump = 0, lo = 9; float prev = 0;
    int gaps = 0; double wIn = inN / (rate * (1 + ppm * 1e-6)), wOut = outN / 48000.0;
    while (tout < 120) {
        if (tin <= tout) {
            for (UInt32 i = 0; i < inN; i++, phase += 2 * M_PI * 1000 / rate) in[i * 2] = in[i * 2 + 1] = sin(phase);
            RMSourceWrite(RMApps, in, 2, inN); tin += wIn;
        } else {
            RMRender(out, outN); tout += wOut;
            if (tout < 1) { prev = out[(outN - 1) * 2]; continue; }
            float pk = 0;
            for (UInt32 i = 0; i < outN; i++) { float x = out[i * 2]; maxJump = fmax(maxJump, fabs(x - prev)); prev = x; pk = fmaxf(pk, fabsf(x)); }
            lo = fmin(lo, pk); gaps += pk < 0.4;
        }
    }
    // A clean 0.5-amplitude 1 kHz sine moves at most 0.0655 per sample at 48 kHz.
    CHECK(!gaps && maxJump < 0.068, "mixer %.0f Hz %+.0f ppm, %u->%u: gaps %d, max step %.4f, min peak %.3f", rate, ppm, inN, outN, gaps, maxJump, lo);
}

int main(int argc, char** argv) {
    driver(argv[1]);
    mixer(44100, 0, 512, 512); mixer(44100, 300, 512, 512); mixer(44100, -300, 512, 512);
    mixer(48000, 100, 256, 512); mixer(96000, 100, 1024, 512); mixer(24000, -100, 480, 512); mixer(16000, 50, 160, 512);
    static float loud[2048]; for (int i = 0; i < 2048; i++) loud[i] = 3;
    RMSourceReset(RMMic, 48000, true); RMSourceReset(RMApps, 48000, false); RMSourceSetGain(RMMic, 2);
    float out[1024], pk = 0;
    for (int k = 0; k < 40; k++) { RMSourceWrite(RMMic, loud, 1, 512); RMRender(out, 512); for (int i = 0; i < 1024; i++) pk = fmaxf(pk, fabsf(out[i])); }
    CHECK(pk > 0.9 && pk <= 1, "limiter holds at full scale (%.3f)", pk);
    printf("%s\n", fails ? "FAILED" : "All passed"); return fails != 0;
}
