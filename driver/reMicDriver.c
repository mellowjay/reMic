// reMic virtual microphone (AudioServerPlugIn).
//
// Two devices share one ring buffer and one clock:
//   "reMic"       visible, input only  - what ChatGPT & co. pick as their microphone
//   "reMic Feed"  hidden, output only  - what the reMic app plays its mix into
// Whatever is written to the feed at sample time T is read from the mic at sample time T.

#include <CoreAudio/AudioServerPlugIn.h>
#include <mach/mach_time.h>
#include <pthread.h>
#include <stdatomic.h>
#include <string.h>

enum { kPlugIn = kAudioObjectPlugInObject, kMicDevice = 2, kMicStream = 3, kFeedDevice = 4, kFeedStream = 5 };

#define kRate        48000.0
#define kChannels    2u
#define kPeriod      16384u              // frames between zero timestamps
#define kRingFrames  65536u              // power of two
#define kBytesPerFrame (kChannels * (UInt32)sizeof(float))

static float            gRing[kRingFrames * kChannels];
static _Atomic SInt64   gWriteStart;     // first valid frame
static _Atomic SInt64   gWriteEnd;       // one past the last valid frame
static pthread_mutex_t  gLock = PTHREAD_MUTEX_INITIALIZER;
static UInt32           gMicIO, gFeedIO; // running clients, guarded by gLock
static _Atomic UInt64   gAnchor;
static _Atomic Boolean  gStreamActive[2] = { true, true };
static double           gTicksPerPeriod;
static atomic_uint      gRefs = 1;

static AudioServerPlugInDriverInterface  gInterface;
static AudioServerPlugInDriverInterface* gInterfacePtr = &gInterface;
static AudioServerPlugInDriverRef        gDriver = &gInterfacePtr;

static Boolean isDevice(AudioObjectID o) { return o == kMicDevice || o == kFeedDevice; }
static Boolean isStream(AudioObjectID o) { return o == kMicStream || o == kFeedStream; }

static AudioStreamBasicDescription format(void) {
    return (AudioStreamBasicDescription){
        .mSampleRate = kRate, .mFormatID = kAudioFormatLinearPCM,
        .mFormatFlags = kAudioFormatFlagIsFloat | kAudioFormatFlagsNativeEndian | kAudioFormatFlagIsPacked,
        .mBytesPerPacket = kBytesPerFrame, .mFramesPerPacket = 1, .mBytesPerFrame = kBytesPerFrame,
        .mChannelsPerFrame = kChannels, .mBitsPerChannel = 32 };
}

#pragma mark COM plumbing

static HRESULT QueryInterface(void* d, REFIID iid, LPVOID* out) {
    if (!out) return kAudioHardwareIllegalOperationError;
    CFUUIDRef u = CFUUIDCreateFromUUIDBytes(NULL, iid);
    Boolean ok = CFEqual(u, IUnknownUUID) || CFEqual(u, kAudioServerPlugInDriverInterfaceUUID);
    CFRelease(u);
    if (!ok) { *out = NULL; return E_NOINTERFACE; }
    atomic_fetch_add(&gRefs, 1);
    *out = gDriver;
    return S_OK;
}
static ULONG AddRef(void* d)  { return atomic_fetch_add(&gRefs, 1) + 1; }
static ULONG Release(void* d) { return atomic_fetch_sub(&gRefs, 1) - 1; }

static OSStatus Initialize(AudioServerPlugInDriverRef d, AudioServerPlugInHostRef host) {
    mach_timebase_info_data_t tb;
    mach_timebase_info(&tb);
    gTicksPerPeriod = (double)kPeriod / kRate * 1e9 * tb.denom / tb.numer;
    return 0;
}
static OSStatus CreateDevice(AudioServerPlugInDriverRef d, CFDictionaryRef x, const AudioServerPlugInClientInfo* c, AudioObjectID* o) { return kAudioHardwareUnsupportedOperationError; }
static OSStatus DestroyDevice(AudioServerPlugInDriverRef d, AudioObjectID o) { return kAudioHardwareUnsupportedOperationError; }
static OSStatus DeviceClient(AudioServerPlugInDriverRef d, AudioObjectID o, const AudioServerPlugInClientInfo* c) { return isDevice(o) ? 0 : kAudioHardwareBadObjectError; }
static OSStatus ConfigChange(AudioServerPlugInDriverRef d, AudioObjectID o, UInt64 a, void* i) { return isDevice(o) ? 0 : kAudioHardwareBadObjectError; }

#pragma mark Properties

// Every property value goes through here. out == NULL asks for the size only.
#define RETURN_VALUE(T, ...) do { \
    *size = sizeof(T); \
    if (out) { if (cap < sizeof(T)) return kAudioHardwareBadPropertySizeError; *(T*)out = (__VA_ARGS__); } \
    return 0; } while (0)

static OSStatus returnList(const AudioObjectID* ids, UInt32 n, UInt32 cap, UInt32* size, void* out) {
    if (out && cap / sizeof(AudioObjectID) < n) n = cap / sizeof(AudioObjectID);
    *size = n * sizeof(AudioObjectID);
    if (out) memcpy(out, ids, *size);
    return 0;
}

static OSStatus plugInProperty(const AudioObjectPropertyAddress* a, UInt32 qs, const void* q, UInt32 cap, UInt32* size, void* out) {
    static const AudioObjectID devices[] = { kMicDevice, kFeedDevice };
    switch (a->mSelector) {
        case kAudioObjectPropertyBaseClass:    RETURN_VALUE(AudioClassID, kAudioObjectClassID);
        case kAudioObjectPropertyClass:        RETURN_VALUE(AudioClassID, kAudioPlugInClassID);
        case kAudioObjectPropertyOwner:        RETURN_VALUE(AudioObjectID, kAudioObjectUnknown);
        case kAudioObjectPropertyManufacturer: RETURN_VALUE(CFStringRef, CFSTR("reMic"));
        case kAudioPlugInPropertyResourceBundle: RETURN_VALUE(CFStringRef, CFSTR(""));
        case kAudioObjectPropertyOwnedObjects:
        case kAudioPlugInPropertyDeviceList:   return returnList(devices, 2, cap, size, out);
        case kAudioPlugInPropertyTranslateUIDToDevice: {
            AudioObjectID found = kAudioObjectUnknown;
            if (out) {
                if (qs != sizeof(CFStringRef) || !q || !*(CFStringRef*)q) return kAudioHardwareBadPropertySizeError;
                CFStringRef uid = *(CFStringRef*)q;
                if (CFEqual(uid, CFSTR("reMic_Mic"))) found = kMicDevice;
                else if (CFEqual(uid, CFSTR("reMic_Feed"))) found = kFeedDevice;
            }
            RETURN_VALUE(AudioObjectID, found);
        }
    }
    return kAudioHardwareUnknownPropertyError;
}

static OSStatus deviceProperty(AudioObjectID o, const AudioObjectPropertyAddress* a, UInt32 cap, UInt32* size, void* out) {
    const Boolean mic = o == kMicDevice;
    const AudioObjectID stream = mic ? kMicStream : kFeedStream;
    const AudioObjectPropertyScope scope = mic ? kAudioObjectPropertyScopeInput : kAudioObjectPropertyScopeOutput;
    const Boolean inScope = a->mScope == kAudioObjectPropertyScopeGlobal || a->mScope == scope;

    switch (a->mSelector) {
        case kAudioObjectPropertyBaseClass:    RETURN_VALUE(AudioClassID, kAudioObjectClassID);
        case kAudioObjectPropertyClass:        RETURN_VALUE(AudioClassID, kAudioDeviceClassID);
        case kAudioObjectPropertyOwner:        RETURN_VALUE(AudioObjectID, kPlugIn);
        case kAudioObjectPropertyName:         RETURN_VALUE(CFStringRef, mic ? CFSTR("reMic") : CFSTR("reMic Feed"));
        case kAudioObjectPropertyManufacturer: RETURN_VALUE(CFStringRef, CFSTR("reMic"));
        case kAudioDevicePropertyDeviceUID:    RETURN_VALUE(CFStringRef, mic ? CFSTR("reMic_Mic") : CFSTR("reMic_Feed"));
        case kAudioDevicePropertyModelUID:     RETURN_VALUE(CFStringRef, CFSTR("reMic_Model"));
        case kAudioObjectPropertyOwnedObjects:
        case kAudioDevicePropertyStreams:      return returnList(&stream, inScope ? 1 : 0, cap, size, out);
        case kAudioObjectPropertyControlList:  return returnList(NULL, 0, cap, size, out);
        case kAudioDevicePropertyRelatedDevices: return returnList(&o, 1, cap, size, out);
        case kAudioDevicePropertyTransportType: RETURN_VALUE(UInt32, kAudioDeviceTransportTypeVirtual);
        case kAudioDevicePropertyClockDomain:  RETURN_VALUE(UInt32, 0);
        case kAudioDevicePropertyDeviceIsAlive: RETURN_VALUE(UInt32, 1);
        case kAudioDevicePropertyDeviceIsRunning: {
            pthread_mutex_lock(&gLock);
            UInt32 on = (mic ? gMicIO : gFeedIO) > 0;
            pthread_mutex_unlock(&gLock);
            RETURN_VALUE(UInt32, on);
        }
        case kAudioDevicePropertyDeviceCanBeDefaultDevice:
            RETURN_VALUE(UInt32, mic && a->mScope == kAudioObjectPropertyScopeInput);
        case kAudioDevicePropertyDeviceCanBeDefaultSystemDevice: RETURN_VALUE(UInt32, 0);
        case kAudioDevicePropertyIsHidden:     RETURN_VALUE(UInt32, !mic);
        case kAudioDevicePropertyLatency:
        case kAudioDevicePropertySafetyOffset: RETURN_VALUE(UInt32, 0);
        case kAudioDevicePropertyNominalSampleRate: RETURN_VALUE(Float64, kRate);
        case kAudioDevicePropertyAvailableNominalSampleRates: RETURN_VALUE(AudioValueRange, (AudioValueRange){ kRate, kRate });
        case kAudioDevicePropertyZeroTimeStampPeriod: RETURN_VALUE(UInt32, kPeriod);
        case kAudioDevicePropertyPreferredChannelsForStereo: {
            typedef struct { UInt32 l, r; } Pair;
            RETURN_VALUE(Pair, (Pair){ 1, 2 });
        }
        case kAudioDevicePropertyPreferredChannelLayout: {
            UInt32 need = offsetof(AudioChannelLayout, mChannelDescriptions) + kChannels * sizeof(AudioChannelDescription);
            *size = need;
            if (out) {
                if (cap < need) return kAudioHardwareBadPropertySizeError;
                AudioChannelLayout* l = out;
                memset(l, 0, need);
                l->mChannelLayoutTag = kAudioChannelLayoutTag_UseChannelDescriptions;
                l->mNumberChannelDescriptions = kChannels;
                l->mChannelDescriptions[0].mChannelLabel = kAudioChannelLabel_Left;
                l->mChannelDescriptions[1].mChannelLabel = kAudioChannelLabel_Right;
            }
            return 0;
        }
    }
    return kAudioHardwareUnknownPropertyError;
}

static OSStatus streamProperty(AudioObjectID o, const AudioObjectPropertyAddress* a, UInt32 cap, UInt32* size, void* out) {
    const Boolean mic = o == kMicStream;
    switch (a->mSelector) {
        case kAudioObjectPropertyBaseClass:    RETURN_VALUE(AudioClassID, kAudioObjectClassID);
        case kAudioObjectPropertyClass:        RETURN_VALUE(AudioClassID, kAudioStreamClassID);
        case kAudioObjectPropertyOwner:        RETURN_VALUE(AudioObjectID, mic ? kMicDevice : kFeedDevice);
        case kAudioObjectPropertyOwnedObjects: return returnList(NULL, 0, cap, size, out);
        case kAudioStreamPropertyIsActive:     RETURN_VALUE(UInt32, atomic_load(&gStreamActive[mic]));
        case kAudioStreamPropertyDirection:    RETURN_VALUE(UInt32, mic ? 1 : 0);
        case kAudioStreamPropertyTerminalType: RETURN_VALUE(UInt32, mic ? kAudioStreamTerminalTypeMicrophone : kAudioStreamTerminalTypeLine);
        case kAudioStreamPropertyStartingChannel: RETURN_VALUE(UInt32, 1);
        case kAudioStreamPropertyLatency:      RETURN_VALUE(UInt32, 0);
        case kAudioStreamPropertyVirtualFormat:
        case kAudioStreamPropertyPhysicalFormat: RETURN_VALUE(AudioStreamBasicDescription, format());
        case kAudioStreamPropertyAvailableVirtualFormats:
        case kAudioStreamPropertyAvailablePhysicalFormats:
            RETURN_VALUE(AudioStreamRangedDescription, (AudioStreamRangedDescription){ format(), { kRate, kRate } });
    }
    return kAudioHardwareUnknownPropertyError;
}

static OSStatus property(AudioObjectID o, const AudioObjectPropertyAddress* a, UInt32 qs, const void* q, UInt32 cap, UInt32* size, void* out) {
    if (!a || !size) return kAudioHardwareIllegalOperationError;
    if (o == kPlugIn) return plugInProperty(a, qs, q, cap, size, out);
    if (isDevice(o))  return deviceProperty(o, a, cap, size, out);
    if (isStream(o))  return streamProperty(o, a, cap, size, out);
    return kAudioHardwareBadObjectError;
}

static Boolean HasProperty(AudioServerPlugInDriverRef d, AudioObjectID o, pid_t p, const AudioObjectPropertyAddress* a) {
    UInt32 size;
    return property(o, a, 0, NULL, 0, &size, NULL) == 0;
}
static OSStatus IsPropertySettable(AudioServerPlugInDriverRef d, AudioObjectID o, pid_t p, const AudioObjectPropertyAddress* a, Boolean* out) {
    UInt32 size;
    OSStatus err = property(o, a, 0, NULL, 0, &size, NULL);
    if (err) return err;
    if (!out) return kAudioHardwareIllegalOperationError;
    *out = (isDevice(o) && a->mSelector == kAudioDevicePropertyNominalSampleRate) ||
           (isStream(o) && (a->mSelector == kAudioStreamPropertyIsActive || a->mSelector == kAudioStreamPropertyVirtualFormat ||
                            a->mSelector == kAudioStreamPropertyPhysicalFormat));
    return 0;
}
static OSStatus GetPropertyDataSize(AudioServerPlugInDriverRef d, AudioObjectID o, pid_t p, const AudioObjectPropertyAddress* a, UInt32 qs, const void* q, UInt32* size) {
    return property(o, a, qs, q, 0, size, NULL);
}
static OSStatus GetPropertyData(AudioServerPlugInDriverRef d, AudioObjectID o, pid_t p, const AudioObjectPropertyAddress* a, UInt32 qs, const void* q, UInt32 cap, UInt32* size, void* out) {
    if (!out) return kAudioHardwareIllegalOperationError;
    return property(o, a, qs, q, cap, size, out);
}
// The format is fixed: "setting" it succeeds only when nothing would change.
static OSStatus SetPropertyData(AudioServerPlugInDriverRef d, AudioObjectID o, pid_t p, const AudioObjectPropertyAddress* a, UInt32 qs, const void* q, UInt32 n, const void* in) {
    Boolean settable = false;
    OSStatus err = IsPropertySettable(d, o, p, a, &settable);
    if (err) return err;
    if (!settable) return kAudioHardwareUnsupportedOperationError;
    if (!in) return kAudioHardwareIllegalOperationError;
    switch (a->mSelector) {
        case kAudioDevicePropertyNominalSampleRate:
            if (n != sizeof(Float64)) return kAudioHardwareBadPropertySizeError;
            return *(const Float64*)in == kRate ? 0 : kAudioDeviceUnsupportedFormatError;
        case kAudioStreamPropertyIsActive:
            if (n != sizeof(UInt32)) return kAudioHardwareBadPropertySizeError;
            atomic_store(&gStreamActive[o == kMicStream], *(const UInt32*)in != 0);
            return 0;
        default: {
            if (n != sizeof(AudioStreamBasicDescription)) return kAudioHardwareBadPropertySizeError;
            const AudioStreamBasicDescription* f = in; AudioStreamBasicDescription w = format();
            return f->mSampleRate == w.mSampleRate && f->mFormatID == w.mFormatID && f->mChannelsPerFrame == w.mChannelsPerFrame &&
                   f->mBitsPerChannel == w.mBitsPerChannel && (f->mFormatFlags & kAudioFormatFlagIsFloat) ? 0 : kAudioDeviceUnsupportedFormatError;
        }
    }
}

#pragma mark IO

static OSStatus StartIO(AudioServerPlugInDriverRef d, AudioObjectID o, UInt32 client) {
    if (!isDevice(o)) return kAudioHardwareBadObjectError;
    pthread_mutex_lock(&gLock);
    if (gMicIO + gFeedIO == 0) atomic_store(&gAnchor, mach_absolute_time());
    if (o == kFeedDevice && gFeedIO == 0) { atomic_store(&gWriteEnd, 0); atomic_store(&gWriteStart, 0); }
    if (o == kMicDevice) gMicIO++; else gFeedIO++;
    pthread_mutex_unlock(&gLock);
    return 0;
}
static OSStatus StopIO(AudioServerPlugInDriverRef d, AudioObjectID o, UInt32 client) {
    if (!isDevice(o)) return kAudioHardwareBadObjectError;
    pthread_mutex_lock(&gLock);
    UInt32* n = o == kMicDevice ? &gMicIO : &gFeedIO;
    if (*n) (*n)--;
    if (o == kFeedDevice && gFeedIO == 0) { atomic_store(&gWriteEnd, 0); atomic_store(&gWriteStart, 0); }
    pthread_mutex_unlock(&gLock);
    return 0;
}
static OSStatus GetZeroTimeStamp(AudioServerPlugInDriverRef d, AudioObjectID o, UInt32 client, Float64* sample, UInt64* host, UInt64* seed) {
    if (!isDevice(o)) return kAudioHardwareBadObjectError;
    UInt64 anchor = atomic_load(&gAnchor), now = mach_absolute_time();
    UInt64 n = now > anchor ? (UInt64)((double)(now - anchor) / gTicksPerPeriod) : 0;
    *sample = (Float64)(n * kPeriod);
    *host = anchor + (UInt64)((double)n * gTicksPerPeriod);
    *seed = 1;
    return 0;
}
static OSStatus WillDoIOOperation(AudioServerPlugInDriverRef d, AudioObjectID o, UInt32 client, UInt32 op, Boolean* will, Boolean* inPlace) {
    if (!isDevice(o)) return kAudioHardwareBadObjectError;
    if (will) *will = op == (o == kMicDevice ? kAudioServerPlugInIOOperationReadInput : kAudioServerPlugInIOOperationWriteMix);
    if (inPlace) *inPlace = true;
    return 0;
}
static OSStatus BeginEndIO(AudioServerPlugInDriverRef d, AudioObjectID o, UInt32 client, UInt32 op, UInt32 frames, const AudioServerPlugInIOCycleInfo* c) { return 0; }

static OSStatus DoIOOperation(AudioServerPlugInDriverRef d, AudioObjectID o, AudioObjectID stream, UInt32 client, UInt32 op, UInt32 frames,
                              const AudioServerPlugInIOCycleInfo* cycle, void* main, void* secondary) {
    if (!main) return 0;
    float* buf = main;
    if (op == kAudioServerPlugInIOOperationWriteMix && o == kFeedDevice) {
        SInt64 t = (SInt64)cycle->mOutputTime.mSampleTime, end = atomic_load_explicit(&gWriteEnd, memory_order_relaxed);
        if (t < 0) return 0;
        if (end == 0 || t < atomic_load(&gWriteStart) || t - end >= (SInt64)kRingFrames) atomic_store(&gWriteStart, t);
        else for (SInt64 g = end; g < t; g++)   // silence any gap left by a skipped cycle
            memset(&gRing[(g & (kRingFrames - 1)) * kChannels], 0, kBytesPerFrame);
        for (UInt32 i = 0; i < frames; i++)
            memcpy(&gRing[((t + i) & (kRingFrames - 1)) * kChannels], &buf[i * kChannels], kBytesPerFrame);
        atomic_store_explicit(&gWriteEnd, t + frames, memory_order_release);
    } else if (op == kAudioServerPlugInIOOperationReadInput && o == kMicDevice) {
        SInt64 t = (SInt64)cycle->mInputTime.mSampleTime;
        SInt64 end = atomic_load_explicit(&gWriteEnd, memory_order_acquire), start = atomic_load(&gWriteStart);
        if (end - start > (SInt64)kRingFrames) start = end - kRingFrames;
        for (UInt32 i = 0; i < frames; i++) {
            SInt64 f = t + i;
            if (f >= start && f < end) memcpy(&buf[i * kChannels], &gRing[(f & (kRingFrames - 1)) * kChannels], kBytesPerFrame);
            else memset(&buf[i * kChannels], 0, kBytesPerFrame);
        }
    }
    return 0;
}

static AudioServerPlugInDriverInterface gInterface = {
    NULL, QueryInterface, AddRef, Release, Initialize, CreateDevice, DestroyDevice, DeviceClient, DeviceClient, ConfigChange, ConfigChange,
    HasProperty, IsPropertySettable, GetPropertyDataSize, GetPropertyData, SetPropertyData,
    StartIO, StopIO, GetZeroTimeStamp, WillDoIOOperation, BeginEndIO, DoIOOperation, BeginEndIO
};

__attribute__((visibility("default"))) void* reMic_Create(CFAllocatorRef a, CFUUIDRef type) {
    return CFEqual(type, kAudioServerPlugInTypeUUID) ? gDriver : NULL;
}
