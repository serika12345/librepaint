// SPDX-License-Identifier: GPL-3.0-or-later
//
// PencilProbe: the iPad side of the pen latency measurement (run-ipad.sh).
// The canvas shows the last touch it received (kind, position, force, angles
// and the system time) in its status label, which testCalibrate reads, and
// writes each stroke's touches to Documents/touches-<time>.txt. With the
// launch argument -flash the window flashes for the clock calibration.
// With -reference <mode> the window shows the pen display reference canvas of
// scripts/perf/ipad-pen/reference/PenReference.swift instead; that source is
// compiled into this target so the device keeps three applications.
import UIKit

// Logs every touch the canvas receives: kind, force, angles and timestamps,
// so a replayed event stream can be told apart from finger input.
final class Canvas: UIView {
    var path = UIBezierPath()
    var lines: [String] = []
    let label = UILabel()
    override init(frame: CGRect) {
        super.init(frame: frame)
        backgroundColor = .white
        label.numberOfLines = 0
        label.font = .monospacedSystemFont(ofSize: 14, weight: .regular)
        label.accessibilityIdentifier = "status"
        label.text = "ready"
        addSubview(label)
        isAccessibilityElement = false
        accessibilityIdentifier = "canvas"
        isMultipleTouchEnabled = false
        addGestureRecognizer(UIHoverGestureRecognizer(target: self, action: #selector(hover(_:))))
    }
    required init?(coder: NSCoder) { fatalError() }
    override func layoutSubviews() { label.frame = CGRect(x: 20, y: 40, width: bounds.width - 40, height: 160) }
    func log(_ phase: String, _ t: UITouch, _ event: UIEvent?) {
        let p = t.location(in: self)
        let kind = t.type == .pencil ? "pencil" : t.type == .direct ? "direct" : "other\(t.type.rawValue)"
        let coalesced = event?.coalescedTouches(for: t)?.count ?? 0
        let line = String(format: "%@ %@ x=%.1f y=%.1f force=%.3f max=%.3f alt=%.3f azi=%.3f ts=%.4f coalesced=%d",
                          phase, kind, p.x, p.y, t.force, t.maximumPossibleForce, t.altitudeAngle,
                          t.azimuthAngle(in: self), t.timestamp, coalesced)
        lines.append(line)
        NSLog("PencilProbe %@", line)
        label.text = "\(lines.count) events\n" + line
        label.accessibilityValue = line
    }
    @objc func hover(_ g: UIHoverGestureRecognizer) {
        let p = g.location(in: self)
        let line = String(format: "hover%ld x=%.1f y=%.1f z=%.3f", g.state.rawValue, p.x, p.y, g.zOffset)
        lines.append(line); NSLog("PencilProbe %@", line)
    }
    override func touchesBegan(_ touches: Set<UITouch>, with event: UIEvent?) {
        lines.removeAll()
        for t in touches { log("began", t, event); path = UIBezierPath(); path.move(to: t.location(in: self)) }
    }
    override func touchesMoved(_ touches: Set<UITouch>, with event: UIEvent?) {
        for t in touches { log("moved", t, event); path.addLine(to: t.location(in: self)) }
        setNeedsDisplay()
    }
    override func touchesEnded(_ touches: Set<UITouch>, with event: UIEvent?) {
        for t in touches { log("ended", t, event) }
        let url = FileManager.default.urls(for: .documentDirectory, in: .userDomainMask)[0].appendingPathComponent("touches-\(Int(Date().timeIntervalSince1970 * 1000)).txt")
        try? lines.joined(separator: "\n").write(to: url, atomically: true, encoding: .utf8)
        label.text = "done \(lines.count) events\n" + (lines.last ?? "")
    }
    override func touchesCancelled(_ touches: Set<UITouch>, with event: UIEvent?) { for t in touches { log("cancelled", t, event) } }
    override func draw(_ rect: CGRect) { UIColor.black.setStroke(); path.lineWidth = 4; path.stroke() }
}


// Flash mode (launch argument -flash): changes the whole window colour every
// period frames of the 120 Hz display link and logs the target display time of
// each change, so a capture on another machine can map its clock to this one.
// With two colours it alternates black and white for the clock calibration;
// with more colours it steps through a palette, so a capture that samples
// every second or third display frame still sees a change on every frame.
// -flash-square N changes only a square of N percent of the short side in the
// top-right corner and leaves the rest of the window still, so a capture can
// tell which changes it notices when most of the screen is static.
final class Flasher: NSObject {
    let view: UIView
    var link: CADisplayLink?
    var frame = 0
    var lines: [String] = []
    let period: Int
    let count: Int
    let colors: Int
    let identifier: String?
    static let palette: [(String, UIColor)] = [
        ("red", .red), ("green", .green), ("blue", .blue), ("yellow", .yellow),
        ("magenta", .magenta), ("cyan", .cyan), ("white", .white), ("black", .black),
    ]
    init(view: UIView, period: Int, count: Int, colors: Int, identifier: String?) {
        self.view = view; self.period = period; self.count = count
        self.colors = colors; self.identifier = identifier; super.init()
    }
    func start() {
        NSLog("PencilProbe flash start")
        link = CADisplayLink(target: self, selector: #selector(tick(_:)))
        link?.preferredFrameRateRange = CAFrameRateRange(minimum: 120, maximum: 120, preferred: 120)
        link?.add(to: .main, forMode: .common)
    }
    @objc func tick(_ l: CADisplayLink) {
        frame += 1
        if frame % period != 0 { return }
        let step = (frame / period) % colors
        let name: String
        let colour: UIColor
        if colors == 2 {
            name = step == 0 ? "white" : "black"
            colour = step == 0 ? .white : .black
        } else {
            let entry = Flasher.palette[step % Flasher.palette.count]
            name = entry.0
            colour = entry.1
        }
        CATransaction.begin(); CATransaction.setDisableActions(true)
        view.backgroundColor = colour
        CATransaction.commit()
        lines.append(String(format: "%@,%.6f,%.6f", name, l.targetTimestamp, CACurrentMediaTime()))
        if lines.count >= count {
            l.invalidate()
            // -flash-id NAME names the file, so run-ipad.sh knows the file of
            // each flash without listing the application container.
            let name = self.identifier.map { "flash-\($0).csv" }
                ?? "flash-\(Int(Date().timeIntervalSince1970 * 1000)).csv"
            let url = FileManager.default.urls(for: .documentDirectory, in: .userDomainMask)[0].appendingPathComponent(name)
            try? (["color,target_s,callback_s"] + lines).joined(separator: "\n").write(to: url, atomically: true, encoding: .utf8)
            NSLog("PencilProbe flash done %@", url.path)
        }
    }
}

// Capture heartbeat (environment variable LIBREPAINT_CAPTURE_HEARTBEAT=1):
// changes a square of 2 % of the short side in the top-right corner on every
// display frame. The square is a view of the window, above the reference
// canvas, so the canvas drawing path is unchanged. Measurements use it to see
// whether the screen capture sends a frame when only a small part changes.
final class CaptureHeartbeat: NSObject {
    let square: UIView
    var link: CADisplayLink?
    var frame = 0
    static let palette: [UIColor] = [.red, .green, .blue, .yellow, .magenta]
    init(window: UIWindow) {
        let side = (min(window.bounds.width, window.bounds.height) * 0.02).rounded(.down)
        let top = window.safeAreaInsets.top
        square = UIView(frame: CGRect(x: window.bounds.width - side, y: top,
                                      width: side, height: side))
        super.init()
        square.autoresizingMask = [.flexibleLeftMargin, .flexibleBottomMargin]
        square.isUserInteractionEnabled = false
        square.backgroundColor = .gray
        window.addSubview(square)
        window.bringSubviewToFront(square)
        link = CADisplayLink(target: self, selector: #selector(tick(_:)))
        link?.preferredFrameRateRange = CAFrameRateRange(minimum: 120, maximum: 120, preferred: 120)
        link?.add(to: .main, forMode: .common)
        NSLog("PencilProbe capture heartbeat side %.0f", side)
    }
    @objc func tick(_ l: CADisplayLink) {
        frame += 1
        square.backgroundColor = CaptureHeartbeat.palette[frame % CaptureHeartbeat.palette.count]
    }
}

final class ViewController: UIViewController {
    var flasher: Flasher?
    override func loadView() { view = Canvas(frame: .zero) }
    override func viewDidAppear(_ animated: Bool) {
        super.viewDidAppear(animated)
        if ProcessInfo.processInfo.arguments.contains("-flash") {
            (view as? Canvas)?.label.isHidden = true
            let cover = UIView(frame: view.bounds)
            cover.autoresizingMask = [.flexibleWidth, .flexibleHeight]
            cover.backgroundColor = .gray
            view.addSubview(cover)
            NSLog("PencilProbe flash mode")
            // -flash-count N changes the number of colour changes (default 60).
            let arguments = ProcessInfo.processInfo.arguments
            let index = arguments.firstIndex(of: "-flash-count")
            let count = index.flatMap { arguments.indices.contains($0 + 1) ? Int(arguments[$0 + 1]) : nil } ?? 60
            let idIndex = arguments.firstIndex(of: "-flash-id")
            let identifier = idIndex.flatMap { arguments.indices.contains($0 + 1) ? arguments[$0 + 1] : nil }
            // -flash-period N changes the colour every N display link frames
            // and -flash-colors N picks the number of colours (default 13 and
            // 2). An odd period of 120 Hz frames makes the changes alternate
            // between frames the 60 Hz capture sees and frames it skips, so the
            // calibration can tell the on-time changes from the late ones.
            // Period 1 with five colours changes every display frame while
            // leaving consecutive captured frames different.
            func argument(_ flag: String, _ fallback: Int) -> Int {
                guard let at = arguments.firstIndex(of: flag),
                      arguments.indices.contains(at + 1),
                      let value = Int(arguments[at + 1]), value > 0 else { return fallback }
                return value
            }
            let period = argument("-flash-period", 13)
            let colors = argument("-flash-colors", 2)
            let squarePercent = argument("-flash-square", 0)
            var target = cover
            if squarePercent > 0 {
                let side = (min(view.bounds.width, view.bounds.height) * CGFloat(squarePercent) / 100).rounded(.down)
                let square = UIView(frame: CGRect(x: view.bounds.width - side, y: 0,
                                                  width: side, height: side))
                square.autoresizingMask = [.flexibleLeftMargin, .flexibleBottomMargin]
                square.backgroundColor = .gray
                cover.addSubview(square)
                target = square
                NSLog("PencilProbe flash square %d %% side %.0f", squarePercent, side)
            }
            flasher = Flasher(view: target, period: period, count: count,
                              colors: colors, identifier: identifier)
            DispatchQueue.main.asyncAfter(deadline: .now() + 2) { self.flasher?.start() }
        }
    }
}

@main
final class AppDelegate: UIResponder, UIApplicationDelegate {
    var window: UIWindow?
    var heartbeat: CaptureHeartbeat?
    func application(_ application: UIApplication, didFinishLaunchingWithOptions launchOptions: [UIApplication.LaunchOptionsKey: Any]?) -> Bool {
        window = UIWindow(frame: UIScreen.main.bounds)
        if let mode = PenReference.mode(in: ProcessInfo.processInfo.arguments) {
            window?.rootViewController = PenReference.root(mode: mode)
            window?.makeKeyAndVisible()
            if ProcessInfo.processInfo.environment["LIBREPAINT_CAPTURE_HEARTBEAT"] == "1" {
                heartbeat = CaptureHeartbeat(window: window!)
            }
            application.isIdleTimerDisabled = true
            return true
        }
        window?.rootViewController = ViewController()
        window?.makeKeyAndVisible()
        if ProcessInfo.processInfo.environment["LIBREPAINT_CAPTURE_HEARTBEAT"] == "1" {
            heartbeat = CaptureHeartbeat(window: window!)
        }
        return true
    }
}
