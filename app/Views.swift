import SwiftUI

extension Color {
    init(hex: Int) { self.init(.sRGB, red: Double(hex >> 16) / 255, green: Double(hex >> 8 & 255) / 255, blue: Double(hex & 255) / 255) }
    static let mint = Color(hex: 0x5CE1C2)
}

@main
struct ReMicApp: SwiftUI.App {
    @NSApplicationDelegateAdaptor(Delegate.self) private var delegate
    @StateObject private var model = Model()

    var body: some Scene {
        Window("reMic", id: "main") {
            ContentView(model: model)
                .onAppear { delegate.model = model }
        }
        .windowStyle(.hiddenTitleBar)
        .windowResizability(.contentSize)
        .commands {
            CommandGroup(after: .appInfo) {
                Button("Remove reMic Microphone…") { model.uninstall() }.disabled(!model.driverLoaded || model.installing)
            }
        }
    }
}

final class Delegate: NSObject, NSApplicationDelegate {
    @MainActor weak var model: Model?
    // Closing the window keeps the mic alive; Quit stops it.
    func applicationShouldTerminateAfterLastWindowClosed(_ app: NSApplication) -> Bool { false }
    func applicationWillTerminate(_ n: Notification) { MainActor.assumeIsolated { model?.shutdown() } }
}

struct ContentView: View {
    @ObservedObject var model: Model

    var body: some View {
        VStack(spacing: 14) {
            header
            if model.driverLoaded { controls } else { setup }
            if let e = model.error {
                Text(e).font(.caption).foregroundStyle(.orange).frame(maxWidth: .infinity, alignment: .leading)
                    .fixedSize(horizontal: false, vertical: true)
            }
        }
        .padding(.horizontal, 18).padding(.bottom, 18).padding(.top, 6)
        .frame(width: 380)
        .background {
            ZStack {
                LinearGradient(colors: [Color(hex: 0x262C3B), Color(hex: 0x181B24), Color(hex: 0x101218)], startPoint: .topLeading, endPoint: .bottomTrailing)
                RadialGradient(colors: [.mint.opacity(model.on && model.driverLoaded ? 0.16 : 0), .clear], center: .top, startRadius: 0, endRadius: 320)
            }
            .ignoresSafeArea()
            .animation(.easeInOut(duration: 0.5), value: model.on)
        }
        .tint(.mint)
        .preferredColorScheme(.dark)
    }

    private var header: some View {
        HStack(spacing: 12) {
            Image(nsImage: NSApp.applicationIconImage).resizable().frame(width: 52, height: 52)
            VStack(alignment: .leading, spacing: 2) {
                Text("reMic").font(.system(size: 20, weight: .bold, design: .rounded))
                Text(status).font(.callout).foregroundStyle(model.on && model.driverLoaded ? Color.mint : .secondary).lineLimit(1)
            }
            Spacer()
            if model.driverLoaded {
                Toggle("reMic", isOn: $model.on).toggleStyle(.switch).controlSize(.large).labelsHidden()
            }
        }
    }

    private var status: String {
        if !model.driverLoaded { return "One quick setup step" }
        if !model.on { return "Off" }
        if model.capturing { return "Live" }
        return model.selected.isEmpty ? "Pick an app below" : "Waiting for your app"
    }

    private var setup: some View {
        Card {
            VStack(alignment: .leading, spacing: 12) {
                Text("Add the reMic microphone").font(.headline)
                Text("Your Mac will get a new microphone called reMic that carries your app audio and your voice. You'll be asked for your password.")
                    .foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
                Label("Sound cuts out for a moment, so save and stop any recording first.", systemImage: "exclamationmark.circle")
                    .font(.caption).foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
                Button { model.install() } label: {
                    HStack(spacing: 8) {
                        if model.installing { ProgressView().controlSize(.small) }
                        Text(model.installing ? "Adding…" : "Add Microphone").fontWeight(.semibold)
                    }
                    .frame(maxWidth: .infinity).padding(.vertical, 10)
                    .background(Color.mint.opacity(model.installing ? 0.4 : 1), in: .rect(cornerRadius: 10))
                    .foregroundStyle(Color(hex: 0x12141B))
                }
                .buttonStyle(.plain).disabled(model.installing)
            }
        }
    }

    @ViewBuilder private var controls: some View {
        Card {
            VStack(alignment: .leading, spacing: 10) {
                Text("App audio").font(.headline)
                if model.apps.isEmpty {
                    Text("Open FL Studio, or any app that plays sound, and it will show up here.")
                        .font(.callout).foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
                } else if model.apps.count > 5 {
                    ScrollView { appList }.frame(height: 218).padding(.horizontal, -8)   // half a row peeks out
                } else { appList.padding(.horizontal, -8) }
                LevelRow(levels: model.levels, source: \.apps, gain: $model.appGain, label: "App volume")
                if model.on && model.capturing { PermissionHint(levels: model.levels) }
            }
        }
        Card {
            VStack(alignment: .leading, spacing: 10) {
                Toggle(isOn: $model.micOn) { Text("Your voice").font(.headline).frame(maxWidth: .infinity, alignment: .leading) }
                    .toggleStyle(.switch).controlSize(.small)
                if model.micOn {
                    if model.micDenied {
                        Button("Allow microphone access in System Settings…") { openPrivacy("Privacy_Microphone") }.buttonStyle(.link)
                    }
                    Picker("Microphone", selection: $model.micUID) {
                        ForEach(model.mics) { Text($0.name).tag($0.id) }
                        if !model.mics.contains(where: { $0.id == model.micUID }) { Text("Disconnected mic").tag(model.micUID) }
                    }
                    .labelsHidden()
                    LevelRow(levels: model.levels, source: \.mic, gain: $model.micGain, label: "Mic volume")
                }
            }
        }
        Card {
            VStack(alignment: .leading, spacing: 6) {
                Toggle(isOn: $model.systemMic) { Text("Use as the Mac's microphone").frame(maxWidth: .infinity, alignment: .leading) }
                    .toggleStyle(.switch).controlSize(.small)
                Text("Or leave this off and choose reMic as the microphone in ChatGPT. Wear headphones so your mic doesn't pick up the music twice.")
                    .font(.caption).foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
            }
        }
    }

    private var appList: some View {
        VStack(spacing: 2) {
            ForEach(model.apps) { app in
                let picked = model.selected.contains(app.id)
                Button {
                    if picked { model.selected.remove(app.id) } else { model.selected.insert(app.id) }
                } label: {
                    HStack(spacing: 10) {
                        Image(nsImage: app.icon).resizable().frame(width: 26, height: 26)
                        Text(app.name).lineLimit(1)
                        if !app.running { Text("not running").font(.caption).foregroundStyle(.secondary) }
                        Spacer()
                        Image(systemName: picked ? "checkmark.circle.fill" : "circle")
                            .font(.title3).foregroundStyle(picked ? Color.mint : .secondary)
                    }
                    .padding(.horizontal, 8).padding(.vertical, 6)
                    .background(picked ? Color.mint.opacity(0.1) : .clear, in: .rect(cornerRadius: 8))
                    .contentShape(.rect)
                }
                .buttonStyle(.plain)
                .accessibilityAddTraits(picked ? .isSelected : [])
            }
        }
    }
}

func openPrivacy(_ pane: String) {
    NSWorkspace.shared.open(URL(string: "x-apple.systempreferences:com.apple.preference.security?\(pane)")!)
}

struct Card<Content: View>: View {
    @ViewBuilder var content: Content
    var body: some View {
        content.padding(14).frame(maxWidth: .infinity, alignment: .leading)
            .background(.white.opacity(0.05), in: .rect(cornerRadius: 14))
            .overlay { RoundedRectangle(cornerRadius: 14).strokeBorder(.white.opacity(0.07)) }
    }
}

/// Volume slider with a live meter underneath.
struct LevelRow: View {
    @ObservedObject var levels: Levels
    let source: KeyPath<Levels, Float>
    @Binding var gain: Double
    let label: String

    var body: some View {
        let peak = levels[keyPath: source]
        let level = peak > 0 ? max(0, min(1, 1 + 20 * log10(Double(peak)) / 54)) : 0   // -54 dB ... 0 dB
        VStack(spacing: 6) {
            HStack(spacing: 10) {
                Image(systemName: gain == 0 ? "speaker.slash.fill" : "speaker.wave.2.fill").font(.caption).foregroundStyle(.secondary).frame(width: 18)
                Slider(value: $gain, in: 0...2) { Text(label) }.labelsHidden().controlSize(.small)
                Text("\(Int((gain * 100).rounded()))%").font(.caption.monospacedDigit()).foregroundStyle(.secondary).frame(width: 38, alignment: .trailing)
            }
            GeometryReader { g in
                Capsule().fill(.white.opacity(0.08))
                    .overlay(alignment: .leading) {
                        Capsule().fill(peak > 0.9 ? Color.orange : .mint).frame(width: g.size.width * level)
                    }
            }
            .frame(height: 4).accessibilityHidden(true)
        }
    }
}

/// macOS gives silence, not an error, when audio capture isn't allowed.
struct PermissionHint: View {
    @ObservedObject var levels: Levels
    var body: some View {
        if !levels.heardApps {
            HStack(spacing: 4) {
                Text("Playing but no level?").foregroundStyle(.secondary)
                Button("Allow audio capture…") { openPrivacy("Privacy_AudioCapture") }.buttonStyle(.link)
            }
            .font(.caption)
        }
    }
}
