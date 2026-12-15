// Draws icon.png, the app icon: swift icon.swift icon.png
import AppKit
let S: CGFloat = 1024
let rep = NSBitmapImageRep(bitmapDataPlanes: nil, pixelsWide: 1024, pixelsHigh: 1024, bitsPerSample: 8, samplesPerPixel: 4, hasAlpha: true, isPlanar: false, colorSpaceName: .deviceRGB, bytesPerRow: 0, bitsPerPixel: 0)!
NSGraphicsContext.saveGraphicsState()
NSGraphicsContext.current = NSGraphicsContext(bitmapImageRep: rep)
let ctx = NSGraphicsContext.current!.cgContext
let cs = CGColorSpace(name: CGColorSpace.sRGB)!
func col(_ r: CGFloat, _ g: CGFloat, _ b: CGFloat, _ a: CGFloat = 1) -> CGColor { CGColor(colorSpace: cs, components: [r, g, b, a])! }
func grad(_ cols: [CGColor], _ locs: [CGFloat]) -> CGGradient { CGGradient(colorsSpace: cs, colors: cols as CFArray, locations: locs)! }
func circle(_ c: CGPoint, _ r: CGFloat) -> CGPath { CGPath(ellipseIn: CGRect(x: c.x - r, y: c.y - r, width: 2 * r, height: 2 * r), transform: nil) }

// body: Apple icon grid, 824 square, continuous-ish corners
let body = CGRect(x: 100, y: 100, width: 824, height: 824)
let shape = CGPath(roundedRect: body, cornerWidth: 186, cornerHeight: 186, transform: nil)
ctx.saveGState()
ctx.setShadow(offset: CGSize(width: 0, height: -14), blur: 30, color: col(0, 0, 0, 0.45))
ctx.addPath(shape); ctx.setFillColor(col(0.05, 0.05, 0.08)); ctx.fillPath()
ctx.restoreGState()
ctx.saveGState()
ctx.addPath(shape); ctx.clip()
ctx.drawLinearGradient(grad([col(0.16, 0.17, 0.24), col(0.06, 0.06, 0.10)], [0, 1]), start: CGPoint(x: 512, y: 924), end: CGPoint(x: 512, y: 100), options: [])
// soft colour glow behind the lens
ctx.drawRadialGradient(grad([col(0.36, 0.30, 0.95, 0.55), col(0.36, 0.30, 0.95, 0)], [0, 1]), startCenter: CGPoint(x: 512, y: 500), startRadius: 0, endCenter: CGPoint(x: 512, y: 500), endRadius: 470, options: [])
// top sheen
ctx.drawLinearGradient(grad([col(1, 1, 1, 0.10), col(1, 1, 1, 0)], [0, 1]), start: CGPoint(x: 512, y: 924), end: CGPoint(x: 512, y: 700), options: [])
ctx.restoreGState()
// inner hairline
ctx.addPath(CGPath(roundedRect: body.insetBy(dx: 1.5, dy: 1.5), cornerWidth: 185, cornerHeight: 185, transform: nil))
ctx.setStrokeColor(col(1, 1, 1, 0.12)); ctx.setLineWidth(3); ctx.strokePath()

let c = CGPoint(x: 512, y: 512)
// lens shadow
ctx.saveGState()
ctx.setShadow(offset: CGSize(width: 0, height: -18), blur: 40, color: col(0, 0, 0, 0.6))
ctx.addPath(circle(c, 300)); ctx.setFillColor(col(0.1, 0.1, 0.12)); ctx.fillPath()
ctx.restoreGState()
// metal ring
ctx.saveGState(); ctx.addPath(circle(c, 300)); ctx.clip()
ctx.drawLinearGradient(grad([col(0.92, 0.93, 0.96), col(0.55, 0.57, 0.62), col(0.22, 0.23, 0.27), col(0.60, 0.62, 0.68)], [0, 0.45, 0.8, 1]), start: CGPoint(x: 330, y: 820), end: CGPoint(x: 700, y: 200), options: [])
ctx.restoreGState()
// knurled grip ticks
ctx.saveGState()
for i in 0..<72 {
    let a = CGFloat(i) / 72 * 2 * .pi
    ctx.move(to: CGPoint(x: c.x + cos(a) * 282, y: c.y + sin(a) * 282))
    ctx.addLine(to: CGPoint(x: c.x + cos(a) * 296, y: c.y + sin(a) * 296))
}
ctx.setStrokeColor(col(0, 0, 0, 0.22)); ctx.setLineWidth(4); ctx.strokePath()
ctx.restoreGState()
// barrel
ctx.addPath(circle(c, 262)); ctx.setFillColor(col(0.05, 0.05, 0.07)); ctx.fillPath()
for (r, a) in [(240.0, 0.10), (212.0, 0.08), (186.0, 0.12)] {
    ctx.addPath(circle(c, CGFloat(r))); ctx.setStrokeColor(col(1, 1, 1, CGFloat(a))); ctx.setLineWidth(2.5); ctx.strokePath()
}
// glass
let glassR: CGFloat = 176
ctx.saveGState(); ctx.addPath(circle(c, glassR)); ctx.clip()
ctx.drawRadialGradient(grad([col(0.10, 0.75, 0.95), col(0.25, 0.30, 0.90), col(0.30, 0.10, 0.55), col(0.04, 0.03, 0.10)], [0, 0.35, 0.7, 1]),
                       startCenter: CGPoint(x: 470, y: 560), startRadius: 0, endCenter: c, endRadius: glassR, options: [.drawsAfterEndLocation])
// iris
ctx.addPath(circle(c, 70)); ctx.setFillColor(col(0.02, 0.02, 0.05, 0.92)); ctx.fillPath()
// rainbow coating sheen
ctx.drawRadialGradient(grad([col(1.0, 0.35, 0.65, 0.0), col(1.0, 0.35, 0.65, 0.35), col(0.3, 1.0, 0.6, 0.0)], [0.6, 0.8, 1.0]),
                       startCenter: CGPoint(x: 560, y: 450), startRadius: 0, endCenter: CGPoint(x: 560, y: 450), endRadius: 200, options: [])
// specular highlights
ctx.saveGState()
ctx.translateBy(x: 430, y: 610); ctx.rotate(by: 0.6)
ctx.addEllipse(in: CGRect(x: -70, y: -30, width: 140, height: 60))
ctx.clip()
ctx.drawRadialGradient(grad([col(1, 1, 1, 0.95), col(1, 1, 1, 0)], [0, 1]), startCenter: .zero, startRadius: 0, endCenter: .zero, endRadius: 75, options: [])
ctx.restoreGState()
ctx.addPath(circle(CGPoint(x: 590, y: 430), 16)); ctx.setFillColor(col(1, 1, 1, 0.55)); ctx.fillPath()
ctx.restoreGState()
// glass rim
ctx.addPath(circle(c, glassR)); ctx.setStrokeColor(col(1, 1, 1, 0.25)); ctx.setLineWidth(3); ctx.strokePath()

// recording light
let dot = CGPoint(x: 790, y: 790)
ctx.drawRadialGradient(grad([col(1, 0.25, 0.25, 0.6), col(1, 0.25, 0.25, 0)], [0, 1]), startCenter: dot, startRadius: 0, endCenter: dot, endRadius: 60, options: [])
ctx.addPath(circle(dot, 22)); ctx.setFillColor(col(1, 0.23, 0.19)); ctx.fillPath()
ctx.addPath(circle(CGPoint(x: dot.x - 6, y: dot.y + 7), 7)); ctx.setFillColor(col(1, 1, 1, 0.6)); ctx.fillPath()

NSGraphicsContext.restoreGraphicsState()
try! rep.representation(using: .png, properties: [:])!.write(to: URL(fileURLWithPath: CommandLine.arguments[1]))
