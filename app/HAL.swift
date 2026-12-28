import CoreAudio
import Foundation

/// Thin helpers over the Core Audio property API.
enum HAL {
    static let system = AudioObjectID(kAudioObjectSystemObject)

    static func address(_ sel: AudioObjectPropertySelector, _ scope: AudioObjectPropertyScope = kAudioObjectPropertyScopeGlobal) -> AudioObjectPropertyAddress {
        .init(mSelector: sel, mScope: scope, mElement: kAudioObjectPropertyElementMain)
    }

    static func value<T: BitwiseCopyable>(_ id: AudioObjectID, _ sel: AudioObjectPropertySelector, _ initial: T) -> T? {
        var a = address(sel), v = initial, n = UInt32(MemoryLayout<T>.size)
        return AudioObjectGetPropertyData(id, &a, 0, nil, &n, &v) == noErr ? v : nil
    }

    static func string(_ id: AudioObjectID, _ sel: AudioObjectPropertySelector) -> String? {
        var a = address(sel), n = UInt32(MemoryLayout<CFString?>.size)
        var v: Unmanaged<CFString>?
        guard AudioObjectGetPropertyData(id, &a, 0, nil, &n, &v) == noErr else { return nil }
        return v?.takeRetainedValue() as String?
    }

    static func ids(_ id: AudioObjectID, _ sel: AudioObjectPropertySelector, _ scope: AudioObjectPropertyScope = kAudioObjectPropertyScopeGlobal) -> [AudioObjectID] {
        var a = address(sel, scope), n: UInt32 = 0
        guard AudioObjectGetPropertyDataSize(id, &a, 0, nil, &n) == noErr, n > 0 else { return [] }
        var list = [AudioObjectID](repeating: 0, count: Int(n) / 4)
        guard AudioObjectGetPropertyData(id, &a, 0, nil, &n, &list) == noErr else { return [] }
        return Array(list.prefix(Int(n) / 4))
    }

    static func device(uid: String) -> AudioObjectID? {
        var a = address(kAudioHardwarePropertyTranslateUIDToDevice), q = uid as CFString
        var out = AudioObjectID(0), n = UInt32(4)
        let err = withUnsafePointer(to: &q) { AudioObjectGetPropertyData(system, &a, UInt32(MemoryLayout<CFString>.size), $0, &n, &out) }
        return err == noErr && out != 0 ? out : nil
    }

    static func rate(_ id: AudioObjectID) -> Double { value(id, kAudioDevicePropertyNominalSampleRate, 0.0) ?? 0 }
    static var defaultInput: AudioObjectID { value(system, kAudioHardwarePropertyDefaultInputDevice, AudioObjectID(0)) ?? 0 }
    static var defaultOutput: AudioObjectID { value(system, kAudioHardwarePropertyDefaultOutputDevice, AudioObjectID(0)) ?? 0 }

    static func setDefaultInput(_ id: AudioObjectID) {
        var a = address(kAudioHardwarePropertyDefaultInputDevice), v = id
        AudioObjectSetPropertyData(system, &a, 0, nil, 4, &v)
    }

    // MARK: Microphones

    struct Mic: Identifiable, Hashable { let id: String; let name: String }

    static func microphones() -> [Mic] {
        ids(system, kAudioHardwarePropertyDevices).compactMap { d in
            guard !ids(d, kAudioDevicePropertyStreams, kAudioObjectPropertyScopeInput).isEmpty,
                  let uid = string(d, kAudioDevicePropertyDeviceUID), !uid.hasPrefix("reMic"),
                  let name = string(d, kAudioObjectPropertyName) else { return nil }
            return Mic(id: uid, name: name)
        }
    }

    // MARK: Processes

    struct Process { let object: AudioObjectID; let appPath: String }

    /// Processes known to Core Audio, attributed to their outermost .app bundle
    /// so that helper processes count as the app the user sees.
    static func processes() -> [Process] {
        let me = getpid()
        return ids(system, kAudioHardwarePropertyProcessObjectList).compactMap { o in
            guard let pid = value(o, kAudioProcessPropertyPID, pid_t(-1)), pid > 0, pid != me else { return nil }
            var buf = [CChar](repeating: 0, count: 4096)
            guard proc_pidpath(pid, &buf, 4096) > 0 else { return nil }
            let path = String(cString: buf)
            guard let r = path.range(of: ".app/") else { return nil }
            return Process(object: o, appPath: String(path[..<r.lowerBound]) + ".app")
        }
    }
}
