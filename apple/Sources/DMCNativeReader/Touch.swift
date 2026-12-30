// Fingers on the view of an iPhone or iPad. The gestures are the core's
// (spider/touch.h), the same as on Android: this file hands over the fingers
// and the time, and does what the core asks of a shell.
#if os(iOS)
import CDMCReader
import SwiftUI
import UIKit

/// The numbers beside the fingers (zoom, distance, turn): the core's line.
/// Its own object, so a pinch does not rebuild the window.
@MainActor
final class TouchReadout: ObservableObject {
    static let shared = TouchReadout()
    @Published private(set) var line = ""
    @Published private(set) var at = CGPoint.zero
    private var generation = 0

    func show(_ line: String, at point: CGPoint) {
        generation += 1
        self.line = line
        at = point
    }

    func fade() {
        generation += 1
        let mine = generation
        DispatchQueue.main.asyncAfter(deadline: .now() + 0.6) { if mine == self.generation { self.line = "" } }
    }

    func drop() { generation += 1; line = "" }
}

struct TouchReadoutView: View {
    @ObservedObject private var readout = TouchReadout.shared

    var body: some View {
        GeometryReader { area in
            if !readout.line.isEmpty {
                Text(readout.line)
                    .font(.system(.title3, design: .rounded).monospacedDigit())
                    .foregroundStyle(.white)
                    .padding(.horizontal, 12)
                    .padding(.vertical, 6)
                    .background(.black.opacity(0.45), in: Capsule())
                    .fixedSize()
                    .position(x: min(max(readout.at.x, 90), max(90, area.size.width - 90)), y: max(readout.at.y - 90, 30))
            }
        }
        .allowsHitTesting(false)
    }
}

struct TouchSurface: UIViewRepresentable {
    let model: ViewerModel

    func makeUIView(context: Context) -> TouchHostView {
        let view = TouchHostView()
        view.model = model
        return view
    }

    func updateUIView(_ view: TouchHostView, context: Context) { view.model = model }
}

final class TouchHostView: UIView {
    weak var model: ViewerModel? {
        didSet { model?.forgetTouch = { [weak self] in self?.forget() } }
    }
    private let recogniser = dmc_touch_new()
    private var on: [(touch: UITouch, id: Int64)] = []
    private var nextID: Int64 = 0
    private var link: CADisplayLink?

    override init(frame: CGRect) {
        super.init(frame: frame)
        isMultipleTouchEnabled = true
        backgroundColor = .clear
    }

    required init?(coder: NSCoder) { nil }

    deinit { dmc_touch_free(recogniser) }

    private func forget() {
        dmc_touch_clear(recogniser)
        stopTicking()
        TouchReadout.shared.drop()
    }

    /// Pixels, as the view's frames and Android's fingers are counted in.
    private var surface: dmc_touch_surface {
        let scale = Float(Platform.screenScale)
        // An iPad's glass has 132 points an inch, an iPhone's about 160.
        let perInch: Float = traitCollection.userInterfaceIdiom == .pad ? 132 : 160
        return dmc_touch_surface(width: Int32(bounds.width * Platform.screenScale), height: Int32(bounds.height * Platform.screenScale),
                                 density: scale, per_mm: perInch * scale / 25.4, allowed: Gestures.allowed,
                                 room_shown: model?.roomDrawn ?? false, flat: model?.isFlat ?? false)
    }

    private func send(_ phase: Int, _ changed: Int64) {
        guard let model else { return }
        let scale = Platform.screenScale
        let fingers = on.map { item -> dmc_finger in
            let at = item.touch.location(in: self)
            return dmc_finger(id: item.id, x: Float(at.x * scale), y: Float(at.y * scale))
        }
        if model.isPicture {
            // A flat picture has rules of its own (picture_view.h), in points.
            let points = on.map { item -> dmc_finger in
                let at = item.touch.location(in: self)
                return dmc_finger(id: item.id, x: Float(at.x), y: Float(at.y))
            }
            return model.touchPicture(phase: phase, changed: changed, fingers: points, seconds: CACurrentMediaTime())
        }
        var area = surface
        var camera = model.camera
        var count = 0
        camera.touched { view in
            count = dmc_touch_send(recogniser, model.session?.handle, Int32(phase), changed, fingers, fingers.count,
                                   CACurrentMediaTime(), &area, &view)
        }
        answer(count, camera, model)
        if dmc_touch_busy(recogniser) { startTicking() }
    }

    private func answer(_ count: Int, _ camera: ViewCamera, _ model: ViewerModel) {
        let events = (0..<count).map { index -> (dmc_touch_event, String) in
            let event = dmc_touch_event_at(recogniser, index)
            return (event, event.line.map { String(cString: $0) } ?? "")
        }
        if camera != model.camera { model.camera = camera }
        let scale = Platform.screenScale
        for (event, line) in events {
            let at = CGPoint(x: CGFloat(event.x) / scale, y: CGFloat(event.y) / scale)
            switch Int(event.act) {
            case Int(DMC_ACT_SHOW_ZOOM), Int(DMC_ACT_SHOW_DOLLY), Int(DMC_ACT_SHOW_TURN): TouchReadout.shared.show(line, at: at)
            case Int(DMC_ACT_FADE_READOUT): TouchReadout.shared.fade()
            case Int(DMC_ACT_DROP_READOUT): TouchReadout.shared.drop()
            case Int(DMC_ACT_HOLD):
                if model.touchHeld(at: at, camera: event.value != 0) { dmc_touch_scrub(recogniser) }
            default: model.touched(Int(event.act), at: at, value: event.value, line: line)
            }
        }
    }

    // MARK: Time

    private func startTicking() {
        guard link == nil else { return }
        let next = CADisplayLink(target: TickTarget(self), selector: #selector(TickTarget.tick))
        next.add(to: .main, forMode: .common)
        link = next
    }

    private func stopTicking() {
        link?.invalidate()
        link = nil
    }

    fileprivate func tick() {
        guard let model, dmc_touch_busy(recogniser) else { return stopTicking() }
        var area = surface
        var camera = model.camera
        var count = 0
        camera.touched { view in count = dmc_touch_tick(recogniser, CACurrentMediaTime(), &area, &view) }
        answer(count, camera, model)
    }

    override func willMove(toWindow window: UIWindow?) {
        super.willMove(toWindow: window)
        if window == nil { on = []; forget() }
    }

    // MARK: Fingers

    override func touchesBegan(_ touches: Set<UITouch>, with event: UIEvent?) {
        for touch in touches {
            nextID += 1
            on.append((touch, nextID))
            send(DMC_TOUCH_DOWN_PHASE, nextID)
        }
    }

    override func touchesMoved(_ touches: Set<UITouch>, with event: UIEvent?) { send(DMC_TOUCH_MOVE_PHASE, -1) }

    override func touchesEnded(_ touches: Set<UITouch>, with event: UIEvent?) {
        for touch in touches {
            guard let index = on.firstIndex(where: { $0.touch === touch }) else { continue }
            send(DMC_TOUCH_UP_PHASE, on[index].id)
            on.remove(at: index)
        }
    }

    override func touchesCancelled(_ touches: Set<UITouch>, with event: UIEvent?) {
        on = []
        send(DMC_TOUCH_CANCEL_PHASE, -1)
    }
}

/// A display link holds its target: this one does not hold the view.
@MainActor
private final class TickTarget: NSObject {
    private weak var view: TouchHostView?
    init(_ view: TouchHostView) { self.view = view }
    @objc func tick(_ link: CADisplayLink) {
        if let view { view.tick() } else { link.invalidate() }
    }
}

private let DMC_TOUCH_DOWN_PHASE = Int(DMC_TOUCH_DOWN), DMC_TOUCH_MOVE_PHASE = Int(DMC_TOUCH_MOVE)
private let DMC_TOUCH_UP_PHASE = Int(DMC_TOUCH_UP), DMC_TOUCH_CANCEL_PHASE = Int(DMC_TOUCH_CANCEL)

extension ViewerModel {
    var roomDrawn: Bool { roomName != nil && roomShown && !isFlat }

    /// What the core's recogniser asks for: Android's DmcRenderView.onTouchEvents.
    func touched(_ act: Int, at point: CGPoint, value: Float, line: String) {
        switch act {
        case Int(DMC_ACT_TAP): tapped(at: point)
        case Int(DMC_ACT_DOUBLE_TAP):
            if value != 0 { return focus(at: point) }
            if roomDrawn, pickKind(at: point, place: true) == Int(DMC_PICK_PLACED.rawValue) {
                message = "Model placed here"
                requestFrame()
            } else {
                resetCamera()
                message = "View reset"
            }
        case Int(DMC_ACT_SCRUB): seekMotion(to: scrubFrame + value); scrubFrame = motionFrame
        case Int(DMC_ACT_SCRUB_END):
            message = "Frame \(Int(scrubFrame.rounded()))"
            if scrubWasPlaying { togglePlaying() }
        case Int(DMC_ACT_STEP_MOTION): stepMotionCard(Int(value))
        case Int(DMC_ACT_STEP_VARIANT):
            guard variants.count > 1 else { message = "No other positions here"; return }
            let next = (variantIndex + Int(value) + variants.count) % variants.count
            selectVariant(next)
            message = variants[next]
        case Int(DMC_ACT_TOGGLE_BARS):
            barsHidden.toggle()
            message = barsHidden ? "Full view — swipe down from the top to bring the bars back" : "Bars shown"
        case Int(DMC_ACT_TAKE_PICTURE): takePhoto()
        case Int(DMC_ACT_STEP_EXPOSURE):
            guard let index = cameraRows.firstIndex(where: { $0.id == "exposure_compensation" }) else { return }
            let row = cameraRows[index]
            let current = index < cameraChoices.count ? cameraChoices[index] : row.start
            let next = min(max(current + Int(value), 0), row.options.count - 1)
            if next != current { setCamera(row, option: next) }
            message = "\(row.label): \(row.options[next])"
        case Int(DMC_ACT_LEVEL): levelCamera()
        case Int(DMC_ACT_CAMERA_TAKEN): message = "Free camera: Actions → Cutscene camera gives the view back to the cuts."
        case Int(DMC_ACT_SAY), Int(DMC_ACT_FOLLOW):
            message = line
            requestFrame()
        default: break
        }
    }

    /// True: the finger steps through the motion from here on.
    func touchHeld(at point: CGPoint, camera: Bool) -> Bool {
        if camera { focusLock(); return false }
        guard hold(at: point, scrub: true) else { return false }
        scrubWasPlaying = playing
        if playing { togglePlaying() }
        scrubFrame = motionFrame.isFinite ? motionFrame : 0
        return true
    }

    /// The model: its motion stops or goes on; else what is under the finger.
    private func tapped(at point: CGPoint) {
        if motionFrame.isFinite, pickKind(at: point, place: false) == Int(DMC_PICK_MODEL.rawValue) {
            togglePlaying()
            message = playing ? "▶ Playing" : "⏸ Paused"
        } else {
            click(at: point, place: false)
        }
    }

    private func pickKind(at point: CGPoint, place: Bool) -> Int {
        guard let session, !isPicture else { return -1 }
        let (width, height) = frameSize()
        return Int(session.pick(width: width, height: height, camera: camera, flags: viewFlags,
                                x: Float(point.x / max(1, viewSize.width)) * Float(width),
                                y: Float(point.y / max(1, viewSize.height)) * Float(height), place: place).kind)
    }

    private func stepMotionCard(_ by: Int) {
        guard !motionCards.isEmpty else { message = "No animations here"; return }
        let now = motionCards.firstIndex { $0.id == activeCard }
        let next = now.map { ($0 + by + motionCards.count) % motionCards.count } ?? (by > 0 ? 0 : motionCards.count - 1)
        play(card: motionCards[next])
    }
}
#endif
