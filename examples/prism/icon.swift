// Draws the app icon: swift icon.swift icon.png
// A white tile and one ring in the app's only colour: the lens, glowing as it does while the model looks.
import AppKit
import CoreImage

let cs = CGColorSpace(name: CGColorSpace.sRGB)!
func hex(_ v: Int, _ a: CGFloat = 1) -> CGColor {
    CGColor(colorSpace: cs, components: [CGFloat(v >> 16 & 255) / 255, CGFloat(v >> 8 & 255) / 255, CGFloat(v & 255) / 255, a])!
}
func grad(_ cols: [CGColor], _ locs: [CGFloat]) -> CGGradient { CGGradient(colorsSpace: cs, colors: cols as CFArray, locations: locs)! }
let stops: [(CGFloat, Int)] = [(0, 0xff9f0a), (0.2, 0xff375f), (0.42, 0xbf5af2), (0.64, 0x0a84ff), (0.8, 0x64d2ff), (0.92, 0xffd60a), (1, 0xff9f0a)]
// The spectrum's colour at t, 0 to 1 round the circle.
func spectrum(_ t: CGFloat) -> CGColor {
    var i = 0
    while i < stops.count - 2 && t > stops[i + 1].0 { i += 1 }
    let (t0, a) = stops[i], (t1, b) = stops[i + 1]
    let k = (t - t0) / (t1 - t0)
    func ch(_ v: Int, _ s: Int) -> CGFloat { CGFloat(v >> s & 255) / 255 }
    func mix(_ s: Int) -> CGFloat { ch(a, s) + (ch(b, s) - ch(a, s)) * k }
    return CGColor(colorSpace: cs, components: [mix(16), mix(8), mix(0), 1])!
}
let S = 1024, c = CGPoint(x: 512, y: 512)

func bitmap(_ draw: (CGContext) -> Void) -> CGImage {
    let ctx = CGContext(data: nil, width: S, height: S, bitsPerComponent: 8, bytesPerRow: 0, space: cs, bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)!
    draw(ctx)
    return ctx.makeImage()!
}
// The ring, filled with the spectrum around its centre.
func ring(_ ctx: CGContext, radius: CGFloat, width: CGFloat) {
    ctx.saveGState()
    ctx.addEllipse(in: CGRect(x: c.x - radius, y: c.y - radius, width: 2 * radius, height: 2 * radius))
    ctx.setLineWidth(width); ctx.replacePathWithStrokedPath(); ctx.clip()
    let n = 720
    for i in 0..<n {
        let a0 = CGFloat(i) / CGFloat(n) * 2 * .pi + .pi / 2, a1 = CGFloat(i + 2) / CGFloat(n) * 2 * .pi + .pi / 2
        ctx.move(to: c)
        ctx.addArc(center: c, radius: radius + width, startAngle: a0, endAngle: a1, clockwise: false)
        ctx.closePath()
        ctx.setFillColor(spectrum(CGFloat(i) / CGFloat(n))); ctx.fillPath()
    }
    ctx.restoreGState()
}
func blurred(_ image: CGImage, _ radius: Double) -> CGImage {
    let input = CIImage(cgImage: image)
    let out = input.clampedToExtent().applyingGaussianBlur(sigma: radius).cropped(to: input.extent)
    return CIContext().createCGImage(out, from: input.extent)!
}

let glow = blurred(bitmap { ring($0, radius: 222, width: 70) }, 46)

let icon = bitmap { ctx in
    let body = CGRect(x: 100, y: 100, width: 824, height: 824)
    let shape = CGPath(roundedRect: body, cornerWidth: 186, cornerHeight: 186, transform: nil)
    ctx.saveGState()
    ctx.setShadow(offset: CGSize(width: 0, height: -10), blur: 26, color: hex(0x000000, 0.22))
    ctx.addPath(shape); ctx.setFillColor(hex(0xffffff)); ctx.fillPath()
    ctx.restoreGState()
    ctx.saveGState()
    ctx.addPath(shape); ctx.clip()
    ctx.drawLinearGradient(grad([hex(0xffffff), hex(0xf2f2f4)], [0, 1]), start: CGPoint(x: 512, y: 924), end: CGPoint(x: 512, y: 100), options: [])
    ctx.setAlpha(0.55); ctx.draw(glow, in: CGRect(x: 0, y: 0, width: S, height: S)); ctx.setAlpha(1)
    ring(ctx, radius: 222, width: 58)
    ctx.restoreGState()
    ctx.addPath(CGPath(roundedRect: body.insetBy(dx: 1, dy: 1), cornerWidth: 185, cornerHeight: 185, transform: nil))
    ctx.setStrokeColor(hex(0x000000, 0.08)); ctx.setLineWidth(2); ctx.strokePath()
}
let rep = NSBitmapImageRep(cgImage: icon)
try! rep.representation(using: .png, properties: [:])!.write(to: URL(fileURLWithPath: CommandLine.arguments[1]))
