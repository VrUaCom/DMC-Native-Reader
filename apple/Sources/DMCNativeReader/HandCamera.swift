// This iPhone or iPad as the camera in the hand of another device's scene
// (spider/phone_camera.h): the picture drawn over there over the whole screen,
// the core's buttons, the fingers and ARKit's steps and turns handed to the
// core. No file is open here.
#if os(iOS)
import ARKit
import CDMCReader
import SwiftUI
import UIKit

struct HandCameraScreen: UIViewRepresentable {
    @ObservedObject var model: ViewerModel

    func makeUIView(context: Context) -> HandCameraUIView {
        let view = HandCameraUIView()
        view.onMenu = { [weak model] in model?.phoneShown = true }
        view.onMessage = { [weak model] in model?.message = $0 }
        return view
    }

    func updateUIView(_ view: HandCameraUIView, context: Context) { view.inHand = model.handHeld }
    static func dismantleUIView(_ view: HandCameraUIView, coordinator: ()) { view.stop() }
}

final class HandCameraUIView: UIView, ARSessionDelegate {
    var onMenu: () -> Void = {}
    var onMessage: (String) -> Void = { _ in }
    var inHand = false { didSet { if inHand != oldValue { follow() } } }

    private let picture = UIImageView()
    private let tools = UIStackView()
    private var toolsDrawn = ""
    private var link: CADisplayLink?
    private var toolsLast = 0.0
    private var number: Int64 = 0
    private var fingers: [ObjectIdentifier: (id: Int64, at: CGPoint)] = [:]
    private var nextFinger: Int64 = 0
    private let session = ARSession()
    private var last: simd_float3?

    override init(frame: CGRect) {
        super.init(frame: frame)
        backgroundColor = .black
        isMultipleTouchEnabled = true
        picture.contentMode = .scaleAspectFit
        picture.accessibilityLabel = "The other device's picture"
        picture.isAccessibilityElement = true
        tools.distribution = .fillEqually
        for view in [picture, tools] {
            view.translatesAutoresizingMaskIntoConstraints = false
            addSubview(view)
        }
        NSLayoutConstraint.activate([
            picture.topAnchor.constraint(equalTo: topAnchor), picture.bottomAnchor.constraint(equalTo: bottomAnchor),
            picture.leadingAnchor.constraint(equalTo: leadingAnchor), picture.trailingAnchor.constraint(equalTo: trailingAnchor),
            tools.leadingAnchor.constraint(equalTo: safeAreaLayoutGuide.leadingAnchor), tools.trailingAnchor.constraint(equalTo: safeAreaLayoutGuide.trailingAnchor),
            tools.bottomAnchor.constraint(equalTo: safeAreaLayoutGuide.bottomAnchor), tools.heightAnchor.constraint(equalToConstant: 48),
        ])
        session.delegate = self
        UIApplication.shared.isIdleTimerDisabled = true
        let link = CADisplayLink(target: self, selector: #selector(step))
        link.add(to: .main, forMode: .common)
        self.link = link
    }

    required init?(coder: NSCoder) { nil }

    func stop() {
        link?.invalidate()
        link = nil
        session.pause()
        dmc_phone_rest()
        UIApplication.shared.isIdleTimerDisabled = false
    }

    private static func take(_ bytes: UnsafeMutablePointer<UInt8>?, _ size: Int) -> Data? {
        guard let bytes else { return nil }
        defer { dmc_phone_bytes_free(bytes) }
        return Data(bytes: bytes, count: size)
    }

    @objc private func step(_ link: CADisplayLink) {
        var size = 0
        if let jpeg = Self.take(dmc_phone_picture(&number, &size), size) { picture.image = UIImage(data: jpeg) }
        if let photo = Self.take(dmc_phone_photo(&size), size) { save(photo) }
        guard link.timestamp - toolsLast > 0.4 else { return }
        toolsLast = link.timestamp
        refreshTools()
    }

    private func refreshTools() {
        guard let menu = dmc_phone_tools() else { return }
        defer { dmc_menu_free(menu) }
        let rows = (0..<dmc_menu_count(menu)).compactMap { index in
            dmc_menu_at(menu, index).map { (id: $0.pointee.id, label: String(cString: $0.pointee.label), icon: $0.pointee.icon.map { String(cString: $0) } ?? "") }
        }
        let drawn = rows.map { $0.label + $0.icon }.joined()
        guard drawn != toolsDrawn else { return }
        toolsDrawn = drawn
        tools.arrangedSubviews.forEach { $0.removeFromSuperview() }
        for row in rows { addTool(row.icon, row.label) { [weak self] in dmc_phone_tool(row.id); self?.toolsLast = 0 } }
        addTool("⋮", "The session: in my hand, fingers, end") { [weak self] in self?.onMenu() }
    }

    private func addTool(_ icon: String, _ label: String, _ action: @escaping () -> Void) {
        let button = UIButton(type: .system, primaryAction: UIAction(title: icon) { _ in action() })
        button.accessibilityLabel = label
        button.tintColor = .white
        button.backgroundColor = UIColor(white: 0, alpha: 0.45)
        button.titleLabel?.font = .systemFont(ofSize: 20)
        tools.addArrangedSubview(button)
    }

    /// Among the app's documents, which the Files app shows.
    private func save(_ jpeg: Data) {
        let stamp = DateFormatter()
        stamp.locale = Locale(identifier: "en_US_POSIX")
        stamp.dateFormat = "yyyy-MM-dd HH-mm-ss"
        let name = "DMC photo \(stamp.string(from: Date())).jpg"
        let folder = FileManager.default.urls(for: .documentDirectory, in: .userDomainMask)[0]
        do {
            try jpeg.write(to: folder.appendingPathComponent(name))
            onMessage("Saved \(name).")
        } catch { onMessage("The photo was not saved: \(error.localizedDescription)") }
    }

    // MARK: Fingers

    private func send() {
        let down = fingers.values.map { dmc_finger(id: $0.id, x: Float($0.at.x), y: Float($0.at.y)) }.sorted { $0.id < $1.id }
        dmc_phone_touch(down, down.count, Float(bounds.width), Float(bounds.height))
    }
    override func touchesBegan(_ touches: Set<UITouch>, with event: UIEvent?) {
        for touch in touches {
            fingers[ObjectIdentifier(touch)] = (nextFinger, touch.location(in: self))
            nextFinger += 1
        }
        send()
    }
    override func touchesMoved(_ touches: Set<UITouch>, with event: UIEvent?) {
        for touch in touches { fingers[ObjectIdentifier(touch)]?.at = touch.location(in: self) }
        send()
    }
    override func touchesEnded(_ touches: Set<UITouch>, with event: UIEvent?) {
        for touch in touches { fingers[ObjectIdentifier(touch)] = nil }
        send()
    }
    override func touchesCancelled(_ touches: Set<UITouch>, with event: UIEvent?) { touchesEnded(touches, with: event) }

    // MARK: The hand

    private func follow() {
        last = nil
        dmc_phone_rest()
        guard inHand else { return session.pause() }
        guard ARWorldTrackingConfiguration.isSupported else {
            onMessage("This device cannot follow its own steps: move the camera with your fingers.")
            return
        }
        session.run(ARWorldTrackingConfiguration(), options: [.resetTracking])
    }

    func session(_ session: ARSession, didUpdate frame: ARFrame) {
        guard case .normal = frame.camera.trackingState else {
            last = nil
            dmc_phone_rest()
            return
        }
        // The camera's axes are those of the device held with its home side to the right.
        let m = frame.camera.transform
        let x = simd_float3(m.columns.0.x, m.columns.0.y, m.columns.0.z), y = simd_float3(m.columns.1.x, m.columns.1.y, m.columns.1.z)
        let ahead = -simd_float3(m.columns.2.x, m.columns.2.y, m.columns.2.z), now = simd_float3(m.columns.3.x, m.columns.3.y, m.columns.3.z)
        let right: simd_float3, up: simd_float3
        switch window?.windowScene?.interfaceOrientation ?? .portrait {
        case .landscapeRight: (right, up) = (x, y)
        case .landscapeLeft: (right, up) = (-x, -y)
        case .portraitUpsideDown: (right, up) = (-y, x)
        default: (right, up) = (y, -x)
        }
        dmc_phone_turn(atan2(ahead.x, -ahead.z), asin(max(-1, min(1, ahead.y))), atan2(-right.y, up.y))
        if let last {
            let level = simd_length(simd_float2(ahead.x, ahead.z))
            if level > 1e-3 {
                let fx = ahead.x / level, fz = ahead.z / level, moved = now - last
                dmc_phone_step(moved.x * fx + moved.z * fz, moved.x * -fz + moved.z * fx, moved.y)
            }
        }
        last = now
    }

    func session(_ session: ARSession, didFailWithError error: Error) {
        last = nil
        onMessage("The device's steps cannot be followed: \(error.localizedDescription)")
    }
}
#endif
