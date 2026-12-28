import AppKit
import AVFoundation
import CoreAudio
import SwiftUI

@MainActor
final class Model: ObservableObject {
    struct App: Identifiable { let id: String; let name: String; let icon: NSImage; let running: Bool }

    @Published var driverLoaded = Driver.isLoaded
    @Published var installing = false
    @Published var apps: [App] = []
    @Published var mics: [HAL.Mic] = []
    @Published var error: String?
    @Published var capturing = false
    @Published var micDenied = false

    @Published var on: Bool { didSet { save("on", on); if on { askForMic() }; sync(); applySystemMic() } }
    @Published var selected: Set<String> { didSet { save("apps", Array(selected)); sync() } }
    @Published var micOn: Bool { didSet { save("micOn", micOn); if micOn && on { askForMic() }; sync() } }
    @Published var micUID: String { didSet { save("micUID", micUID); sync() } }
    @Published var appGain: Double { didSet { save("appGain", appGain); RMSourceSetGain(RMApps, Float(appGain)) } }
    @Published var micGain: Double { didSet { save("micGain", micGain); RMSourceSetGain(RMMic, Float(micGain)) } }
    @Published var systemMic: Bool { didSet { save("systemMic", systemMic); applySystemMic() } }

    let levels = Levels()

    private let engine = Engine()
    private let queue = DispatchQueue(label: "app.remic.engine")
    private var timers: [Timer] = []
    private var previousMic: String?
    private var iconCache: [String: NSImage] = [:]
    private var pickedDefaults = false

    init() {
        let d = UserDefaults.standard
        d.register(defaults: ["micOn": true, "appGain": 1.0, "micGain": 1.0])
        on = d.bool(forKey: "on")
        selected = Set(d.stringArray(forKey: "apps") ?? [])
        pickedDefaults = d.object(forKey: "apps") != nil
        micOn = d.bool(forKey: "micOn")
        micUID = d.string(forKey: "micUID") ?? ""
        appGain = d.double(forKey: "appGain")
        micGain = d.double(forKey: "micGain")
        systemMic = d.bool(forKey: "systemMic")
        previousMic = d.string(forKey: "previousMic")
        RMSourceSetGain(RMApps, Float(appGain))
        RMSourceSetGain(RMMic, Float(micGain))

        // Core Audio was restarted: every object we hold is gone.
        var a = HAL.address(kAudioHardwarePropertyServiceRestarted)
        AudioObjectAddPropertyListenerBlock(HAL.system, &a, queue) { [engine] _, _ in engine.stop() }

        refresh()
        if on { askForMic() }
        applySystemMic()
        // Polling keeps up with apps launching, mics unplugging and rate changes in one place.
        timers.append(.scheduledTimer(withTimeInterval: 1.5, repeats: true) { [weak self] _ in MainActor.assumeIsolated { self?.refresh() } })
        timers.append(.scheduledTimer(withTimeInterval: 1 / 24, repeats: true) { [weak self] _ in MainActor.assumeIsolated { self?.tick() } })
    }

    private func save(_ key: String, _ value: Any) { UserDefaults.standard.set(value, forKey: key) }

    private func tick() {
        guard on || levels.apps > 0 || levels.mic > 0 else { return }
        levels.apps = max(RMSourceTakePeak(RMApps), levels.apps * 0.86)
        levels.mic = max(RMSourceTakePeak(RMMic), levels.mic * 0.86)
        if levels.apps < 0.001 { levels.apps = 0 }
        if levels.mic < 0.001 { levels.mic = 0 }
    }

    // MARK: State

    private func refresh() {
        let loaded = Driver.isLoaded
        if loaded != driverLoaded { driverLoaded = loaded; if loaded { applySystemMic() } }

        let found = HAL.microphones()
        if found != mics { mics = found }
        if micUID.isEmpty, let first = found.first(where: { HAL.device(uid: $0.id) == HAL.defaultInput }) ?? found.first { micUID = first.id }

        refreshApps()
        sync()
    }

    private func refreshApps() {
        let audible = Set(HAL.processes().map(\.appPath))
        var running: [String: String] = [:]
        for app in NSWorkspace.shared.runningApplications where app.activationPolicy == .regular {
            guard let path = app.bundleURL?.path, audible.contains(path) else { continue }
            let id = app.bundleIdentifier ?? ""
            // Feeding an assistant its own voice would make it talk to itself.
            if id.hasPrefix("com.openai.") || app.processIdentifier == getpid() { continue }
            running[path] = app.localizedName ?? URL(fileURLWithPath: path).deletingPathExtension().lastPathComponent
            if !pickedDefaults && id.hasPrefix("com.image-line.") { selected.insert(path) }
        }
        let paths = Set(running.keys).union(selected.filter { FileManager.default.fileExists(atPath: $0) })
        let next = paths.map { p in
            App(id: p, name: running[p] ?? URL(fileURLWithPath: p).deletingPathExtension().lastPathComponent, icon: icon(p), running: running[p] != nil)
        }.sorted { a, b in
            let (x, y) = (selected.contains(a.id), selected.contains(b.id))   // picked apps first
            return x != y ? x : a.name.localizedStandardCompare(b.name) == .orderedAscending
        }
        if next.map({ "\($0.id)\($0.running)" }) != apps.map({ "\($0.id)\($0.running)" }) { apps = next }
    }

    private func icon(_ path: String) -> NSImage {
        if let i = iconCache[path] { return i }
        let i = NSWorkspace.shared.icon(forFile: path)
        iconCache[path] = i
        return i
    }

    private func sync() {
        micDenied = [.denied, .restricted].contains(AVCaptureDevice.authorizationStatus(for: .audio))
        let useMic = micOn && AVCaptureDevice.authorizationStatus(for: .audio) == .authorized && !micUID.isEmpty
        let config = Engine.Config(apps: selected, micUID: useMic ? micUID : nil)
        let run = on && driverLoaded
        queue.async { [engine] in
            var message: String?, active = false
            if run { do { active = try engine.sync(config) } catch { message = error.localizedDescription } } else { engine.stop() }
            DispatchQueue.main.async { [message, active] in
                if self.error != message { self.error = message }
                if self.capturing != active { self.capturing = active }
            }
        }
    }

    private func askForMic() {
        guard micOn, AVCaptureDevice.authorizationStatus(for: .audio) == .notDetermined else { return }
        AVCaptureDevice.requestAccess(for: .audio) { _ in DispatchQueue.main.async { self.sync() } }
    }

    /// Makes reMic the Mac's default input while on, and puts the old one back after.
    private func applySystemMic() {
        guard let mine = HAL.device(uid: Engine.micUID) else { return }
        let current = HAL.defaultInput
        if on && systemMic {
            guard current != mine else { return }
            previousMic = HAL.string(current, kAudioDevicePropertyDeviceUID)
            save("previousMic", previousMic ?? "")
            HAL.setDefaultInput(mine)
        } else if current == mine, let id = previousMic.flatMap(HAL.device(uid:)) ?? HAL.device(uid: micUID) {
            HAL.setDefaultInput(id)
        }
    }

    func shutdown() {
        let keep = on
        on = false
        save("on", keep)
        queue.sync { engine.stop() }
    }

    // MARK: Driver

    func install() { runDriverTask(expectLoaded: true, Driver.install) }
    func uninstall() { on = false; runDriverTask(expectLoaded: false, Driver.uninstall) }

    private func runDriverTask(expectLoaded: Bool, _ work: @escaping @Sendable () throws -> Void) {
        guard !installing else { return }
        installing = true; error = nil
        Task.detached {
            var failure: String?
            do {
                try work()
                for _ in 0..<40 where Driver.isLoaded != expectLoaded { try await Task.sleep(for: .milliseconds(500)) }
                if Driver.isLoaded != expectLoaded { failure = "Core Audio hasn't picked up the change. Restart your Mac and open reMic again." }
            } catch is CancellationError {
            } catch { failure = error.localizedDescription }
            await MainActor.run { [failure] in
                self.installing = false
                self.refresh()
                if let failure { self.error = failure }
            }
        }
    }
}

/// Separate from Model so 24 fps meter updates don't redraw the whole window.
@MainActor
final class Levels: ObservableObject {
    @Published var apps: Float = 0 { didSet { if apps > 0 && !heardApps { heardApps = true } } }
    @Published private(set) var heardApps = false   // @State would need full Xcode to build
    @Published var mic: Float = 0
}
