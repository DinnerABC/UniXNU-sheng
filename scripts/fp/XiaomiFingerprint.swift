// SPDX-License-Identifier: BSD-2-Clause-Patent
import AppKit
import Foundation
import Darwin
import CoreGraphics
import QuartzCore

// MARK: - Dynamic Island Style Top Capsule for Fingerprint Auth Prompts
enum IslandTone {
    case waiting
    case working
    case success
    case failure
}

private final class DynamicIslandGlyphView: NSView {
    private var tone: IslandTone = .waiting
    private var animPhase: CGFloat = 0
    private var timer: Timer?

    override init(frame frameRect: NSRect) {
        super.init(frame: frameRect)
        wantsLayer = true
    }
    required init?(coder: NSCoder) { fatalError() }
    deinit { timer?.invalidate() }

    func setTone(_ newTone: IslandTone) {
        tone = newTone
        animPhase = 0
        if timer == nil {
            timer = Timer.scheduledTimer(withTimeInterval: 1.0 / 60.0, repeats: true) { [weak self] _ in
                guard let self = self else { return }
                self.animPhase += 0.06
                if self.animPhase > .pi * 2 { self.animPhase -= .pi * 2 }
                self.needsDisplay = true
            }
        }
        needsDisplay = true
    }

    func stop() {
        timer?.invalidate()
        timer = nil
    }

    override func draw(_ dirtyRect: NSRect) {
        super.draw(dirtyRect)
        guard let c = NSGraphicsContext.current?.cgContext else { return }
        let cx = bounds.midX
        let cy = bounds.midY
        let r = min(bounds.width, bounds.height) * 0.42

        let color: NSColor
        switch tone {
        case .waiting: color = NSColor(calibratedRed: 1.0, green: 0.46, blue: 0.16, alpha: 1.0)
        case .working: color = NSColor(calibratedRed: 0.24, green: 0.68, blue: 1.0, alpha: 1.0)
        case .success: color = NSColor(calibratedRed: 0.20, green: 0.85, blue: 0.48, alpha: 1.0)
        case .failure: color = NSColor(calibratedRed: 1.0, green: 0.34, blue: 0.34, alpha: 1.0)
        }

        // Soft tinted disc
        c.saveGState()
        c.addEllipse(in: CGRect(x: cx - r, y: cy - r, width: r * 2, height: r * 2))
        c.setFillColor(color.withAlphaComponent(0.16).cgColor)
        c.fillPath()
        c.restoreGState()

        // Outer ring (breathing for waiting, rotating arc for working, solid glow for success/failure)
        c.saveGState()
        c.setLineCap(.round)
        c.setLineWidth(2.2)
        switch tone {
        case .waiting:
            let pulse = 0.45 + 0.55 * (0.5 + 0.5 * sin(animPhase))
            c.setStrokeColor(color.withAlphaComponent(pulse).cgColor)
            c.addEllipse(in: CGRect(x: cx - r, y: cy - r, width: r * 2, height: r * 2))
            c.strokePath()
        case .working:
            c.setStrokeColor(color.withAlphaComponent(0.24).cgColor)
            c.addEllipse(in: CGRect(x: cx - r, y: cy - r, width: r * 2, height: r * 2))
            c.strokePath()
            c.setStrokeColor(color.cgColor)
            c.addArc(center: CGPoint(x: cx, y: cy), radius: r, startAngle: -animPhase, endAngle: -animPhase + .pi * 0.85, clockwise: false)
            c.strokePath()
        case .success, .failure:
            c.setStrokeColor(color.withAlphaComponent(0.85).cgColor)
            c.addEllipse(in: CGRect(x: cx - r, y: cy - r, width: r * 2, height: r * 2))
            c.strokePath()
        }
        c.restoreGState()

        // Inner glyph
        c.saveGState()
        c.setStrokeColor(color.cgColor)
        c.setLineCap(.round)
        c.setLineJoin(.round)
        switch tone {
        case .waiting, .working:
            // Mini concentric fingerprint arcs
            c.setLineWidth(1.7)
            for (idx, rad) in [CGFloat(3.5), CGFloat(6.5), CGFloat(9.5)].enumerated() {
                let start: CGFloat = idx == 0 ? -2.2 : (idx == 1 ? -2.6 : -2.3)
                let end: CGFloat = idx == 0 ? 0.6 : (idx == 1 ? 0.35 : -0.35)
                c.addArc(center: CGPoint(x: cx, y: cy - 1), radius: rad, startAngle: start, endAngle: end, clockwise: false)
                c.strokePath()
            }
        case .success:
            c.setLineWidth(2.4)
            c.move(to: CGPoint(x: cx - 5.5, y: cy - 0.5))
            c.addLine(to: CGPoint(x: cx - 1.5, y: cy - 4.5))
            c.addLine(to: CGPoint(x: cx + 6.0, y: cy + 4.5))
            c.strokePath()
        case .failure:
            c.setLineWidth(2.3)
            c.move(to: CGPoint(x: cx - 4.5, y: cy - 4.5))
            c.addLine(to: CGPoint(x: cx + 4.5, y: cy + 4.5))
            c.move(to: CGPoint(x: cx + 4.5, y: cy - 4.5))
            c.addLine(to: CGPoint(x: cx - 4.5, y: cy + 4.5))
            c.strokePath()
        }
        c.restoreGState()
    }
}

private final class DynamicIslandPillView: NSView {
    override func draw(_ dirtyRect: NSRect) {
        super.draw(dirtyRect)
        guard let c = NSGraphicsContext.current?.cgContext else { return }
        let inset = bounds.insetBy(dx: 1, dy: 1)
        let radius = inset.height / 2.0
        let path = CGPath(roundedRect: inset, cornerWidth: radius, cornerHeight: radius, transform: nil)
        c.saveGState()
        c.addPath(path)
        c.setFillColor(NSColor(calibratedRed: 0.06, green: 0.07, blue: 0.10, alpha: 0.94).cgColor)
        c.fillPath()
        c.addPath(path)
        c.setStrokeColor(NSColor(calibratedWhite: 1.0, alpha: 0.16).cgColor)
        c.setLineWidth(1.0)
        c.strokePath()
        c.restoreGState()
    }
}

// Desktop feedback for external CTK requests. Reading this file cannot start or
// authorize an operation. Native loginwindow owns the secure lock-screen UI.
final class FingerprintAuthPrompt {
    private var timer: Timer?
    private var panel: NSPanel?
    private let pill = DynamicIslandPillView(frame: .zero)
    private let glyph = DynamicIslandGlyphView(frame: NSRect(x: 0, y: 0, width: 34, height: 34))
    private let title = NSTextField(labelWithString: "")
    private let detail = NSTextField(labelWithString: "")
    private let started = ProcessInfo.processInfo.systemUptime
    private var last = ""
    private var dismissAt: Double = 0
    private var visible = false

    init() {
        timer = Timer.scheduledTimer(withTimeInterval: 0.10, repeats: true) { [weak self] _ in self?.poll() }
    }
    deinit { timer?.invalidate(); glyph.stop() }

    private func ensurePanel() -> NSPanel {
        if let existing = panel { return existing }
        let width: CGFloat = 316
        let height: CGFloat = 54
        let window = NSPanel(contentRect: NSRect(x: 0, y: 0, width: width, height: height),
                             styleMask: [.borderless, .nonactivatingPanel], backing: .buffered, defer: false)
        window.level = .statusBar
        window.isOpaque = false
        window.backgroundColor = .clear
        window.hasShadow = true
        window.ignoresMouseEvents = true
        window.hidesOnDeactivate = false
        window.collectionBehavior = [.canJoinAllSpaces, .fullScreenAuxiliary, .stationary, .ignoresCycle]

        pill.frame = NSRect(x: 0, y: 0, width: width, height: height)
        pill.autoresizingMask = [.width, .height]
        pill.wantsLayer = true

        glyph.translatesAutoresizingMaskIntoConstraints = false
        glyph.widthAnchor.constraint(equalToConstant: 34).isActive = true
        glyph.heightAnchor.constraint(equalToConstant: 34).isActive = true

        title.font = .systemFont(ofSize: 13.5, weight: .semibold)
        title.textColor = .white
        title.lineBreakMode = .byTruncatingTail
        detail.font = .systemFont(ofSize: 11.5, weight: .regular)
        detail.textColor = NSColor(calibratedWhite: 0.76, alpha: 1.0)
        detail.lineBreakMode = .byTruncatingTail

        let textStack = NSStackView(views: [title, detail])
        textStack.orientation = .vertical
        textStack.alignment = .leading
        textStack.spacing = 1.5

        let row = NSStackView(views: [glyph, textStack])
        row.orientation = .horizontal
        row.alignment = .centerY
        row.spacing = 12
        row.translatesAutoresizingMaskIntoConstraints = false
        pill.addSubview(row)
        NSLayoutConstraint.activate([
            row.leadingAnchor.constraint(equalTo: pill.leadingAnchor, constant: 12),
            row.trailingAnchor.constraint(equalTo: pill.trailingAnchor, constant: -16),
            row.centerYAnchor.constraint(equalTo: pill.centerYAnchor)
        ])

        window.contentView = pill
        window.alphaValue = 0
        panel = window
        return window
    }

    private func targetFrame(for width: CGFloat, height: CGFloat) -> NSRect {
        let screen = NSScreen.main ?? NSScreen.screens.first
        let vf = screen?.visibleFrame ?? NSRect(x: 0, y: 0, width: 1440, height: 900)
        let x = vf.midX - width / 2.0
        let y = vf.maxY - height - 10.0
        return NSRect(x: x, y: y, width: width, height: height)
    }

    func showCapsule(title text: String, detail sub: String, tone: IslandTone, duration: Double) {
        let window = ensurePanel()
        title.stringValue = text
        detail.stringValue = sub
        glyph.setTone(tone)

        let measuredTitle = (text as NSString).size(withAttributes: [.font: title.font!]).width
        let measuredDetail = (sub as NSString).size(withAttributes: [.font: detail.font!]).width
        let width = max(236, min(390, ceil(max(measuredTitle, measuredDetail)) + 78))
        let height: CGFloat = 54
        let finalFrame = targetFrame(for: width, height: height)

        dismissAt = ProcessInfo.processInfo.systemUptime + duration
        if !visible {
            let startFrame = NSRect(x: finalFrame.midX - (width * 0.72) / 2.0,
                                    y: finalFrame.origin.y + 8,
                                    width: width * 0.72,
                                    height: height)
            window.setFrame(startFrame, display: false)
            window.alphaValue = 0
            window.orderFrontRegardless()
            visible = true
            NSAnimationContext.runAnimationGroup { ctx in
                ctx.duration = 0.24
                ctx.timingFunction = CAMediaTimingFunction(name: .easeOut)
                window.animator().setFrame(finalFrame, display: true)
                window.animator().alphaValue = 1.0
            }
        } else {
            NSAnimationContext.runAnimationGroup { ctx in
                ctx.duration = 0.18
                ctx.timingFunction = CAMediaTimingFunction(name: .easeInEaseOut)
                window.animator().setFrame(finalFrame, display: true)
                window.animator().alphaValue = 1.0
            }
        }
    }

    private func hideCapsule(immediate: Bool = false) {
        guard visible, let window = panel else { return }
        visible = false
        dismissAt = 0
        if immediate {
            glyph.stop()
            window.orderOut(nil)
            return
        }
        let endFrame = NSRect(x: window.frame.midX - (window.frame.width * 0.78) / 2.0,
                              y: window.frame.origin.y + 6,
                              width: window.frame.width * 0.78,
                              height: window.frame.height)
        NSAnimationContext.runAnimationGroup({ ctx in
            ctx.duration = 0.20
            ctx.timingFunction = CAMediaTimingFunction(name: .easeIn)
            window.animator().setFrame(endFrame, display: true)
            window.animator().alphaValue = 0.0
        }, completionHandler: { [weak self] in
            if self?.visible == false {
                self?.glyph.stop()
                window.orderOut(nil)
            }
        })
    }

    private func state() -> [String: Any]? {
        let fd = open("/var/run/sheng-fp-auth.json", O_RDONLY | O_CLOEXEC | O_NOFOLLOW)
        guard fd >= 0 else { return nil }; defer { close(fd) }
        var st = stat()
        guard fstat(fd, &st) == 0, st.st_mode & S_IFMT == S_IFREG, st.st_uid == 0,
              st.st_mode & 0o022 == 0, st.st_nlink == 1, st.st_size > 0, st.st_size < 4096 else { return nil }
        var data = Data(count: Int(st.st_size))
        let count = data.withUnsafeMutableBytes { Darwin.read(fd, $0.baseAddress, $0.count) }
        guard count == data.count else { return nil }
        return (try? JSONSerialization.jsonObject(with: data)) as? [String: Any]
    }

    private func poll() {
        let now = ProcessInfo.processInfo.systemUptime
        let session = CGSessionCopyCurrentDictionary() as? [String: Any]
        guard session?[kCGSessionOnConsoleKey as String] as? Bool == true,
              session?["CGSSessionScreenIsLocked"] as? Bool != true else {
            hideCapsule(immediate: true)
            return
        }
        if dismissAt > 0, now >= dismissAt {
            hideCapsule()
        }
        guard let item = state(), (item["owner"] as? NSNumber)?.uint32Value == getuid(),
              let updated = item["updated"] as? Double, updated >= started, updated <= now,
              now - updated < 40, let operation = item["operation"] as? String,
              let phase = item["phase"] as? String else {
            return
        }
        let key = "\(operation):\(phase):\(Int(updated * 10))"
        guard key != last else { return }
        let spec: [String: (String, String, IslandTone, Double)] = [
            "preparing":  ("准备指纹识别", "正在唤醒侧边传感器…", .waiting, 20),
            "waiting":    ("请触摸侧边指纹", "轻放已录入的手指即可验证", .waiting, 25),
            "processing": ("正在识别指纹", "请稍候…", .working, 15),
            "matched":    ("指纹已通过", "正在完成硬件密钥验证…", .working, 15),
            "success":    ("指纹验证成功", "硬件签名/密钥协商已完成", .success, 2.2),
            "no-match":   ("指纹未匹配", "请调整手指位置后重试", .failure, 2.8),
            "timeout":    ("指纹等待超时", "未检测到有效触摸", .failure, 2.8),
            "error":      ("指纹识别出错", "请检查服务状态后重试", .failure, 3.0),
            "cancelled":  ("指纹认证已取消", "本次操作已结束", .failure, 1.8)
        ]
        guard let entry = spec[phase] else { return }
        last = key
        showCapsule(title: entry.0, detail: entry.1, tone: entry.2, duration: entry.3)
    }
}

// MARK: - Radial Progress Ring + Animated Vector Fingerprint View
final class FingerprintScanView: NSView {
    private var targetProgress: CGFloat = 0
    private var displayProgress: CGFloat = 0
    private var isScanning: Bool = false
    private var isComplete: Bool = false
    private var isError: Bool = false
    private var pulsePhase: CGFloat = 0
    private var rippleActive: Bool = false
    private var breathPhase: CGFloat = 0
    private var animTimer: Timer?

    private struct RidgeSegment {
        let rx: CGFloat
        let ry: CGFloat
        let start: CGFloat
        let end: CGFloat
    }

    private static let segments: [RidgeSegment] = [
        RidgeSegment(rx: 9,  ry: 13, start: -2.55, end:  0.55),
        RidgeSegment(rx: 9,  ry: 13, start:  1.05, end:  2.75),
        RidgeSegment(rx: 17, ry: 22, start: -2.85, end:  0.25),
        RidgeSegment(rx: 17, ry: 22, start:  0.78, end:  2.65),
        RidgeSegment(rx: 25, ry: 31, start: -2.95, end: -0.10),
        RidgeSegment(rx: 25, ry: 31, start:  0.42, end:  2.45),
        RidgeSegment(rx: 33, ry: 40, start: -2.75, end: -0.35),
        RidgeSegment(rx: 33, ry: 40, start:  0.20, end:  2.10),
        RidgeSegment(rx: 41, ry: 47, start: -2.45, end: -0.70),
        RidgeSegment(rx: 41, ry: 47, start:  0.55, end:  1.85),
    ]

    override init(frame frameRect: NSRect) {
        super.init(frame: frameRect)
        wantsLayer = true
    }
    required init?(coder: NSCoder) { fatalError() }

    func setState(progress: Double, scanning: Bool, complete: Bool, error: Bool = false, triggerPulse: Bool) {
        targetProgress = max(0, min(1, CGFloat(progress)))
        isScanning = scanning
        isComplete = complete
        isError = error
        if triggerPulse {
            pulsePhase = 0.01
            rippleActive = true
        }
        ensureTimer()
        needsDisplay = true
    }

    private func ensureTimer() {
        let needsAnimation = isScanning || rippleActive || abs(displayProgress - targetProgress) > 0.004
        if needsAnimation && animTimer == nil {
            animTimer = Timer.scheduledTimer(withTimeInterval: 1.0 / 60.0, repeats: true) { [weak self] _ in
                self?.stepAnimation()
            }
        } else if !needsAnimation, let t = animTimer {
            t.invalidate()
            animTimer = nil
        }
    }

    private func stepAnimation() {
        let diff = targetProgress - displayProgress
        if abs(diff) > 0.002 {
            displayProgress += diff * 0.18
        } else {
            displayProgress = targetProgress
        }
        if rippleActive {
            pulsePhase += 0.038
            if pulsePhase >= 1.0 {
                pulsePhase = 0
                rippleActive = false
            }
        }
        if isScanning {
            breathPhase += 0.045
            if breathPhase > .pi * 2 { breathPhase -= .pi * 2 }
        } else {
            breathPhase = 0
        }
        needsDisplay = true
        ensureTimer()
    }

    override func draw(_ dirtyRect: NSRect) {
        super.draw(dirtyRect)
        guard let c = NSGraphicsContext.current?.cgContext else { return }
        let cx = bounds.midX
        let cy = bounds.midY
        let ringRadius: CGFloat = min(bounds.width, bounds.height) * 0.44
        let discRadius: CGFloat = ringRadius - 7.0

        let accent: NSColor = isError
            ? NSColor(calibratedRed: 1.0, green: 0.34, blue: 0.34, alpha: 1.0)
            : (isComplete
                ? NSColor(calibratedRed: 0.20, green: 0.84, blue: 0.48, alpha: 1.0)
                : NSColor(calibratedRed: 1.0, green: 0.44, blue: 0.15, alpha: 1.0))

        // 1. Expanding touch ripple ring
        if rippleActive {
            let rippleR = ringRadius + pulsePhase * 8.0
            let alpha = (1.0 - pulsePhase) * 0.50
            c.saveGState()
            c.setStrokeColor(accent.withAlphaComponent(alpha).cgColor)
            c.setLineWidth(2.6 * (1.0 - pulsePhase * 0.5))
            c.addEllipse(in: CGRect(x: cx - rippleR, y: cy - rippleR, width: rippleR * 2, height: rippleR * 2))
            c.strokePath()
            c.restoreGState()
        }

        // 2. Outer radial progress track + luminous arc (replaces horizontal NSProgressIndicator)
        c.saveGState()
        c.setLineWidth(4.5)
        c.setLineCap(.round)
        c.setStrokeColor(NSColor(calibratedWhite: 0.55, alpha: 0.20).cgColor)
        c.addEllipse(in: CGRect(x: cx - ringRadius, y: cy - ringRadius, width: ringRadius * 2, height: ringRadius * 2))
        c.strokePath()

        if displayProgress > 0.005 {
            let startAngle = CGFloat.pi / 2.0
            let endAngle = startAngle - displayProgress * .pi * 2.0
            c.setShadow(offset: .zero, blur: 6, color: accent.withAlphaComponent(0.55).cgColor)
            c.setStrokeColor(accent.cgColor)
            c.addArc(center: CGPoint(x: cx, y: cy), radius: ringRadius, startAngle: startAngle, endAngle: endAngle, clockwise: true)
            c.strokePath()
        } else if isScanning {
            let breath = 0.5 + 0.5 * sin(breathPhase)
            c.setStrokeColor(accent.withAlphaComponent(0.25 + breath * 0.45).cgColor)
            c.addArc(center: CGPoint(x: cx, y: cy), radius: ringRadius, startAngle: breathPhase, endAngle: breathPhase + .pi * 0.55, clockwise: false)
            c.strokePath()
        }
        c.restoreGState()

        // 3. Dark circular sensor pad background
        let padRect = CGRect(x: cx - discRadius, y: cy - discRadius, width: discRadius * 2, height: discRadius * 2)
        c.saveGState()
        c.addEllipse(in: padRect)
        c.setFillColor(NSColor(calibratedRed: 0.13, green: 0.16, blue: 0.22, alpha: 1.0).cgColor)
        c.fillPath()
        c.addEllipse(in: padRect)
        c.setStrokeColor(NSColor(calibratedWhite: 1.0, alpha: 0.12).cgColor)
        c.setLineWidth(1.2)
        c.strokePath()
        c.restoreGState()

        // 4. Illuminated vector fingerprint ridges
        let bounce: CGFloat = rippleActive ? (1.0 + 0.045 * sin(pulsePhase * .pi)) : 1.0
        let scale = (discRadius / 48.0) * bounce
        c.saveGState()
        c.translateBy(x: cx, y: cy)
        c.scaleBy(x: scale, y: scale)

        var paths: [CGPath] = []
        let core = CGMutablePath()
        core.move(to: CGPoint(x: 0, y: 6))
        core.addCurve(to: CGPoint(x: 0, y: -11),
                      control1: CGPoint(x: 5, y: 5),
                      control2: CGPoint(x: 3, y: -7))
        paths.append(core)
        for seg in Self.segments {
            let p = CGMutablePath()
            let steps = 24
            for i in 0...steps {
                let t = seg.start + (seg.end - seg.start) * CGFloat(i) / CGFloat(steps)
                let x = cos(t) * seg.rx
                let y = -sin(t) * seg.ry - 2
                if i == 0 { p.move(to: CGPoint(x: x, y: y)) }
                else { p.addLine(to: CGPoint(x: x, y: y)) }
            }
            paths.append(p)
        }

        c.setLineCap(.round)
        c.setLineJoin(.round)
        c.setLineWidth(3.4)
        c.setStrokeColor(NSColor(calibratedWhite: 0.58, alpha: 0.26).cgColor)
        for p in paths {
            c.addPath(p)
            c.strokePath()
        }

        let lit = displayProgress * CGFloat(paths.count)
        c.setShadow(offset: .zero, blur: 6, color: accent.cgColor)
        for (idx, p) in paths.enumerated() {
            let segFill = max(0, min(1, lit - CGFloat(idx)))
            if segFill <= 0 { continue }
            c.saveGState()
            c.setStrokeColor(accent.withAlphaComponent(0.35 + 0.65 * segFill).cgColor)
            c.addPath(p)
            c.strokePath()
            c.restoreGState()
        }
        c.restoreGState()
    }
}

// MARK: - Sleek Status Pill Badge
private final class StatusPillView: NSView {
    private let dot = NSView(frame: .zero)
    private let label = NSTextField(labelWithString: "就绪")
    private var pillColor = NSColor(calibratedRed: 0.20, green: 0.80, blue: 0.48, alpha: 1.0)

    override init(frame frameRect: NSRect) {
        super.init(frame: frameRect)
        wantsLayer = true
        layer?.cornerRadius = 11
        dot.wantsLayer = true
        dot.layer?.cornerRadius = 3.5
        dot.translatesAutoresizingMaskIntoConstraints = false
        dot.widthAnchor.constraint(equalToConstant: 7).isActive = true
        dot.heightAnchor.constraint(equalToConstant: 7).isActive = true
        label.font = .systemFont(ofSize: 11.5, weight: .semibold)
        let stack = NSStackView(views: [dot, label])
        stack.orientation = .horizontal
        stack.alignment = .centerY
        stack.spacing = 6
        stack.translatesAutoresizingMaskIntoConstraints = false
        addSubview(stack)
        NSLayoutConstraint.activate([
            stack.leadingAnchor.constraint(equalTo: leadingAnchor, constant: 10),
            stack.trailingAnchor.constraint(equalTo: trailingAnchor, constant: -10),
            stack.topAnchor.constraint(equalTo: topAnchor, constant: 4),
            stack.bottomAnchor.constraint(equalTo: bottomAnchor, constant: -4)
        ])
        update(text: "就绪", color: pillColor)
    }
    required init?(coder: NSCoder) { fatalError() }

    func update(text: String, color: NSColor) {
        pillColor = color
        label.stringValue = text
        label.textColor = color
        dot.layer?.backgroundColor = color.cgColor
        layer?.backgroundColor = color.withAlphaComponent(0.14).cgColor
    }
}

// MARK: - Main Application
final class FingerprintApp: NSObject, NSApplicationDelegate, NSTableViewDataSource, NSTableViewDelegate {
    var window: NSWindow!
    let table = NSTableView()
    let scanView = FingerprintScanView(frame: NSRect(x: 0, y: 0, width: 124, height: 124))
    let percentLabel = NSTextField(labelWithString: "正在同步…")
    private let phaseBadge = StatusPillView(frame: .zero)
    let status = NSTextField(labelWithString: "正在自动读取指纹与智能卡状态…")
    let sudoToggle = NSButton(checkboxWithTitle: "启用 sudo 终端指纹认证（关闭时使用密码）", target: nil, action: nil)
    let lockToggle = NSButton(checkboxWithTitle: "启用锁屏指纹解锁（无键盘直接触摸触发，输入密码直接回退）", target: nil, action: nil)
    let loginToggle = NSButton(checkboxWithTitle: "启用系统智能卡认证（锁屏直触解锁、登录与系统授权）", target: nil, action: nil)

    var tabs: NSTabView!
    var tabButtons = [NSButton]()
    var rows = [[String: String]]()
    var buttons = [NSButton]()
    var busy = false
    var timer: Timer?
    var request = ""
    var lastPulse = 0
    var lastProgress: Double = 0
    var lastRefreshUptime: Double = 0
    var authPrompt: FingerprintAuthPrompt?

    private func label(_ text: String, size: CGFloat = 13, bold: Bool = false, secondary: Bool = false) -> NSTextField {
        let f = NSTextField(wrappingLabelWithString: text)
        f.font = bold ? .systemFont(ofSize: size, weight: .semibold) : .systemFont(ofSize: size)
        if secondary { f.textColor = .secondaryLabelColor }
        f.preferredMaxLayoutWidth = 560
        return f
    }

    func applicationDidFinishLaunching(_ notification: Notification) {
        authPrompt = FingerprintAuthPrompt()
        if CommandLine.arguments.contains("--auth-prompts") { return }
        window = NSWindow(
            contentRect: NSRect(x: 0, y: 0, width: 650, height: 600),
            styleMask: [.titled, .closable, .miniaturizable],
            backing: .buffered,
            defer: false
        )
        window.title = "Xiaomi Fingerprint"
        window.center()

        // Header with App Icon + Title (matching Xiaomi Pen)
        let iconView = NSImageView(frame: NSRect(x: 0, y: 0, width: 60, height: 60))
        if let iconPath = Bundle.main.path(forResource: "AppIcon", ofType: "icns"),
           let img = NSImage(contentsOfFile: iconPath) {
            iconView.image = img
        } else {
            iconView.image = NSImage(named: NSImage.applicationIconName)
        }
        iconView.widthAnchor.constraint(equalToConstant: 60).isActive = true
        iconView.heightAnchor.constraint(equalToConstant: 60).isActive = true

        let titleStack = NSStackView(views: [
            label("Xiaomi Fingerprint", size: 22, bold: true),
            label("侧边指纹管理 · Xiaomi Pad 6S Pro · macOS", size: 12, secondary: true)
        ])
        titleStack.orientation = .vertical
        titleStack.alignment = .leading
        titleStack.spacing = 2

        let header = NSStackView(views: [iconView, titleStack])
        header.orientation = .horizontal
        header.alignment = .centerY
        header.spacing = 14

        // Tab bar
        let tabNames = ["指纹管理", "关于"]
        for (i, title) in tabNames.enumerated() {
            let b = NSButton(title: title, target: self, action: #selector(selectTab(_:)))
            b.isBordered = false
            b.font = .systemFont(ofSize: 13, weight: .semibold)
            b.tag = i
            tabButtons.append(b)
        }
        let tabRow = NSStackView(views: tabButtons)
        tabRow.orientation = .horizontal
        tabRow.spacing = 24

        // --- Tab 1: Manage ---
        let manageStack = NSStackView()
        manageStack.orientation = .vertical
        manageStack.alignment = .leading
        manageStack.spacing = 12
        manageStack.edgeInsets = NSEdgeInsets(top: 10, left: 4, bottom: 10, right: 4)

        // Radial progress ring + fingerprint scan card
        scanView.translatesAutoresizingMaskIntoConstraints = false
        scanView.widthAnchor.constraint(equalToConstant: 124).isActive = true
        scanView.heightAnchor.constraint(equalToConstant: 124).isActive = true

        percentLabel.font = .systemFont(ofSize: 20, weight: .semibold)
        status.lineBreakMode = .byWordWrapping
        status.maximumNumberOfLines = 3
        status.preferredMaxLayoutWidth = 420
        status.textColor = .secondaryLabelColor

        let headlineRow = NSStackView(views: [percentLabel, phaseBadge])
        headlineRow.orientation = .horizontal
        headlineRow.alignment = .centerY
        headlineRow.spacing = 10

        let scanInfo = NSStackView(views: [headlineRow, status])
        scanInfo.orientation = .vertical
        scanInfo.alignment = .leading
        scanInfo.spacing = 8

        let scanRow = NSStackView(views: [scanView, scanInfo])
        scanRow.orientation = .horizontal
        scanRow.alignment = .centerY
        scanRow.spacing = 18
        manageStack.addArrangedSubview(scanRow)

        // Fingerprints list
        let column = NSTableColumn(identifier: NSUserInterfaceItemIdentifier("finger"))
        column.title = "已录入指纹（最多 5 枚）"
        column.width = 560
        table.addTableColumn(column)
        table.dataSource = self
        table.delegate = self
        table.rowHeight = 30

        let scroll = NSScrollView()
        scroll.documentView = table
        scroll.hasVerticalScroller = true
        scroll.heightAnchor.constraint(equalToConstant: 150).isActive = true
        scroll.widthAnchor.constraint(equalToConstant: 590).isActive = true
        manageStack.addArrangedSubview(scroll)

        // Action buttons
        let bar = NSStackView()
        bar.orientation = .horizontal
        bar.spacing = 10
        for (name, action) in [
            ("刷新", #selector(refresh)),
            ("录入指纹", #selector(enroll)),
            ("重命名", #selector(rename)),
            ("删除", #selector(deleteFinger)),
            ("设置智能卡", #selector(setupToken)),
            ("检查接入", #selector(checkStatus)),
            ("锁定屏幕", #selector(lockScreen))
        ] {
            let b = NSButton(title: name, target: self, action: action)
            b.bezelStyle = .rounded
            buttons.append(b)
            bar.addArrangedSubview(b)
        }
        manageStack.addArrangedSubview(bar)

        // Toggles
        sudoToggle.target = self; sudoToggle.action = #selector(toggleSudo)
        lockToggle.target = self; lockToggle.action = #selector(toggleLockscreen)
        loginToggle.target = self; loginToggle.action = #selector(toggleLogin)
        manageStack.addArrangedSubview(sudoToggle)
        manageStack.addArrangedSubview(loginToggle)

        // --- Tab 2: About ---
        let aboutStack = NSStackView(views: [
            label("Xiaomi Fingerprint 0.9", size: 18, bold: true),
            label("@UniXnu · @DinnerABC", size: 14, bold: true),
            label("适用于 Xiaomi Pad 6S Pro（SM8550）的 macOS 侧边指纹管理工具。", size: 14),
            label("指纹采集、判重与模板比对运行在高通 TrustZone（FPC1020 / fpcsheng + keymaster64）中，加密模板库保存于 root 受保护路径 /var/db/sheng-fp/db.bin，绝不保存或重放用户密码。", size: 13),
            label("通过原生 CryptoTokenKit 智能卡与硬件 9D ECDH 密钥协商接入锁屏、登录钥匙串自动解封与 sudo 认证；支持无键盘锁屏直触解锁与连续 3 次失败自动切回密码回退。", size: 13),
            label("本实现不修改 authdb；系统级组件经官方镜像构建纳入 boot Trust Cache 后生效。", size: 12, secondary: true),
            NSButton(title: "查看说明文档", target: self, action: #selector(openReadme))
        ])
        aboutStack.orientation = .vertical
        aboutStack.alignment = .leading
        aboutStack.spacing = 14
        aboutStack.edgeInsets = NSEdgeInsets(top: 16, left: 8, bottom: 16, right: 8)

        tabs = NSTabView(frame: NSRect(x: 0, y: 0, width: 602, height: 420))
        tabs.tabViewType = .noTabsNoBorder
        let item1 = NSTabViewItem(identifier: "manage"); item1.label = "指纹管理"; item1.view = manageStack
        let item2 = NSTabViewItem(identifier: "about"); item2.label = "关于"; item2.view = aboutStack
        tabs.addTabViewItem(item1)
        tabs.addTabViewItem(item2)
        tabs.widthAnchor.constraint(equalToConstant: 602).isActive = true
        tabs.heightAnchor.constraint(equalToConstant: 430).isActive = true

        let root = NSStackView(views: [header, tabRow, tabs])
        root.orientation = .vertical
        root.alignment = .leading
        root.spacing = 12
        root.translatesAutoresizingMaskIntoConstraints = false

        let content = window.contentView!
        content.addSubview(root)
        NSLayoutConstraint.activate([
            root.leadingAnchor.constraint(equalTo: content.leadingAnchor, constant: 24),
            root.trailingAnchor.constraint(equalTo: content.trailingAnchor, constant: -24),
            root.topAnchor.constraint(equalTo: content.topAnchor, constant: 20),
            root.bottomAnchor.constraint(lessThanOrEqualTo: content.bottomAnchor, constant: -16)
        ])

        selectTab(tabButtons[0])
        window.makeKeyAndOrderFront(nil)
        NSApp.activate(ignoringOtherApps: true)
        scanView.setState(progress: 0.25, scanning: true, complete: false, triggerPulse: false)
        phaseBadge.update(text: "同步中", color: NSColor(calibratedRed: 0.24, green: 0.68, blue: 1.0, alpha: 1.0))

        // Auto-refresh on first launch and when returning to the app after >5s
        NotificationCenter.default.addObserver(self, selector: #selector(appDidBecomeActive),
                                               name: NSApplication.didBecomeActiveNotification, object: nil)
        DispatchQueue.main.async { [weak self] in
            self?.perform("list", silent: true)
        }
    }

    @objc func appDidBecomeActive() {
        guard !busy, lastRefreshUptime > 0,
              ProcessInfo.processInfo.systemUptime - lastRefreshUptime > 5.0 else { return }
        perform("list", silent: true)
    }

    @objc func selectTab(_ sender: NSButton) {
        tabs.selectTabViewItem(at: sender.tag)
        for b in tabButtons {
            let active = (b === sender)
            b.attributedTitle = NSAttributedString(
                string: b.title,
                attributes: [
                    .foregroundColor: active ? NSColor.controlAccentColor : NSColor.secondaryLabelColor,
                    .font: NSFont.systemFont(ofSize: 13, weight: .semibold)
                ]
            )
        }
    }

    @objc func openReadme() {
        if let path = Bundle.main.path(forResource: "README", ofType: "md") {
            NSWorkspace.shared.open(URL(fileURLWithPath: path))
        }
    }

    func applicationShouldTerminateAfterLastWindowClosed(_ sender: NSApplication) -> Bool {
        !CommandLine.arguments.contains("--auth-prompts")
    }
    func numberOfRows(in tableView: NSTableView) -> Int { rows.count }
    func tableView(_ tableView: NSTableView, viewFor tableColumn: NSTableColumn?, row: Int) -> NSView? {
        NSTextField(labelWithString: "\(rows[row]["name"] ?? "指纹")    #\(rows[row]["id"] ?? "")")
    }
    func selected() -> [String: String]? {
        let i = table.selectedRow
        if i < 0 || i >= rows.count { status.stringValue = "请先选择一枚指纹"; return nil }
        return rows[i]
    }
    func setBusy(_ value: Bool) {
        busy = value
        buttons.forEach { $0.isEnabled = !value }
        sudoToggle.isEnabled = !value
        lockToggle.isEnabled = !value
        loginToggle.isEnabled = !value
    }

    func perform(_ action: String, _ more: [String] = [], silent: Bool = false) {
        guard !busy else { return }
        setBusy(true)
        request = UUID().uuidString
        lastPulse = 0
        lastProgress = 0
        let isEnroll = (action == "enroll")
        if !silent {
            percentLabel.stringValue = isEnroll ? "0%" : "处理中…"
            phaseBadge.update(text: isEnroll ? "等待触摸" : "执行中",
                              color: NSColor(calibratedRed: 1.0, green: 0.44, blue: 0.15, alpha: 1.0))
            status.stringValue = isEnroll ? "请将手指轻放在侧边指纹传感器上…" : "正在连接指纹系统服务…"
            scanView.setState(progress: 0, scanning: isEnroll, complete: false, triggerPulse: isEnroll)
        }

        let args = [action, "--request", request] + more
        let prevSudo = sudoToggle.state
        let prevLock = lockToggle.state
        let prevLogin = loginToggle.state
        let current = request

        timer = Timer.scheduledTimer(withTimeInterval: 0.12, repeats: true) { [weak self] _ in
            guard let self = self,
                  let data = try? Data(contentsOf: URL(fileURLWithPath: "/var/run/sheng-fp-ui-\(getuid()).json")),
                  let item = (try? JSONSerialization.jsonObject(with: data)) as? [String: Any],
                  item["request"] as? String == current else { return }
            let p = item["progress"] as? Double ?? 0
            let pulse = item["pulse"] as? Int ?? 0
            let phase = item["phase"] as? String ?? ""
            let triggered = pulse > self.lastPulse
            if triggered { self.lastPulse = pulse }
            self.lastProgress = p
            if !silent {
                self.status.stringValue = item["text"] as? String ?? "处理中"
                if isEnroll {
                    self.percentLabel.stringValue = "\(Int((p * 100).rounded()))%"
                    if phase == "dupcheck" {
                        self.phaseBadge.update(text: "正在判重", color: NSColor(calibratedRed: 0.24, green: 0.68, blue: 1.0, alpha: 1.0))
                    } else if p >= 1.0 {
                        self.phaseBadge.update(text: "已完成", color: NSColor(calibratedRed: 0.20, green: 0.84, blue: 0.48, alpha: 1.0))
                    } else {
                        self.phaseBadge.update(text: "录入中", color: NSColor(calibratedRed: 1.0, green: 0.44, blue: 0.15, alpha: 1.0))
                    }
                    self.scanView.setState(progress: p, scanning: true, complete: p >= 1.0, triggerPulse: triggered)
                }
            }
        }

        DispatchQueue.global(qos: .userInitiated).async {
            var result: String?
            var errorText: String?
            do {
                result = try fpRequest(args)
            } catch {
                errorText = error.localizedDescription
            }
            DispatchQueue.main.async {
                self.timer?.invalidate()
                self.timer = nil
                self.setBusy(false)
                if let result = result,
                   let data = result.data(using: .utf8),
                   let state = (try? JSONSerialization.jsonObject(with: data)) as? [String: Any] {
                    self.lastRefreshUptime = ProcessInfo.processInfo.systemUptime
                    if let updated = state["fingerprints"] as? [[String: String]] { self.rows = updated }
                    self.table.reloadData()
                    if let en = state["enabled"] as? Bool { self.sudoToggle.state = en ? .on : .off }
                    if let le = state["lockscreen_enabled"] as? Bool { self.lockToggle.state = le ? .on : .off }
                    if let lo = state["login_enabled"] as? Bool { self.loginToggle.state = lo ? .on : .off }
                    let fill = isEnroll ? 1.0 : (self.rows.isEmpty ? 0.0 : min(1.0, Double(self.rows.count) / 5.0))
                    self.percentLabel.stringValue = isEnroll ? "100%" : "已录入 \(self.rows.count)/5 枚"
                    let okGreen = NSColor(calibratedRed: 0.20, green: 0.84, blue: 0.48, alpha: 1.0)
                    self.phaseBadge.update(text: isEnroll ? "录入完成" : (self.rows.isEmpty ? "未录入" : "已就绪"),
                                           color: self.rows.isEmpty && !isEnroll ? .systemOrange : okGreen)
                    self.status.stringValue = "已录入 \(self.rows.count)/5 枚指纹"
                    if let message = state["message"] as? String { self.status.stringValue = message }
                    if let backend = state["backend_error"] as? String { self.status.stringValue += " · " + backend }
                    self.scanView.setState(progress: fill, scanning: false, complete: isEnroll || !self.rows.isEmpty, triggerPulse: isEnroll)
                    if isEnroll {
                        self.authPrompt?.showCapsule(title: "新指纹已录入", detail: "当前共 \(self.rows.count)/5 枚指纹可用", tone: .success, duration: 2.5)
                    }
                } else {
                    let msg = errorText ?? "操作未完成，请检查设备或安装状态"
                    self.status.stringValue = msg
                    self.percentLabel.stringValue = isEnroll ? "录入未完成" : "未完成"
                    self.phaseBadge.update(text: msg.contains("已录入") ? "重复指纹" : "未完成",
                                           color: NSColor(calibratedRed: 1.0, green: 0.34, blue: 0.34, alpha: 1.0))
                    self.scanView.setState(progress: self.lastProgress, scanning: false, complete: false, error: true, triggerPulse: false)
                    if isEnroll {
                        self.authPrompt?.showCapsule(title: msg.contains("已录入") ? "该指纹已存在" : "指纹录入未完成",
                                                     detail: msg, tone: .failure, duration: 3.0)
                    }
                    if action == "enable" || action == "disable" { self.sudoToggle.state = prevSudo == .on ? .off : .on }
                    if action == "enable-lockscreen" || action == "disable-lockscreen" { self.lockToggle.state = prevLock == .on ? .off : .on }
                    if action == "enable-login" || action == "disable-login" { self.loginToggle.state = prevLogin == .on ? .off : .on }
                }
            }
        }
    }

    @objc func lockScreen() {
        guard !busy else { return }
        guard let handle = dlopen("/System/Library/PrivateFrameworks/login.framework/login", RTLD_LAZY),
              let symbol = dlsym(handle, "SACLockScreenImmediate") else {
            status.stringValue = "系统锁屏接口不可用，请使用系统菜单锁定屏幕"
            return
        }
        typealias Lock = @convention(c) () -> Void
        unsafeBitCast(symbol, to: Lock.self)()
        dlclose(handle)
    }
    @objc func refresh() { perform("list") }
    @objc func enroll() {
        if rows.count >= 5 { status.stringValue = "最多 5 枚，请先删除一枚"; return }
        perform("enroll")
    }
    @objc func rename() {
        guard let row = selected(), let fid = row["id"] else { return }
        let alert = NSAlert()
        alert.messageText = "重命名指纹"
        let input = NSTextField(frame: NSRect(x: 0, y: 0, width: 260, height: 24))
        input.stringValue = row["name"] ?? ""
        alert.accessoryView = input
        alert.addButton(withTitle: "保存")
        alert.addButton(withTitle: "取消")
        if alert.runModal() == .alertFirstButtonReturn {
            perform("rename", ["--fid", fid, "--name", input.stringValue])
        }
    }
    @objc func deleteFinger() {
        guard let row = selected(), let fid = row["id"] else { return }
        let a = NSAlert()
        a.messageText = "删除所选指纹？"
        a.informativeText = "该指纹将无法继续用于认证。"
        a.addButton(withTitle: "删除")
        a.addButton(withTitle: "取消")
        if a.runModal() == .alertFirstButtonReturn {
            perform("delete", ["--fid", fid])
        }
    }
    @objc func setupToken() { perform("setup-token") }
    @objc func checkStatus() { perform("status") }
    @objc func toggleSudo() { perform(sudoToggle.state == .on ? "enable" : "disable") }
    @objc func toggleLockscreen() { perform(lockToggle.state == .on ? "enable-lockscreen" : "disable-lockscreen") }
    @objc func toggleLogin() { perform(loginToggle.state == .on ? "enable-login" : "disable-login") }
}

// Headless host launch registers the embedded extension for SecurityAgent.
if CommandLine.arguments.dropFirst()==["--register-only"] {
    final class RegisterOnlyDelegate: NSObject, NSApplicationDelegate {
        func applicationWillFinishLaunching(_ notification: Notification) { exit(0) }
    }
    let app = NSApplication.shared
    let delegate = RegisterOnlyDelegate()
    app.delegate = delegate
    app.setActivationPolicy(.prohibited)
    app.run()
}

// An explicit installer launch originates from LaunchServices in the desktop
// session so the standard administrator authorization UI can be displayed.
if CommandLine.arguments.dropFirst()==["--install-runtime"] {
    let installer=Bundle.main.bundleURL.deletingLastPathComponent().appendingPathComponent("install.sh").path
    let quoted="'"+installer.replacingOccurrences(of:"'",with:"'\\''")+"'"
    let user=NSUserName().replacingOccurrences(of:"'",with:"")
    let command="/bin/sh "+quoted+" '"+user+"'"
    let escaped=command.replacingOccurrences(of:"\\",with:"\\\\").replacingOccurrences(of:"\"",with:"\\\"")
    var error:NSDictionary?
    let result=NSAppleScript(source:"do shell script \""+escaped+"\" with administrator privileges")?.executeAndReturnError(&error)
    if let error=error {FileHandle.standardError.write(Data("\(error)\n".utf8));exit(1)}
    print(result?.stringValue ?? "Installed");exit(0)
}
// Registration is handled by the system installer/bootstrap for owner/_securityagent;
// only register on launch if the extension is not already registered so we never
// churn PlugInKit UUIDs while ctkd is actively using the token driver.
let tokenExtension=Bundle.main.bundleURL.appendingPathComponent("Contents/PlugIns/ShengFingerprintToken.appex")
let query=Process();let queryPipe=Pipe()
query.executableURL=URL(fileURLWithPath:"/usr/bin/pluginkit")
query.arguments=["-m","-i","org.unixnu.sheng.fingerprint.token"]
query.standardOutput=queryPipe;query.standardError=FileHandle.nullDevice
try? query.run();query.waitUntilExit()
let existing=String(decoding:queryPipe.fileHandleForReading.readDataToEndOfFile(),as:UTF8.self)
if !existing.contains("org.unixnu.sheng.fingerprint.token") {
    let registration=Process();registration.executableURL=URL(fileURLWithPath:"/usr/bin/pluginkit")
    registration.arguments=["-a",tokenExtension.path];try? registration.run();registration.waitUntilExit()
}
let app = NSApplication.shared
let delegate = FingerprintApp()
app.delegate = delegate
app.setActivationPolicy(CommandLine.arguments.contains("--auth-prompts") ? .accessory : .regular)
app.run()
