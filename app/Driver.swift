import AppKit

/// Installs the bundled virtual microphone. macOS asks for an admin password.
enum Driver {
    private static let target = "/Library/Audio/Plug-Ins/HAL/reMic.driver"

    static var isLoaded: Bool { HAL.device(uid: Engine.feedUID) != nil }

    @Sendable static func install() throws {
        guard let src = Bundle.main.url(forResource: "reMic", withExtension: "driver")?.path else {
            throw Engine.Failure(errorDescription: "The driver is missing from the app bundle.")
        }
        let q = "'" + src.replacingOccurrences(of: "'", with: "'\\''") + "'"
        try runAsAdmin("mkdir -p /Library/Audio/Plug-Ins/HAL && rm -rf \(target) && cp -R \(q) \(target) && chown -R root:wheel \(target) && chmod -R go-w \(target) && killall -9 coreaudiod",
                       prompt: "reMic needs to add its microphone to your Mac.")
    }

    @Sendable static func uninstall() throws {
        try runAsAdmin("rm -rf \(target) && killall -9 coreaudiod", prompt: "reMic will remove its microphone from your Mac.")
    }

    private static func runAsAdmin(_ cmd: String, prompt: String) throws {
        func lit(_ s: String) -> String { "\"" + s.replacingOccurrences(of: "\\", with: "\\\\").replacingOccurrences(of: "\"", with: "\\\"") + "\"" }
        let p = Process(), err = Pipe()
        p.executableURL = URL(fileURLWithPath: "/usr/bin/osascript")
        p.arguments = ["-e", "do shell script \(lit(cmd)) with prompt \(lit(prompt)) with administrator privileges"]
        p.standardError = err
        try p.run()
        let text = String(decoding: err.fileHandleForReading.readDataToEndOfFile(), as: UTF8.self)
        p.waitUntilExit()
        if p.terminationStatus != 0 {
            if text.contains("-128") { throw CancellationError() }
            throw Engine.Failure(errorDescription: text.trimmingCharacters(in: .whitespacesAndNewlines))
        }
    }
}
