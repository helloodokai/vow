// Draws the app icon and the marble on the first screen: swift icon.swift icon.png ui/orb.png
import AppKit

let cs = CGColorSpace(name: CGColorSpace.sRGB)!
func col(_ r: CGFloat, _ g: CGFloat, _ b: CGFloat, _ a: CGFloat = 1) -> CGColor { CGColor(colorSpace: cs, components: [r, g, b, a])! }
func hex(_ v: Int, _ a: CGFloat = 1) -> CGColor { col(CGFloat(v >> 16 & 255) / 255, CGFloat(v >> 8 & 255) / 255, CGFloat(v & 255) / 255, a) }
func grad(_ cols: [CGColor], _ locs: [CGFloat]) -> CGGradient { CGGradient(colorsSpace: cs, colors: cols as CFArray, locations: locs)! }
func circle(_ c: CGPoint, _ r: CGFloat) -> CGPath { CGPath(ellipseIn: CGRect(x: c.x - r, y: c.y - r, width: 2 * r, height: 2 * r), transform: nil) }
func glow(_ ctx: CGContext, _ p: CGPoint, _ r: CGFloat, _ c: CGColor, _ clear: CGColor) {
    ctx.drawRadialGradient(grad([c, clear], [0, 1]), startCenter: p, startRadius: 0, endCenter: p, endRadius: r, options: [])
}

// A four-pointed sparkle with curved sides, centred on `c`, `r` from centre to tip.
func sparkle(_ c: CGPoint, _ r: CGFloat, pinch: CGFloat = 0.18) -> CGPath {
    let path = CGMutablePath()
    let tips = [CGPoint(x: c.x, y: c.y + r), CGPoint(x: c.x + r, y: c.y), CGPoint(x: c.x, y: c.y - r), CGPoint(x: c.x - r, y: c.y)]
    path.move(to: tips[0])
    for i in 0..<4 {
        let a = tips[i], b = tips[(i + 1) % 4]
        let ctl = CGPoint(x: c.x + (a.x + b.x - 2 * c.x) * pinch, y: c.y + (a.y + b.y - 2 * c.y) * pinch)
        path.addQuadCurve(to: b, control: ctl)
    }
    path.closeSubpath()
    return path
}

// Clear glass with a bold white sparkle inside: it shows the colour behind it, edged with light.
func marble(_ ctx: CGContext, _ c: CGPoint, _ R: CGFloat) {
    let s = R / 300
    func p(_ x: CGFloat, _ y: CGFloat) -> CGPoint { CGPoint(x: c.x + x * s, y: c.y + y * s) }

    ctx.saveGState()
    ctx.setShadow(offset: CGSize(width: 0, height: -24 * s), blur: 60 * s, color: hex(0x2a0a6b, 0.55))
    ctx.addPath(circle(c, R)); ctx.setFillColor(hex(0xffffff, 0.10)); ctx.fillPath()
    ctx.restoreGState()

    ctx.saveGState()
    ctx.addPath(circle(c, R)); ctx.clip()
    // the glass lifts the colour behind it, lighter at the bottom where light gathers
    ctx.drawLinearGradient(grad([hex(0xffffff, 0.06), hex(0xffffff, 0.22)], [0, 1]), start: p(0, 300), end: p(0, -300), options: [])
    ctx.drawRadialGradient(grad([hex(0xffffff, 0), hex(0xffffff, 0), hex(0xffffff, 0.35)], [0, 0.7, 1]),
                           startCenter: c, startRadius: 0, endCenter: c, endRadius: R, options: [])
    // a glow round the sparkle
    glow(ctx, c, 230 * s, hex(0xffe9ff, 0.55), hex(0xffd6f5, 0))
    // the sparkle, with a soft shadow so it floats inside the glass
    ctx.saveGState()
    ctx.setShadow(offset: CGSize(width: 0, height: -10 * s), blur: 28 * s, color: hex(0x3b0d7a, 0.45))
    ctx.addPath(sparkle(c, 175 * s)); ctx.setFillColor(hex(0xffffff)); ctx.fillPath()
    ctx.restoreGState()
    ctx.saveGState()
    ctx.addPath(sparkle(c, 175 * s)); ctx.clip()
    ctx.drawLinearGradient(grad([hex(0xffffff), hex(0xf1e6ff)], [0.4, 1]), start: p(0, 175), end: p(0, -175), options: [])
    ctx.restoreGState()
    // the window reflected across the top
    ctx.saveGState()
    ctx.translateBy(x: c.x - 92 * s, y: c.y + 172 * s); ctx.rotate(by: 0.5)
    ctx.addEllipse(in: CGRect(x: -128 * s, y: -46 * s, width: 256 * s, height: 92 * s)); ctx.clip()
    ctx.drawLinearGradient(grad([hex(0xffffff, 0.75), hex(0xffffff, 0)], [0, 1]), start: CGPoint(x: 0, y: 46 * s), end: CGPoint(x: 0, y: -46 * s), options: [])
    ctx.restoreGState()
    ctx.restoreGState()
    // a bright lip of light, top left and bottom right, as on liquid glass
    ctx.saveGState()
    ctx.addPath(circle(c, R - 2.5 * s)); ctx.setLineWidth(5 * s); ctx.replacePathWithStrokedPath(); ctx.clip()
    ctx.drawLinearGradient(grad([hex(0xffffff, 0.95), hex(0xffffff, 0.12), hex(0xffffff, 0.12), hex(0xffffff, 0.8)], [0, 0.4, 0.6, 1]),
                           start: p(-220, 220), end: p(220, -220), options: [])
    ctx.restoreGState()
}

func image(_ size: Int, _ draw: (CGContext) -> Void) -> NSBitmapImageRep {
    let rep = NSBitmapImageRep(bitmapDataPlanes: nil, pixelsWide: size, pixelsHigh: size, bitsPerSample: 8, samplesPerPixel: 4, hasAlpha: true, isPlanar: false, colorSpaceName: .deviceRGB, bytesPerRow: 0, bitsPerPixel: 0)!
    NSGraphicsContext.saveGraphicsState()
    NSGraphicsContext.current = NSGraphicsContext(bitmapImageRep: rep)
    draw(NSGraphicsContext.current!.cgContext)
    NSGraphicsContext.restoreGraphicsState()
    return rep
}
func save(_ rep: NSBitmapImageRep, _ path: String) {
    try! rep.representation(using: .png, properties: [:])!.write(to: URL(fileURLWithPath: path))
}

// The background colours, also used behind the marble on the first screen.
func backdrop(_ ctx: CGContext, _ r: CGRect) {
    ctx.drawLinearGradient(grad([hex(0x5b4bff), hex(0x8b3dff), hex(0xe0479e)], [0, 0.5, 1]),
                           start: CGPoint(x: r.minX, y: r.maxY), end: CGPoint(x: r.maxX, y: r.minY), options: [])
    glow(ctx, CGPoint(x: r.minX + r.width * 0.3, y: r.maxY - r.height * 0.15), r.width * 0.7, hex(0x7fd4ff, 0.55), hex(0x7fd4ff, 0))
}

let icon = image(1024) { ctx in
    let body = CGRect(x: 100, y: 100, width: 824, height: 824)
    let shape = CGPath(roundedRect: body, cornerWidth: 186, cornerHeight: 186, transform: nil)
    ctx.saveGState()
    ctx.setShadow(offset: CGSize(width: 0, height: -12), blur: 28, color: col(0, 0, 0, 0.3))
    ctx.addPath(shape); ctx.setFillColor(hex(0x6a40ff)); ctx.fillPath()
    ctx.restoreGState()
    ctx.saveGState()
    ctx.addPath(shape); ctx.clip()
    backdrop(ctx, body)
    marble(ctx, CGPoint(x: 512, y: 512), 280)
    ctx.restoreGState()
    ctx.saveGState()
    ctx.addPath(CGPath(roundedRect: body.insetBy(dx: 2, dy: 2), cornerWidth: 184, cornerHeight: 184, transform: nil))
    ctx.setLineWidth(4); ctx.replacePathWithStrokedPath(); ctx.clip()
    ctx.drawLinearGradient(grad([hex(0xffffff, 0.6), hex(0xffffff, 0.05), hex(0xffffff, 0.3)], [0, 0.5, 1]),
                           start: CGPoint(x: 100, y: 924), end: CGPoint(x: 924, y: 100), options: [])
    ctx.restoreGState()
}
save(icon, CommandLine.arguments[1])

// The marble alone, for the first screen, on a disc of the icon's colours.
save(image(512) { ctx in
    let c = CGPoint(x: 256, y: 256)
    ctx.saveGState(); ctx.addPath(circle(c, 200)); ctx.clip(); backdrop(ctx, CGRect(x: 56, y: 56, width: 400, height: 400)); ctx.restoreGState()
    marble(ctx, c, 200)
}, CommandLine.arguments[2])
