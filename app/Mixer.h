// Realtime audio core: two sources (apps + mic) -> resample -> mix -> feed device.
#pragma once
#include <CoreAudio/CoreAudio.h>
#include <stdbool.h>

CF_ASSUME_NONNULL_BEGIN

typedef enum { RMApps = 0, RMMic = 1 } RMSourceID;

/// Prepares a source. Call only while its IOProc and the output IOProc are stopped.
void  RMSourceReset(RMSourceID source, double sampleRate, bool enabled);
void  RMSourceSetGain(RMSourceID source, float gain);
/// Peak since the last call, after gain.
float RMSourceTakePeak(RMSourceID source);

/// IOProcs. The input proc takes the RMSourceID as its client data.
OSStatus RMInputProc(AudioObjectID, const AudioTimeStamp*, const AudioBufferList*, const AudioTimeStamp*, AudioBufferList*, const AudioTimeStamp*, void* _Nullable);
OSStatus RMOutputProc(AudioObjectID, const AudioTimeStamp*, const AudioBufferList*, const AudioTimeStamp*, AudioBufferList*, const AudioTimeStamp*, void* _Nullable);

// Exposed for tests.
void RMSourceWrite(RMSourceID source, const float* interleaved, UInt32 channels, UInt32 frames);
void RMRender(float* stereo, UInt32 frames);

CF_ASSUME_NONNULL_END
