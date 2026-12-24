// The view's Metal layer: the core draws frames straight onto it
// (dmc_view.window, DMC_RENDER_SHOWN) instead of handing their pixels back.
// Whether a frame goes there is the core's call; the shell only hands the
// layer over and shows it while the last frame was drawn on it.

import CDMCReader
import QuartzCore
import SwiftUI
#if os(macOS)
import AppKit

final class PresentHostView: NSView {
    let metalLayer = CAMetalLayer()

    override init(frame: NSRect) {
        super.init(frame: frame)
        // Layer-hosting: AppKit leaves the layer's contents to the GPU.
        metalLayer.contentsGravity = .resizeAspect
        metalLayer.isOpaque = false
        metalLayer.backgroundColor = NSColor.clear.cgColor
        metalLayer.autoresizingMask = [.layerWidthSizable, .layerHeightSizable]
        layer = metalLayer
        wantsLayer = true
    }

    required init?(coder: NSCoder) { nil }
}

struct PresentSurface: NSViewRepresentable {
    let model: ViewerModel

    func makeNSView(context: Context) -> PresentHostView {
        let view = PresentHostView()
        model.presentLayer = view.metalLayer
        return view
    }

    func updateNSView(_ nsView: PresentHostView, context: Context) {
        if model.presentLayer !== nsView.metalLayer { model.presentLayer = nsView.metalLayer }
    }

    static func dismantleNSView(_ nsView: PresentHostView, coordinator: ()) {
        dmc_gpu_release(Unmanaged.passUnretained(nsView.metalLayer).toOpaque())
    }
}
#else
import UIKit

final class PresentHostView: UIView {
    override class var layerClass: AnyClass { CAMetalLayer.self }
    var metalLayer: CAMetalLayer { layer as! CAMetalLayer }
    weak var model: ViewerModel?

    override init(frame: CGRect) {
        super.init(frame: frame)
        metalLayer.contentsGravity = .resizeAspect
        metalLayer.isOpaque = false
        backgroundColor = .clear
    }

    required init?(coder: NSCoder) { nil }

    override func didMoveToWindow() {
        super.didMoveToWindow()
        if let model { TwoFingerPan.watch(self, model: model) }
    }
}

struct PresentSurface: UIViewRepresentable {
    let model: ViewerModel

    func makeUIView(context: Context) -> PresentHostView {
        let view = PresentHostView()
        view.model = model
        model.presentLayer = view.metalLayer
        return view
    }

    func updateUIView(_ view: PresentHostView, context: Context) {
        if model.presentLayer !== view.metalLayer { model.presentLayer = view.metalLayer }
        TwoFingerPan.watch(view, model: model)
    }

    static func dismantleUIView(_ view: PresentHostView, coordinator: ()) {
        dmc_gpu_release(Unmanaged.passUnretained(view.metalLayer).toOpaque())
    }
}
#endif
