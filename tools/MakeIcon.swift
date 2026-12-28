// Redraws the reMic logo (assets/logo-original.png is only 100 px) as an .iconset.
import AppKit

func draw(_ px: Int) -> Data {
    let rep = NSBitmapImageRep(bitmapDataPlanes: nil, pixelsWide: px, pixelsHigh: px, bitsPerSample: 8, samplesPerPixel: 4,
                               hasAlpha: true, isPlanar: false, colorSpaceName: .deviceRGB, bytesPerRow: 0, bitsPerPixel: 0)!
    let c = NSGraphicsContext(bitmapImageRep: rep)!.cgContext
    func rgb(_ h: Int) -> CGColor { CGColor(srgbRed: CGFloat(h >> 16) / 255, green: CGFloat(h >> 8 & 255) / 255, blue: CGFloat(h & 255) / 255, alpha: 1) }
    // Logo space is 800x800, y down, inset to the standard macOS icon margin.
    let s = CGFloat(px)
    c.translateBy(x: 0, y: s); c.scaleBy(x: s / 1024, y: -s / 1024)
    c.translateBy(x: 100, y: 100); c.scaleBy(x: 824 / 800, y: 824 / 800)

    c.saveGState()
    c.addPath(CGPath(roundedRect: CGRect(x: 0, y: 0, width: 800, height: 800), cornerWidth: 180, cornerHeight: 180, transform: nil))
    c.clip()
    c.drawLinearGradient(CGGradient(colorsSpace: nil, colors: [rgb(0x2F3648), rgb(0x1C1F2A), rgb(0x101218)] as CFArray, locations: [0, 0.55, 1])!,
                         start: .zero, end: CGPoint(x: 800, y: 800), options: [])
    c.restoreGState()

    c.setLineCap(.round); c.setLineJoin(.round); c.setLineWidth(30)
    c.setStrokeColor(rgb(0x5CE1C2))
    let a = atan2(138.0, 216.0)
    c.addArc(center: CGPoint(x: 400, y: 384), radius: 256, startAngle: .pi - a, endAngle: a, clockwise: false)
    c.strokePath()
    c.addLines(between: [CGPoint(x: 118, y: 462), CGPoint(x: 184, y: 522), CGPoint(x: 232, y: 445)])
    c.strokePath()

    c.setFillColor(.white); c.setStrokeColor(.white)
    c.addPath(CGPath(roundedRect: CGRect(x: 320, y: 183, width: 160, height: 304), cornerWidth: 80, cornerHeight: 80, transform: nil))
    c.fillPath()
    c.move(to: CGPoint(x: 256, y: 392)); c.addLine(to: CGPoint(x: 256, y: 414))
    c.addArc(center: CGPoint(x: 400, y: 414), radius: 144, startAngle: .pi, endAngle: 0, clockwise: true)
    c.addLine(to: CGPoint(x: 544, y: 392))
    c.move(to: CGPoint(x: 400, y: 558)); c.addLine(to: CGPoint(x: 400, y: 640))
    c.move(to: CGPoint(x: 319, y: 640)); c.addLine(to: CGPoint(x: 481, y: 640))
    c.strokePath()
    return rep.representation(using: .png, properties: [:])!
}

let dir = URL(fileURLWithPath: CommandLine.arguments[1])
try FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
for pt in [16, 32, 128, 256, 512] {
    try draw(pt).write(to: dir.appending(path: "icon_\(pt)x\(pt).png"))
    try draw(pt * 2).write(to: dir.appending(path: "icon_\(pt)x\(pt)@2x.png"))
}
