import CoreAudio
import Foundation

/// Owns the Core Audio objects. All calls happen on one serial queue.
final class Engine: @unchecked Sendable {
    static let feedUID = "reMic_Feed", micUID = "reMic_Mic"

    struct Config: Equatable {
        var apps: Set<String> = []
        var micUID: String?          // nil = don't include a mic
    }

    /// Everything that, when it changes, means the graph has to be rebuilt.
    private struct Graph: Equatable {
        var feed: AudioObjectID
        var processes: [AudioObjectID]
        var mic: AudioObjectID?
        var micRate = 0.0
        var output: AudioObjectID
        var outputRate = 0.0
    }

    struct Failure: LocalizedError { let errorDescription: String? }

    private var graph: Graph?
    private var procs: [(device: AudioObjectID, id: AudioDeviceIOProcID)] = []
    private var tap = AudioObjectID(0), aggregate = AudioObjectID(0)

    /// Brings the running graph in line with `config`; cheap when nothing changed.
    /// Returns whether app audio is being captured.
    func sync(_ config: Config) throws -> Bool {
        guard let feed = HAL.device(uid: Self.feedUID) else {
            stop()
            throw Failure(errorDescription: "The reMic microphone isn't available.")
        }
        let mic = config.micUID.flatMap(HAL.device(uid:))
        let out = HAL.defaultOutput
        let want = Graph(feed: feed,
                         processes: HAL.processes().filter { config.apps.contains($0.appPath) }.map(\.object).sorted(),
                         mic: mic, micRate: mic.map(HAL.rate) ?? 0, output: out, outputRate: HAL.rate(out))
        if want != graph {
            stop()
            do { try build(want) } catch { stop(); throw error }
            graph = want
        }
        return !want.processes.isEmpty
    }

    func stop() {
        for p in procs {
            AudioDeviceStop(p.device, p.id)
            AudioDeviceDestroyIOProcID(p.device, p.id)
        }
        procs = []
        if aggregate != 0 { AudioHardwareDestroyAggregateDevice(aggregate); aggregate = 0 }
        if tap != 0 { AudioHardwareDestroyProcessTap(tap); tap = 0 }
        graph = nil
    }

    private func build(_ g: Graph) throws {
        var tapRate = 0.0
        if !g.processes.isEmpty {
            let d = CATapDescription(stereoMixdownOfProcesses: g.processes)
            d.name = "reMic"
            d.isPrivate = true
            d.muteBehavior = .unmuted        // you keep hearing the app as usual
            try check(AudioHardwareCreateProcessTap(d, &tap), "capture app audio")
            let desc: [String: Any] = [
                kAudioAggregateDeviceNameKey: "reMic Capture",
                kAudioAggregateDeviceUIDKey: "reMic_Capture_" + UUID().uuidString,
                kAudioAggregateDeviceIsPrivateKey: true,
                kAudioAggregateDeviceTapAutoStartKey: false,
                kAudioAggregateDeviceTapListKey: [[kAudioSubTapUIDKey: d.uuid.uuidString, kAudioSubTapDriftCompensationKey: false]],
            ]
            try check(AudioHardwareCreateAggregateDevice(desc as CFDictionary, &aggregate), "open app audio")
            tapRate = HAL.value(tap, kAudioTapPropertyFormat, AudioStreamBasicDescription())?.mSampleRate ?? HAL.rate(aggregate)
        }
        RMSourceReset(RMApps, tapRate, tapRate > 0)
        RMSourceReset(RMMic, g.micRate, g.mic != nil)

        try start(g.feed, RMOutputProc, nil, "start the reMic microphone")
        if tapRate > 0 { try start(aggregate, RMInputProc, RMApps, "start app audio") }
        if let mic = g.mic { try start(mic, RMInputProc, RMMic, "start your mic") }
    }

    private func start(_ device: AudioObjectID, _ proc: @escaping AudioDeviceIOProc, _ source: RMSourceID?, _ what: String) throws {
        var id: AudioDeviceIOProcID?
        let client = source.flatMap { UnsafeMutableRawPointer(bitPattern: UInt($0.rawValue)) }
        try check(AudioDeviceCreateIOProcID(device, proc, client, &id), what)
        guard let id else { return }
        procs.append((device, id))
        try check(AudioDeviceStart(device, id), what)
    }

    private func check(_ err: OSStatus, _ what: String) throws {
        if err != noErr { throw Failure(errorDescription: "Couldn't \(what) (error \(err)).") }
    }
}
