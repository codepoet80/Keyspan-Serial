// Draws the app's icon, a nine-pin serial plug, and writes it as an iconset:
//   swift tools/make-icon.swift build/AppIcon.iconset && iconutil -c icns build/AppIcon.iconset -o src/AppIcon.icns
import AppKit

func gray(_ w: CGFloat) -> NSColor { NSColor(srgbRed: w, green: w, blue: w * 1.02, alpha: 1) }

// The plug's D shape, wider at the top, with round corners
func plug(_ width: CGFloat, _ height: CGFloat, _ slant: CGFloat, _ radius: CGFloat) -> NSBezierPath {
	let c = CGPoint(x: 512, y: 512), w = width / 2, h = height / 2
	let corners = [CGPoint(x: c.x - w, y: c.y + h), CGPoint(x: c.x + w, y: c.y + h),
		CGPoint(x: c.x + w - slant, y: c.y - h), CGPoint(x: c.x - w + slant, y: c.y - h)]
	let path = CGMutablePath()
	path.move(to: CGPoint(x: c.x, y: c.y + h))
	for i in 1...4 { path.addArc(tangent1End: corners[i % 4], tangent2End: corners[(i + 1) % 4], radius: radius) }
	path.closeSubpath()
	return NSBezierPath(cgPath: path)
}

func circle(_ x: CGFloat, _ y: CGFloat, _ r: CGFloat) -> NSBezierPath { NSBezierPath(ovalIn: NSRect(x: x - r, y: y - r, width: 2 * r, height: 2 * r)) }

func draw(small: Bool) {
	// Apple's grid: 824 of 1024 points, with room for the shadow
	let tile = NSBezierPath(roundedRect: NSRect(x: 100, y: 100, width: 824, height: 824), xRadius: 185, yRadius: 185)
	NSGraphicsContext.saveGraphicsState()
	let shadow = NSShadow()
	shadow.shadowColor = NSColor.black.withAlphaComponent(0.3); shadow.shadowBlurRadius = 20; shadow.shadowOffset = NSSize(width: 0, height: -10)
	shadow.set()
	NSColor(srgbRed: 0.10, green: 0.42, blue: 0.40, alpha: 1).setFill(); tile.fill()
	NSGraphicsContext.restoreGraphicsState()
	NSGradient(starting: NSColor(srgbRed: 0.20, green: 0.62, blue: 0.56, alpha: 1),
		ending: NSColor(srgbRed: 0.05, green: 0.30, blue: 0.33, alpha: 1))!.draw(in: tile, angle: -90)

	if !small {      // the screws at the sides
		for x in [CGFloat(172), 852] {
			NSGradient(starting: gray(0.95), ending: gray(0.62))!.draw(in: circle(x, 512, 36), angle: -90)
			gray(0.35).setFill(); circle(x, 512, 16).fill()
		}
	}
	let shell = small ? plug(720, 440, 80, 100) : plug(600, 340, 56, 84)
	NSGradient(starting: gray(0.98), ending: gray(0.66))!.draw(in: shell, angle: -90)
	let inside = small ? plug(620, 340, 64, 64) : plug(536, 276, 48, 60)
	NSGradient(starting: gray(0.10), ending: gray(0.22))!.draw(in: inside, angle: -90)

	let step: CGFloat = small ? 112 : 92, r: CGFloat = small ? 36 : 27, dy: CGFloat = small ? 66 : 52
	for (count, y) in [(5, 512 + dy), (4, 512 - dy)] {
		for i in 0..<count {
			let x = 512 + (CGFloat(i) - CGFloat(count - 1) / 2) * step
			NSGradient(starting: NSColor(srgbRed: 1, green: 0.88, blue: 0.52, alpha: 1),
				ending: NSColor(srgbRed: 0.82, green: 0.60, blue: 0.18, alpha: 1))!.draw(in: circle(x, y, r), angle: -90)
		}
	}
}

let folder = CommandLine.arguments[1]
try FileManager.default.createDirectory(atPath: folder, withIntermediateDirectories: true)
for size in [16, 32, 128, 256, 512] {
	for scale in [1, 2] {
		let pixels = size * scale
		let rep = NSBitmapImageRep(bitmapDataPlanes: nil, pixelsWide: pixels, pixelsHigh: pixels, bitsPerSample: 8, samplesPerPixel: 4,
			hasAlpha: true, isPlanar: false, colorSpaceName: .deviceRGB, bytesPerRow: 0, bitsPerPixel: 0)!
		NSGraphicsContext.current = NSGraphicsContext(bitmapImageRep: rep)
		NSGraphicsContext.current!.cgContext.scaleBy(x: CGFloat(pixels) / 1024, y: CGFloat(pixels) / 1024)
		draw(small: pixels <= 32)
		NSGraphicsContext.current!.flushGraphics()
		let name = "icon_\(size)x\(size)" + (scale == 2 ? "@2x" : "") + ".png"
		try rep.representation(using: .png, properties: [:])!.write(to: URL(fileURLWithPath: folder + "/" + name))
	}
}
