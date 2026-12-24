// What macOS and iOS do differently, in one place: the panels that pick and
// save files, the clipboard, alerts and the greys. Everything else in this
// folder is the same source for both; the core decides, as on every platform.
import AVFoundation
import SwiftUI
import UniformTypeIdentifiers
#if os(macOS)
import AppKit
#else
import UIKit
#endif

extension Color {
    /// The shell's greys, the same on both systems.
    static func grey(_ white: Double) -> Color { Color(.sRGB, white: white, opacity: 1) }
    static var barBackground: Color {
        #if os(macOS)
        Color(nsColor: .windowBackgroundColor)
        #else
        Color(uiColor: .secondarySystemBackground)
        #endif
    }
}

@MainActor
enum Platform {
    static var screenScale: CGFloat {
        #if os(macOS)
        NSScreen.main?.backingScaleFactor ?? 2
        #else
        UIScreen.main.scale
        #endif
    }

    static func copy(_ text: String) {
        #if os(macOS)
        NSPasteboard.general.clearContents()
        NSPasteboard.general.setString(text, forType: .string)
        #else
        UIPasteboard.general.string = text
        #endif
    }

    static func alert(_ title: String, _ text: String) {
        #if os(macOS)
        let alert = NSAlert()
        alert.messageText = title
        alert.informativeText = text
        alert.runModal()
        #else
        let alert = UIAlertController(title: title, message: text, preferredStyle: .alert)
        alert.addAction(UIAlertAction(title: "OK", style: .default))
        present(alert)
        #endif
    }

    /// Asks before something that cannot be taken back.
    static func confirm(_ title: String, _ text: String, action: String, _ done: @escaping () -> Void) {
        #if os(macOS)
        let ask = NSAlert()
        ask.messageText = title
        ask.informativeText = text
        ask.addButton(withTitle: action)
        ask.addButton(withTitle: "Cancel")
        if ask.runModal() == .alertFirstButtonReturn { done() }
        #else
        let ask = UIAlertController(title: title, message: text, preferredStyle: .alert)
        ask.addAction(UIAlertAction(title: action, style: .destructive) { _ in done() })
        ask.addAction(UIAlertAction(title: "Cancel", style: .cancel))
        present(ask)
        #endif
    }

    static func quit() {
        #if os(macOS)
        NSApp.terminate(nil)
        #else
        exit(0)
        #endif
    }

    /// The two C APIs, the app's and its core's, must be one.
    static func checkCore() {
        if dmcApiMismatch { alert("This app and its core do not match", "Build both again: apple/build-mac.sh or apple/build-ios.sh.") }
    }
}

/// Picks files: one or more, or a folder.
@MainActor
enum OpenPanel {
    static func choose(_ done: @escaping (URL) -> Void) {
        pick(message: "A DMC resource: .mod, .scm, .pac, .ptx, .dds, .mot") { if let url = $0.first { done(url) } }
    }

    static func chooseMany(_ done: @escaping ([URL]) -> Void) { pick(many: true, done: done) }

    static func chooseFolder(message: String, _ done: @escaping (URL) -> Void) {
        pick(types: [.folder], message: message) { if let url = $0.first { done(url) } }
    }

    static func chooseImage(_ done: @escaping (URL) -> Void) {
        pick(types: [.png, UTType(filenameExtension: "dds") ?? .data, .data]) { if let url = $0.first { done(url) } }
    }

    private static func pick(types: [UTType] = [.item], many: Bool = false, message: String = "", done: @escaping ([URL]) -> Void) {
        #if os(macOS)
        let panel = NSOpenPanel()
        let folder = types == [.folder]
        panel.canChooseFiles = !folder
        panel.canChooseDirectories = folder
        panel.allowsMultipleSelection = many
        if !message.isEmpty { panel.message = message }
        if !folder, types != [.item] {
            panel.allowedContentTypes = types
            panel.allowsOtherFileTypes = true
        }
        if panel.runModal() == .OK, !panel.urls.isEmpty { done(panel.urls) }
        #else
        let picker = UIDocumentPickerViewController(forOpeningContentTypes: types, asCopy: false)
        picker.allowsMultipleSelection = many
        let answer = PickerAnswer(done)
        picker.delegate = answer
        PickerAnswer.waiting = answer  // a picker keeps its delegate weakly
        Platform.present(picker)
        #endif
    }
}

/// Where a file goes. macOS asks; iOS writes into the app's own folder (Files →
/// On My iPhone → DMC Native Reader) and then offers to send it on.
@MainActor
enum SavePanel {
    static func choose(name: String, type: UTType, _ done: (URL) -> Void) { choose(name: name, types: [type], done) }

    static func choose(name: String, types: [UTType], _ done: (URL) -> Void) {
        #if os(macOS)
        let panel = NSSavePanel()
        panel.nameFieldStringValue = name
        if !types.isEmpty { panel.allowedContentTypes = types }
        if panel.runModal() == .OK, let url = panel.url { done(url) }
        #else
        let url = Platform.freeName(name)
        done(url)
        // A video or a timed picture is written later; it waits in the folder.
        if FileManager.default.fileExists(atPath: url.path) { Platform.share(url) }
        #endif
    }
}

#if os(iOS)
extension Platform {
    static var documents: URL { FileManager.default.urls(for: .documentDirectory, in: .userDomainMask)[0] }

    /// `name` in the app's folder, with a number when it is taken.
    static func freeName(_ name: String) -> URL {
        let safe = name.replacingOccurrences(of: "/", with: "-").replacingOccurrences(of: ":", with: "-")
        let folder = documents.appendingPathComponent("Saved", isDirectory: true)
        try? FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
        let wanted = folder.appendingPathComponent(safe)
        var url = wanted
        var number = 2
        while FileManager.default.fileExists(atPath: url.path) {
            url = folder.appendingPathComponent("\(wanted.deletingPathExtension().lastPathComponent) \(number)")
                .appendingPathExtension(wanted.pathExtension)
            number += 1
        }
        return url
    }

    /// The app's folder moves when the app is updated: a path kept from before is read in its new place.
    static func current(_ path: String) -> String {
        guard !FileManager.default.fileExists(atPath: path), let at = path.range(of: "/Documents/") else { return path }
        let moved = documents.path + "/" + path[at.upperBound...]
        return FileManager.default.fileExists(atPath: moved) ? moved : path
    }

    static func share(_ url: URL) {
        let sheet = UIActivityViewController(activityItems: [url], applicationActivities: nil)
        present(sheet)
    }

    static func present(_ controller: UIViewController) {
        let scenes = UIApplication.shared.connectedScenes.compactMap { $0 as? UIWindowScene }
        guard var top = scenes.flatMap(\.windows).first(where: \.isKeyWindow)?.rootViewController else { return }
        while let next = top.presentedViewController, !next.isBeingDismissed { top = next }
        if let pop = controller.popoverPresentationController {  // iPad
            pop.sourceView = top.view
            pop.sourceRect = CGRect(x: top.view.bounds.midX, y: top.view.bounds.maxY - 60, width: 1, height: 1)
        }
        top.present(controller, animated: true)
    }

    /// Sound plays with the ring switch off too, beside other apps' sound.
    static func prepareSound() {
        try? AVAudioSession.sharedInstance().setCategory(.playback, options: .mixWithOthers)
    }
}

private final class PickerAnswer: NSObject, UIDocumentPickerDelegate {
    @MainActor static var waiting: PickerAnswer?
    private let done: ([URL]) -> Void
    init(_ done: @escaping ([URL]) -> Void) { self.done = done }

    func documentPicker(_ controller: UIDocumentPickerViewController, didPickDocumentsAt urls: [URL]) {
        // Kept open while the app runs: rooms and textures are read again later.
        urls.forEach { _ = $0.startAccessingSecurityScopedResource() }
        done(urls)
    }
}

/// Two fingers move the view, as on Android (SwiftUI's drag is one finger's).
/// The recogniser sits on the window and answers only for the view's place.
@MainActor
final class TwoFingerPan: NSObject, UIGestureRecognizerDelegate {
    static let shared = TwoFingerPan()
    static var active = false
    private weak var model: ViewerModel?
    private weak var window: UIWindow?
    private weak var area: UIView?

    static func watch(_ view: UIView, model: ViewerModel) {
        shared.model = model
        shared.area = view
        guard let window = view.window, shared.window !== window else { return }
        shared.window = window
        let pan = UIPanGestureRecognizer(target: shared, action: #selector(moved))
        pan.minimumNumberOfTouches = 2
        pan.maximumNumberOfTouches = 2
        pan.cancelsTouchesInView = false
        pan.delegate = shared
        window.addGestureRecognizer(pan)
    }

    @objc private func moved(_ pan: UIPanGestureRecognizer) {
        switch pan.state {
        case .began, .changed:
            Self.active = true
            let by = pan.translation(in: pan.view)
            pan.setTranslation(.zero, in: pan.view)
            if model?.flying == false { model?.panView(dx: Float(by.x), dy: Float(by.y)) }
        default:
            // The finger that stays must not turn the view by the way it came.
            DispatchQueue.main.asyncAfter(deadline: .now() + 0.15) { Self.active = false }
        }
    }

    func gestureRecognizerShouldBegin(_ pan: UIGestureRecognizer) -> Bool {
        guard let area, model?.has3D == true else { return false }
        return area.bounds.contains(pan.location(in: area))
    }

    func gestureRecognizer(_ gesture: UIGestureRecognizer, shouldRecognizeSimultaneouslyWith other: UIGestureRecognizer) -> Bool { true }
}

/// Flying by thumbs: the left stick moves, the right one looks (the keys of the other shells).
struct FlySticks: View {
    @ObservedObject var model: ViewerModel

    var body: some View {
        HStack {
            FlyStick(symbol: "arrow.up.and.down.and.arrow.left.and.right") { model.flyMove = $0 }
            Spacer()
            FlyStick(symbol: "eye") { model.flyLook = $0 }
        }
        .padding(18)
    }
}

private struct FlyStick: View {
    let symbol: String
    let moved: ((Float, Float)?) -> Void
    @State private var at = CGSize.zero
    private let reach: CGFloat = 55

    var body: some View {
        ZStack {
            Circle().fill(.white.opacity(0.12)).overlay(Circle().stroke(.white.opacity(0.35)))
            Image(systemName: symbol).foregroundStyle(.white)
                .frame(width: 48, height: 48)
                .background(.white.opacity(0.25), in: Circle())
                .offset(at)
        }
        .frame(width: reach * 2, height: reach * 2)
        .contentShape(Circle())
        .highPriorityGesture(DragGesture(minimumDistance: 0)
            .onChanged { value in
                let length = max(1, hypot(value.translation.width, value.translation.height))
                let k = min(1, reach / length)
                at = CGSize(width: value.translation.width * k, height: value.translation.height * k)
                // The core's sticks reach 120, as the keys do.
                moved((Float(at.width / reach) * 120, Float(at.height / reach) * 120))
            }
            .onEnded { _ in at = .zero; moved(nil) })
        .onDisappear { moved(nil) }
    }
}
#endif
