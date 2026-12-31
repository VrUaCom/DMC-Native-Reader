// A phone as the camera of this view (spider/phone_camera.h). What is said,
// the code and the buttons are the core's; the shell shows them and draws the
// frames the phone's fingers ask for.
import CDMCReader
import SwiftUI

struct PhoneCameraPanel: View {
    @ObservedObject var model: ViewerModel
    @Environment(\.closePanel) private var dismiss
    @State private var message = ""
    @State private var buttons: [MenuRow] = []
    @State private var code: CGImage?
    @State private var drawnState: Int32 = -1

    var body: some View {
        ScrollView {
            VStack(alignment: .leading, spacing: 12) {
                Text("Phone as camera").font(.headline)
                Text(message).fixedSize(horizontal: false, vertical: true)
                if let code {
                    Image(decorative: code, scale: 1).interpolation(.none).resizable().scaledToFit()
                        .frame(maxWidth: 280)
                        .accessibilityLabel("The code to scan with the phone")
                }
                ForEach(buttons, id: \.id) { button in
                    Button(button.label) {
                        dmc_phone_press(Int32(button.id))
                        if button.id == Int(DMC_PHONE_HAND) { model.handHeld = true }
                        if button.id == Int(DMC_PHONE_FINGERS) { model.handHeld = false }
                        model.followPhone()
                        look(anew: true)
                    }
                }
                Button("Close") { dismiss() }.keyboardShortcut(.cancelAction)
            }
            .padding()
            .frame(maxWidth: .infinity, alignment: .topLeading)
        }
        .task {
            look(anew: true)
            while !Task.isCancelled {
                try? await Task.sleep(nanoseconds: 500_000_000)
                look(anew: false)
            }
        }
    }

    private func look(anew: Bool) {
        guard let menu = dmc_phone_menu() else { return }
        defer { dmc_menu_free(menu) }
        message = dmc_menu_message(menu).map { String(cString: $0) } ?? ""
        let state = dmc_phone_state()
        guard anew || state != drawnState else { return }
        drawnState = state
        buttons = (0..<dmc_menu_count(menu)).compactMap { index in
            dmc_menu_at(menu, index).map { MenuRow(id: Int($0.pointee.id), label: String(cString: $0.pointee.label), icon: "") }
        }
        code = nil
        guard let image = dmc_phone_code(4) else { return }
        defer { dmc_image_free(image) }
        let width = Int(image.pointee.width), height = Int(image.pointee.height)
        guard let rgba = image.pointee.rgba,
              let provider = CGDataProvider(data: Data(bytes: rgba, count: width * height * 4) as CFData) else { return }
        code = CGImage(width: width, height: height, bitsPerComponent: 8, bitsPerPixel: 32, bytesPerRow: width * 4,
                       space: CGColorSpaceCreateDeviceRGB(), bitmapInfo: CGBitmapInfo(rawValue: CGImageAlphaInfo.noneSkipLast.rawValue),
                       provider: provider, decode: nil, shouldInterpolate: false, intent: .defaultIntent)
    }
}

extension ViewerModel {
    /// From a code to the session's end: the phone's fingers, 60 times a second.
    func followPhone() {
        guard phoneTimer == nil else { return }
        phoneTimer = Timer.scheduledTimer(withTimeInterval: 1.0 / 60.0, repeats: true) { [weak self] _ in
            Task { @MainActor in self?.phoneStep() }
        }
    }

    private func phoneStep() {
        let state = Int(dmc_phone_state())
        let over = state == Int(DMC_PHONE_OFF) || state == Int(DMC_PHONE_ENDED)
        // The question comes up wherever the user is.
        if state == Int(DMC_PHONE_ASKING), !phoneShown { phoneShown = true }
        let through = dmc_phone_looks_through()
        if through != looksThrough {
            looksThrough = through
            if through {
                // At once in the hand; the window has said all it had to.
                phoneShown = false
                handHeld = true
                dmc_phone_press(Int32(DMC_PHONE_HAND))
            }
        }
        // Once more after the end: what the hand left behind is let go.
        syncPhone(over: over)
        if over {
            phoneTimer?.invalidate()
            phoneTimer = nil
        }
    }

    /// The file the other device shows: beside the open one, or in the game folder.
    func openShared(_ name: String) {
        guard let url = library?.find(name, near: nearFolder) else {
            message = "The other device shows \(name). Open it here, too, or choose the game folder."
            return
        }
        open(url: url)
    }

    /// The page on another device's code handed this one's Reader the link (iPhone, iPad).
    func joinScene(_ link: String) {
        phoneShown = true
        _ = dmc_phone_join(link, true)
        followPhone()
    }
}
