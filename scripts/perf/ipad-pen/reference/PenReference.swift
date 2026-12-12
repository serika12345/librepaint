// SPDX-License-Identifier: GPL-3.0-or-later
//
// PenReference: the fastest pen drawing iPadOS allows, measured with the same
// capture as LibrePaint (scripts/perf/ipad-pen/run-ipad.sh). The source is
// compiled into the PencilProbe application (scripts/perf/ipad-pen/probe) so
// the device keeps three applications under the free development profile.
//
// The launch argument -reference <mode> selects the drawing path:
//   metal-immediate  draw every coalesced touch and present at once
//   metal-displaylink  collect the touches and draw them in the CADisplayLink
//                    callback, once per frame
//   metal-predicted  metal-immediate plus a line to the last predicted touch
//   metal-lowlatency  enable low-latency pencil event dispatch through a
//                    UIUpdateLink (iOS 18) and draw and present in the
//                    afterLowLatencyEventDispatch phase
//   metal-immediate-present  metal-lowlatency plus wantsImmediatePresentation
//   pencilkit        PKCanvasView with the system pen ink
//
// Without -reference, and with -flash, the probe application keeps its touch
// log and its clock calibration.
//
// The appearance follows scripts/perf/pen-latency/macos_metal_reference_app.m:
// a black 21 point square at the hover position on white and a 20 point black
// line while the pen touches, so the capture analysis finds the same ink as
// LibrePaint's. The pencilkit mode leaves out the hover square.
//
// Probe rows go to Library/Application Support/latency.csv (or the path in
// LIBREPAINT_LATENCY_LOG) in the format of scripts/perf/pen-latency/analyze.py:
//   ios_pencil_sample  x/y = the touch in window points, extra = UITouch.timestamp
//                      in microseconds
//   ref_commit         x/y = 0, extra = 0; the time the frame was handed to
//                      the system
// The commit rows are absent in pencilkit mode, which has no commit time.
import UIKit
import Metal
import QuartzCore
import PencilKit
import simd

// The iOS uptime clock that UITouch.timestamp and CADisplayLink use, in
// nanoseconds. The capture calibration maps it to the Mac clock.
func uptimeNs() -> Int64 { Int64(clamping: clock_gettime_nsec_np(CLOCK_UPTIME_RAW)) }

// The probe file, written the way LibrePaint's KisLatencyProbe writes it and
// flushed every 500 ms so run-ipad.sh can copy it while the application runs.
final class Probe {
    static let shared = Probe()
    private let lock = NSLock()
    private var rows = [String]()
    private var file: UnsafeMutablePointer<FILE>?
    private var timer: DispatchSourceTimer?
    private let queue = DispatchQueue(label: "local.librepaint.pencilprobe.probe")

    func start() {
        let name = ProcessInfo.processInfo.environment["LIBREPAINT_LATENCY_LOG"]
            ?? "Library/Application Support/latency.csv"
        let path = name.hasPrefix("/") ? name : NSHomeDirectory() + "/" + name
        let directory = (path as NSString).deletingLastPathComponent
        try? FileManager.default.createDirectory(atPath: directory,
                                                 withIntermediateDirectories: true)
        file = fopen(path, "w")
        if file != nil {
            fputs("# frequency=1000000000\ntime,event,x,y,extra,thread\n", file)
            fflush(file)
        }
        let tick = DispatchSource.makeTimerSource(queue: queue)
        tick.schedule(deadline: .now() + .milliseconds(500), repeating: .milliseconds(500))
        tick.setEventHandler { [weak self] in self?.flush() }
        tick.resume()
        timer = tick
        NotificationCenter.default.addObserver(forName: UIApplication.willTerminateNotification,
                                               object: nil, queue: nil) { [weak self] _ in
            self?.flush()
        }
        NotificationCenter.default.addObserver(forName: UIApplication.didEnterBackgroundNotification,
                                               object: nil, queue: nil) { [weak self] _ in
            self?.flush()
        }
    }

    func mark(_ event: String, _ x: Double, _ y: Double, _ extra: Int64) {
        let line = String(format: "%lld,%@,%.2f,%.2f,%lld,%d\n", uptimeNs(), event, x, y, extra, 0)
        lock.lock()
        rows.append(line)
        lock.unlock()
    }

    func flush() {
        lock.lock()
        let batch = rows
        rows.removeAll(keepingCapacity: true)
        lock.unlock()
        guard let file, !batch.isEmpty else { return }
        for line in batch { fputs(line, file) }
        fflush(file)
    }
}

enum ReferenceMode: String {
    case metalImmediate = "metal-immediate"
    case metalDisplaylink = "metal-displaylink"
    case metalPredicted = "metal-predicted"
    case metalLowlatency = "metal-lowlatency"
    case metalImmediatePresent = "metal-immediate-present"
    case pencilkit

    // The modes that ask UIKit for low-latency pencil event dispatch. On a
    // system before iOS 18 the link is absent and the modes draw immediately.
    var usesUpdateLink: Bool {
        self == .metalLowlatency || self == .metalImmediatePresent
    }

    // The ref_mode code in the probe, which ipad_reference.py names.
    var code: Int64 {
        switch self {
        case .metalImmediate: return 0
        case .metalDisplaylink: return 1
        case .metalPredicted: return 2
        case .pencilkit: return 3
        case .metalLowlatency: return 4
        case .metalImmediatePresent: return 5
        }
    }
}

// A gesture recognizer that reports every pencil touch without taking the
// touches away from the view that draws them. PencilKit's own recognizers
// would otherwise cancel this one after the first touch of a stroke, so it
// recognizes simultaneously with them.
final class PencilRecognizer: UIGestureRecognizer, UIGestureRecognizerDelegate {
    var onBegan: (([UITouch], UIEvent?) -> Void)?
    var onMoved: (([UITouch], UIEvent?) -> Void)?
    var onEnded: (([UITouch], UIEvent?) -> Void)?

    override init(target: Any?, action: Selector?) {
        super.init(target: target, action: action)
        delegate = self
    }
    required init?(coder: NSCoder) { fatalError() }

    func gestureRecognizer(_ gestureRecognizer: UIGestureRecognizer,
                           shouldRecognizeSimultaneouslyWith other: UIGestureRecognizer) -> Bool {
        true
    }

    override func touchesBegan(_ touches: Set<UITouch>, with event: UIEvent) {
        state = .began
        onBegan?(Array(touches), event)
    }
    override func touchesMoved(_ touches: Set<UITouch>, with event: UIEvent) {
        state = .changed
        onMoved?(Array(touches), event)
    }
    override func touchesEnded(_ touches: Set<UITouch>, with event: UIEvent) {
        state = .ended
        onEnded?(Array(touches), event)
    }
    override func touchesCancelled(_ touches: Set<UITouch>, with event: UIEvent) {
        state = .cancelled
        onEnded?([], event)
    }
}

// A Metal canvas that keeps the committed ink in a texture and presents it on
// a CAMetalLayer, with the hover square and the predicted segment drawn on the
// drawable so they never enter the committed ink.
final class MetalCanvas: UIView {
    private let device = MTLCreateSystemDefaultDevice()!
    private let queue: MTLCommandQueue
    private var pipeline: MTLRenderPipelineState!
    private var ink: MTLTexture?
    private var drawablePixels = CGSize.zero
    private var lastPoint: CGPoint?
    private(set) var hoverPoint: CGPoint = .zero
    private(set) var hovering = false
    private(set) var pressed = false
    // The low-latency modes record MTLDrawable.presentedTime; the other modes
    // keep the probe rows they had.
    var recordsPresentedTime = false
    private var presentedCount: Int64 = 0
    private let presentedLock = NSLock()
    private let drawableQueue = DispatchQueue(label: "local.librepaint.pencilprobe.drawable")

    override class var layerClass: AnyClass { CAMetalLayer.self }

    override init(frame: CGRect) {
        queue = device.makeCommandQueue()!
        super.init(frame: frame)
        contentScaleFactor = UIScreen.main.scale
        isOpaque = true
        let metal = layer as! CAMetalLayer
        metal.device = device
        metal.pixelFormat = .bgra8Unorm
        metal.framebufferOnly = false
        metal.maximumDrawableCount = 2
        metal.presentsWithTransaction = false
        metal.isOpaque = true
        metal.backgroundColor = UIColor.white.cgColor
        let source = """
        #include <metal_stdlib>
        using namespace metal;
        vertex float4 v(uint id [[vertex_id]], constant float4 *rects [[buffer(0)]], uint inst [[instance_id]]) {
          float4 r = rects[inst];
          float2 c[4] = { r.xy, float2(r.z, r.y), float2(r.x, r.w), r.zw };
          return float4(c[id], 0, 1);
        }
        fragment float4 f() { return float4(0, 0, 0, 1); }
        """
        do {
            let library = try device.makeLibrary(source: source, options: nil)
            let descriptor = MTLRenderPipelineDescriptor()
            descriptor.vertexFunction = library.makeFunction(name: "v")
            descriptor.fragmentFunction = library.makeFunction(name: "f")
            descriptor.colorAttachments[0].pixelFormat = .bgra8Unorm
            pipeline = try device.makeRenderPipelineState(descriptor: descriptor)
        } catch {
            NSLog("PenReference pipeline %@", String(describing: error))
        }
    }
    required init?(coder: NSCoder) { fatalError() }

    override func layoutSubviews() {
        super.layoutSubviews()
        let scale = UIScreen.main.scale
        let size = CGSize(width: bounds.width * scale, height: bounds.height * scale)
        guard size.width >= 1, size.height >= 1, size != drawablePixels else { return }
        drawablePixels = size
        (layer as! CAMetalLayer).drawableSize = size
        let descriptor = MTLTextureDescriptor.texture2DDescriptor(
            pixelFormat: .bgra8Unorm, width: Int(size.width), height: Int(size.height),
            mipmapped: false)
        descriptor.usage = [.renderTarget, .shaderRead]
        ink = device.makeTexture(descriptor: descriptor)
        lastPoint = nil
        if let ink {
            let command = queue.makeCommandBuffer()!
            encode(command, ink, clear: true, rects: [])
            command.commit()
        }
    }

    // The normalized rectangle of a square of side 2*half around a point.
    private func rect(at point: CGPoint, half: CGFloat) -> simd_float4 {
        let width = max(bounds.width, 1), height = max(bounds.height, 1)
        let left = (point.x - half) / width * 2 - 1
        let right = (point.x + half) / width * 2 - 1
        let bottom = 1 - (point.y + half) / height * 2
        let top = 1 - (point.y - half) / height * 2
        return simd_float4(Float(left), Float(bottom), Float(right), Float(top))
    }

    private func segment(_ from: CGPoint, _ to: CGPoint, half: CGFloat) -> [simd_float4] {
        let dx = to.x - from.x, dy = to.y - from.y
        let steps = Int(sqrt(dx * dx + dy * dy) / 2) + 1
        var rects = [simd_float4]()
        rects.reserveCapacity(steps + 1)
        for i in 0...steps {
            let t = CGFloat(i) / CGFloat(steps)
            rects.append(rect(at: CGPoint(x: from.x + dx * t, y: from.y + dy * t), half: half))
        }
        return rects
    }

    private func encode(_ command: MTLCommandBuffer, _ texture: MTLTexture, clear: Bool,
                        rects: [simd_float4]) {
        let pass = MTLRenderPassDescriptor()
        pass.colorAttachments[0].texture = texture
        pass.colorAttachments[0].loadAction = clear ? .clear : .load
        pass.colorAttachments[0].clearColor = MTLClearColor(red: 1, green: 1, blue: 1, alpha: 1)
        pass.colorAttachments[0].storeAction = .store
        guard let encoder = command.makeRenderCommandEncoder(descriptor: pass) else { return }
        if !rects.isEmpty, pipeline != nil {
            encoder.setRenderPipelineState(pipeline)
            encoder.setVertexBytes(rects, length: MemoryLayout<simd_float4>.stride * rects.count,
                                   index: 0)
            encoder.drawPrimitives(type: .triangleStrip, vertexStart: 0, vertexCount: 4,
                                   instanceCount: rects.count)
        }
        encoder.endEncoding()
    }

    func start(at point: CGPoint) {
        pressed = true
        hovering = false
        lastPoint = point
        add([point])
    }

    func finish() {
        pressed = false
    }

    // Draws the segments through the points into the committed ink.
    func add(_ points: [CGPoint]) {
        guard let ink else { return }
        var rects = [simd_float4]()
        for point in points {
            if let last = lastPoint, last != point {
                rects += segment(last, point, half: 10)
            } else {
                rects.append(rect(at: point, half: 10))
            }
            lastPoint = point
        }
        guard !rects.isEmpty else { return }
        let command = queue.makeCommandBuffer()!
        encode(command, ink, clear: false, rects: rects)
        command.commit()
    }

    func setHover(_ point: CGPoint?, active: Bool) {
        hovering = active
        if let point { hoverPoint = point }
    }

    // Hands a frame to the system: the committed ink, the hover square and the
    // predicted segment. The commit time is the probe's ref_commit.
    func present(predictedTo predicted: CGPoint?) {
        guard let drawable = (layer as! CAMetalLayer).nextDrawable() else { return }
        present(drawable, predicted: predicted)
    }

    // The low-latency modes take the drawable on a background queue and wait
    // for it here for at most waitMilliseconds. UIUpdateActionPhase.h advises
    // against nextDrawable on the main thread during a UI update and against
    // blocking the update for a new drawable.
    func presentLowLatency(predictedTo predicted: CGPoint?, waitMilliseconds: Int) {
        guard let drawable = drawable(waiting: waitMilliseconds) else { return }
        present(drawable, predicted: predicted)
    }

    private func drawable(waiting milliseconds: Int) -> CAMetalDrawable? {
        let group = DispatchGroup()
        group.enter()
        var drawable: CAMetalDrawable?
        drawableQueue.async { [self] in
            drawable = (layer as! CAMetalLayer).nextDrawable()
            group.leave()
        }
        guard group.wait(timeout: .now() + .milliseconds(milliseconds)) == .success else {
            return nil
        }
        return drawable
    }

    private func present(_ drawable: CAMetalDrawable, predicted: CGPoint?) {
        guard let ink else { return }
        if recordsPresentedTime {
            // presentedTime is on the mach clock that UITouch.timestamp uses.
            // The row's x is the drawable count and extra the presented time
            // in microseconds, the unit of the touch timestamps. The
            // simulator's MTLDrawable lacks both members.
            #if !targetEnvironment(simulator)
            presentedLock.lock()
            presentedCount += 1
            let index = presentedCount
            presentedLock.unlock()
            drawable.addPresentedHandler { presented in
                Probe.shared.mark("ref_presented", Double(index), 0,
                                  Int64((presented.presentedTime * 1e6).rounded()))
            }
            #endif
        }
        let command = queue.makeCommandBuffer()!
        if let blit = command.makeBlitCommandEncoder() {
            blit.copy(from: ink, sourceSlice: 0, sourceLevel: 0,
                      sourceOrigin: MTLOrigin(x: 0, y: 0, z: 0),
                      sourceSize: MTLSize(width: ink.width, height: ink.height, depth: 1),
                      to: drawable.texture, destinationSlice: 0, destinationLevel: 0,
                      destinationOrigin: MTLOrigin(x: 0, y: 0, z: 0))
            blit.endEncoding()
        }
        var overlay = [simd_float4]()
        if hovering && !pressed {
            overlay.append(rect(at: hoverPoint, half: 10.5))
        }
        if let predicted, let last = lastPoint, predicted != last {
            overlay += segment(last, predicted, half: 10)
        }
        if !overlay.isEmpty {
            encode(command, drawable.texture, clear: false, rects: overlay)
        }
        command.present(drawable)
        command.commit()
        Probe.shared.mark("ref_commit", 0, 0, 0)
    }
}

final class RootController: UIViewController {
    private let mode: ReferenceMode
    private var metal: MetalCanvas?
    private var displayLink: CADisplayLink?
    private var updateLink: AnyObject?
    private var pending = [CGPoint]()
    private var pendingPresent = false
    private var finishing = false

    init(mode: ReferenceMode) {
        self.mode = mode
        super.init(nibName: nil, bundle: nil)
    }
    required init?(coder: NSCoder) { fatalError() }

    override func viewDidLoad() {
        super.viewDidLoad()
        view.backgroundColor = .white
    }

    override func viewDidAppear(_ animated: Bool) {
        super.viewDidAppear(animated)
        if mode == .pencilkit {
            installPencilKit()
        } else {
            installMetal()
        }
    }

    // MARK: - metal

    private func installMetal() {
        let canvas = MetalCanvas(frame: view.bounds)
        canvas.autoresizingMask = [.flexibleWidth, .flexibleHeight]
        view.addSubview(canvas)
        metal = canvas

        let recognizer = PencilRecognizer()
        recognizer.cancelsTouchesInView = false
        recognizer.delaysTouchesBegan = false
        recognizer.delaysTouchesEnded = false
        recognizer.allowedTouchTypes = [NSNumber(value: UITouch.TouchType.pencil.rawValue)]
        recognizer.onBegan = { [weak self] touches, event in self?.began(touches, event, in: canvas) }
        recognizer.onMoved = { [weak self] touches, event in self?.moved(touches, event, in: canvas) }
        recognizer.onEnded = { [weak self] touches, event in self?.ended(touches, event, in: canvas) }
        canvas.addGestureRecognizer(recognizer)

        let hover = UIHoverGestureRecognizer(target: self, action: #selector(hoverChanged(_:)))
        canvas.addGestureRecognizer(hover)

        if mode == .metalDisplaylink {
            let link = CADisplayLink(target: self, selector: #selector(tick(_:)))
            link.preferredFrameRateRange = CAFrameRateRange(minimum: 120, maximum: 120, preferred: 120)
            link.add(to: .main, forMode: .common)
            displayLink = link
        } else if mode.usesUpdateLink {
            installUpdateLink(canvas)
        } else {
            // The first frame on screen: white, as the canvas the capture looks for.
            canvas.present(predictedTo: nil)
        }
    }

    // Asks UIKit for low-latency pencil event dispatch (UIUpdateLink.h: the
    // low-latency phase group runs only when the application requests it) and
    // draws and presents in the phase after the low-latency event handlers.
    // UIUpdateActionPhase.h: changes made before or during
    // LowLatencyCATransactionCommit appear on screen with this update.
    private func installUpdateLink(_ canvas: MetalCanvas) {
        if #available(iOS 18.0, *) {
            let link = UIUpdateLink(view: canvas)
            link.wantsLowLatencyEventDispatch = true
            link.wantsImmediatePresentation = mode == .metalImmediatePresent
            link.preferredFrameRateRange = CAFrameRateRange(minimum: 120, maximum: 120, preferred: 120)
            link.addAction(to: .afterLowLatencyEventDispatch) { [weak self, weak canvas] _, info in
                guard let self else { return }
                // UIUpdateInfo reports what the system granted, so the probe
                // says whether the low-latency update happened and whether
                // immediate presentation is expected.
                Probe.shared.mark("ios_update_link",
                                  info.isLowLatencyEventDispatchConfirmed ? 1 : 0,
                                  info.isImmediatePresentationExpected ? 1 : 0,
                                  self.mode.code)
                self.flushPending(canvas)
            }
            // An update whose events arrived outside the low-latency group has
            // no afterLowLatencyEventDispatch action; this fallback still
            // presents what the touches collected.
            link.addAction(to: .afterUpdateComplete) { [weak self, weak canvas] _, _ in
                self?.flushPending(canvas)
            }
            link.isEnabled = true
            updateLink = link
            canvas.recordsPresentedTime = true
            Probe.shared.mark("ios_update_link_request",
                              link.wantsLowLatencyEventDispatch ? 1 : 0,
                              link.wantsImmediatePresentation ? 1 : 0, mode.code)
        }
    }

    // Adds the collected points to the ink, finishes a stroke that ended, and
    // presents the result once.
    private func flushPending(_ canvas: MetalCanvas?) {
        guard let canvas else { return }
        let points = pending
        if !points.isEmpty {
            pending.removeAll(keepingCapacity: true)
            pendingPresent = true
            if canvas.pressed {
                canvas.add(points)
            } else {
                canvas.start(at: points[0])
                canvas.add(Array(points.dropFirst()))
            }
        }
        if finishing {
            finishing = false
            canvas.finish()
            pendingPresent = true
        }
        if pendingPresent {
            pendingPresent = false
            canvas.presentLowLatency(predictedTo: nil, waitMilliseconds: 2)
        }
    }

    private func coalesced(_ touch: UITouch, _ event: UIEvent?) -> [UITouch] {
        if let list = event?.coalescedTouches(for: touch), !list.isEmpty { return list }
        return [touch]
    }

    private func log(_ touches: [UITouch], in view: UIView) {
        for touch in touches {
            let point = touch.location(in: view)
            Probe.shared.mark("ios_pencil_sample", Double(point.x), Double(point.y),
                              Int64((touch.timestamp * 1e6).rounded()))
        }
    }

    private func began(_ touches: [UITouch], _ event: UIEvent?, in canvas: MetalCanvas) {
        var points = [CGPoint]()
        for touch in touches {
            let samples = coalesced(touch, event)
            log(samples, in: canvas)
            points += samples.map { $0.location(in: canvas) }
        }
        guard let first = points.first else { return }
        if mode == .metalDisplaylink || updateLink != nil {
            pending += points
            return
        }
        canvas.start(at: first)
        canvas.add(Array(points.dropFirst()))
        canvas.present(predictedTo: nil)
    }

    private func moved(_ touches: [UITouch], _ event: UIEvent?, in canvas: MetalCanvas) {
        var points = [CGPoint]()
        for touch in touches {
            let samples = coalesced(touch, event)
            log(samples, in: canvas)
            points += samples.map { $0.location(in: canvas) }
        }
        if mode == .metalDisplaylink || updateLink != nil {
            pending += points
            return
        }
        canvas.add(points)
        // The last predicted touch extends the line past the last real sample.
        var predicted: CGPoint?
        if mode == .metalPredicted, let touch = touches.first,
           let last = event?.predictedTouches(for: touch)?.last {
            predicted = last.location(in: canvas)
        }
        canvas.present(predictedTo: predicted)
    }

    private func ended(_ touches: [UITouch], _ event: UIEvent?, in canvas: MetalCanvas) {
        var points = [CGPoint]()
        for touch in touches {
            let samples = coalesced(touch, event)
            log(samples, in: canvas)
            points += samples.map { $0.location(in: canvas) }
        }
        if mode == .metalDisplaylink {
            canvas.finish()
            pending += points
            return
        }
        if updateLink != nil {
            pending += points
            finishing = true
            return
        }
        canvas.finish()
        canvas.add(points)
        canvas.present(predictedTo: nil)
    }

    @objc private func tick(_ link: CADisplayLink) {
        guard let canvas = metal else { return }
        if !pending.isEmpty {
            canvas.add(pending)
            pending.removeAll(keepingCapacity: true)
        }
        canvas.present(predictedTo: nil)
    }

    @objc private func hoverChanged(_ gesture: UIHoverGestureRecognizer) {
        guard let canvas = metal else { return }
        let active = gesture.state == .began || gesture.state == .changed
        canvas.setHover(gesture.location(in: canvas), active: active)
        if mode == .metalDisplaylink { return }
        if updateLink != nil {
            pendingPresent = true
            return
        }
        canvas.present(predictedTo: nil)
    }

    // MARK: - pencilkit

    private func installPencilKit() {
        let canvas = PKCanvasView(frame: view.bounds)
        canvas.autoresizingMask = [.flexibleWidth, .flexibleHeight]
        canvas.backgroundColor = .white
        canvas.isOpaque = true
        canvas.isScrollEnabled = false
        canvas.drawingPolicy = .pencilOnly
        canvas.tool = PKInkingTool(.pen, color: .black, width: 20)
        view.addSubview(canvas)

        // PencilKit draws with its own recognizers; this one only logs the
        // samples and leaves the touches to them.
        let recognizer = PencilRecognizer()
        recognizer.cancelsTouchesInView = false
        recognizer.delaysTouchesBegan = false
        recognizer.delaysTouchesEnded = false
        recognizer.allowedTouchTypes = [NSNumber(value: UITouch.TouchType.pencil.rawValue)]
        recognizer.onBegan = { [weak self] touches, event in self?.pencil(touches, event, in: canvas) }
        recognizer.onMoved = { [weak self] touches, event in self?.pencil(touches, event, in: canvas) }
        recognizer.onEnded = { [weak self] touches, event in self?.pencil(touches, event, in: canvas) }
        canvas.addGestureRecognizer(recognizer)
    }

    private func pencil(_ touches: [UITouch], _ event: UIEvent?, in canvas: PKCanvasView) {
        for touch in touches {
            log(coalesced(touch, event), in: canvas)
        }
    }
}

// The entry the probe application calls: -reference <mode> selects a drawing
// path, and the probe log holds the mode it ran in (0 metal-immediate,
// 1 metal-displaylink, 2 metal-predicted, 3 pencilkit, 4 metal-lowlatency,
// 5 metal-immediate-present), so a run that lost its launch argument is
// visible in the analysis.
enum PenReference {
    static func mode(in arguments: [String]) -> ReferenceMode? {
        guard let index = arguments.firstIndex(of: "-reference"),
              arguments.indices.contains(index + 1) else { return nil }
        return ReferenceMode(rawValue: arguments[index + 1]) ?? .metalImmediate
    }

    static func root(mode: ReferenceMode) -> UIViewController {
        Probe.shared.start()
        Probe.shared.mark("ref_mode", 0, 0, mode.code)
        return RootController(mode: mode)
    }
}
