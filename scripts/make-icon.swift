#!/usr/bin/env swift
//
// make-icon.swift - build the FDP Browser AppIcon.appiconset from the master
// artwork (data/icon/fdp.png).
//
// The master is an opaque rounded square on a black background.  The black
// region connected to the image border is flood-filled to transparency (with a
// soft edge for anti-aliasing), the artwork is trimmed to its bounding box,
// scaled to FRACTION of the canvas (default 824/1024, the body of Apple's macOS
// icon grid) and centred on a transparent square.  Every size (16...1024 px,
// @1x and @2x) is resampled from that canvas.
//
// Usage: swift scripts/make-icon.swift [-s MASTER] [-b FRACTION] [-t THRESHOLD] [OUTPUT_DIR]
//

import AppKit
import CoreGraphics
import Foundation

let program = "make-icon"
func fail(_ m: String, _ status: Int32 = 1) -> Never {
    FileHandle.standardError.write(Data("\(program): \(m)\n".utf8))
    exit(status)
}

var source = "data/icon/fdp.png"
var body = 824.0 / 1024.0
var threshold = 40          // max(r,g,b) at or below which a border-connected pixel is background
var output = "src/swift/FDPBrowser/Resources/Assets.xcassets/AppIcon.appiconset"
var args = Array(CommandLine.arguments.dropFirst())
while let a = args.first {
    args.removeFirst()
    switch a {
    case "-h", "--help":
        print("Usage: swift scripts/make-icon.swift [-s MASTER] [-b FRACTION] [-t THRESHOLD] [OUTPUT_DIR]\n" +
              "  -s, --source     master PNG (default data/icon/fdp.png)\n" +
              "  -b, --body       artwork size as a fraction of the canvas (default 0.8047)\n" +
              "  -t, --threshold  background darkness threshold 0-255 (default 40)\n" +
              "  OUTPUT_DIR       default src/swift/FDPBrowser/Resources/Assets.xcassets/AppIcon.appiconset")
        exit(0)
    case "-s", "--source":
        if args.isEmpty { fail("missing value for \(a)", 2) }
        source = args.removeFirst()
    case "-b", "--body":
        guard let v = args.first.flatMap(Double.init), v >= 0.1, v <= 1 else { fail("--body expects 0.1-1.0", 2) }
        body = v; args.removeFirst()
    case "-t", "--threshold":
        guard let v = args.first.flatMap(Int.init), v >= 0, v <= 255 else { fail("--threshold expects 0-255", 2) }
        threshold = v; args.removeFirst()
    default:
        if a.hasPrefix("-") { fail("unknown option \(a)", 2) }
        output = a
    }
}

guard let img = NSImage(contentsOfFile: source),
      let cg = img.cgImage(forProposedRect: nil, context: nil, hints: nil) else { fail("cannot read \(source)") }
let w = cg.width, h = cg.height

// RGBA8 pixel buffer.
var px = [UInt8](repeating: 0, count: w * h * 4)
let space = CGColorSpace(name: CGColorSpace.sRGB)!
guard let ctx = CGContext(data: &px, width: w, height: h, bitsPerComponent: 8, bytesPerRow: w * 4, space: space,
                          bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue) else { fail("no bitmap context") }
ctx.draw(cg, in: CGRect(x: 0, y: 0, width: w, height: h))

@inline(__always) func dark(_ i: Int) -> Int { Int(max(px[i * 4], px[i * 4 + 1], px[i * 4 + 2])) }

// Flood fill the dark background from the border.
var bg = [Bool](repeating: false, count: w * h)
var stack: [Int] = []
for x in 0..<w { stack.append(x); stack.append((h - 1) * w + x) }
for y in 0..<h { stack.append(y * w); stack.append(y * w + w - 1) }
while let i = stack.popLast() {
    if bg[i] || dark(i) > threshold { continue }
    bg[i] = true
    let x = i % w, y = i / w
    if x > 0 { stack.append(i - 1) }
    if x < w - 1 { stack.append(i + 1) }
    if y > 0 { stack.append(i - w) }
    if y < h - 1 { stack.append(i + w) }
}
// Alpha: background transparent; pixels next to it get a ramp by darkness (anti-aliasing).
var minX = w, minY = h, maxX = 0, maxY = 0
for y in 0..<h {
    for x in 0..<w {
        let i = y * w + x
        var a = 255
        if bg[i] {
            a = 0
        } else {
            let nearBg = (x > 0 && bg[i - 1]) || (x < w - 1 && bg[i + 1]) || (y > 0 && bg[i - w]) || (y < h - 1 && bg[i + w])
            if nearBg { a = min(255, max(0, (dark(i) - threshold / 2) * 255 / max(1, threshold * 2))) }
        }
        // premultiplied
        for c in 0..<3 { px[i * 4 + c] = UInt8(Int(px[i * 4 + c]) * a / 255) }
        px[i * 4 + 3] = UInt8(a)
        if a > 0 { minX = min(minX, x); maxX = max(maxX, x); minY = min(minY, y); maxY = max(maxY, y) }
    }
}
guard maxX > minX, maxY > minY else { fail("no artwork found (threshold too high?)") }
guard let masked = ctx.makeImage(),
      let trimmed = masked.cropping(to: CGRect(x: minX, y: minY, width: maxX - minX + 1, height: maxY - minY + 1))
else { fail("cannot crop") }

func render(_ size: Int) -> Data {
    guard let c = CGContext(data: nil, width: size, height: size, bitsPerComponent: 8, bytesPerRow: 0, space: space,
                            bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue) else { fail("context \(size)") }
    c.interpolationQuality = .high
    let tw = Double(trimmed.width), th = Double(trimmed.height)
    let scale = Double(size) * body / max(tw, th)
    let dw = tw * scale, dh = th * scale
    c.draw(trimmed, in: CGRect(x: (Double(size) - dw) / 2, y: (Double(size) - dh) / 2, width: dw, height: dh))
    let rep = NSBitmapImageRep(cgImage: c.makeImage()!)
    return rep.representation(using: .png, properties: [:])!
}

try? FileManager.default.createDirectory(atPath: output, withIntermediateDirectories: true)
var images: [[String: String]] = []
for pt in [16, 32, 128, 256, 512] {
    for scale in [1, 2] {
        let px = pt * scale
        let name = "icon_\(pt)x\(pt)\(scale == 2 ? "@2x" : "").png"
        do { try render(px).write(to: URL(fileURLWithPath: output + "/" + name)) } catch { fail("write \(name): \(error)") }
        images.append(["idiom": "mac", "size": "\(pt)x\(pt)", "scale": "\(scale)x", "filename": name])
    }
}
let contents: [String: Any] = ["images": images, "info": ["author": "xcode", "version": 1]]
let json = try JSONSerialization.data(withJSONObject: contents, options: [.prettyPrinted, .sortedKeys])
try json.write(to: URL(fileURLWithPath: output + "/Contents.json"))
let catalog = (output as NSString).deletingLastPathComponent + "/Contents.json"
if !FileManager.default.fileExists(atPath: catalog) {
    try Data("{\n  \"info\" : {\n    \"author\" : \"xcode\",\n    \"version\" : 1\n  }\n}\n".utf8).write(to: URL(fileURLWithPath: catalog))
}
print("\(program): wrote \(images.count) icons to \(output) (artwork \(trimmed.width)x\(trimmed.height) from \(w)x\(h))")
