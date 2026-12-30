// What is open, as a copy in Blender (spider/blender.h). On a Mac the Reader
// starts Blender on it; an iPhone or iPad saves or shares the .glb.
import CDMCReader
import SwiftUI
import UniformTypeIdentifiers

struct BlenderCopy: Equatable {
    var message: String
    var state = ""
    var waiting = false
    let folder: URL
    let model: URL
}

extension ViewerModel {
    func openInBlender() {
        guard let session else { return }
        guard let handoff = dmc_blender_make(session.handle, session.title, motionFrame) else { return }
        defer { dmc_handoff_free(handoff) }
        requestFrame()
        let said = dmc_handoff_message(handoff).map { String(cString: $0) } ?? ""
        var name: UnsafePointer<CChar>?
        guard dmc_handoff_model(handoff, &name, nil, nil), let name else {
            message = said
            return
        }
        let file = String(cString: name)
        let base = FileManager.default.urls(for: .applicationSupportDirectory, in: .userDomainMask)[0]
        let folder = base.appendingPathComponent("DMC Native Reader/blender/\((file as NSString).deletingPathExtension)", isDirectory: true)
        if let why = takeString(dmc_handoff_write(handoff, folder.path)) {
            message = why
            return
        }
        blender = BlenderCopy(message: said, folder: folder, model: folder.appendingPathComponent(file))
        #if os(macOS)
        startBlender()
        #endif
    }

    #if os(macOS)
    func startBlender() {
        guard let copy = blender else { return }
        guard let program = takeString(dmc_blender_find(UserDefaults.standard.string(forKey: "blender") ?? "")) else {
            blender?.state = "Blender was not found on this Mac. Choose where it is, or save the copy and import it by hand."
            return
        }
        if let why = takeString(dmc_blender_open(program, copy.folder.path)) {
            blender?.state = why
            return
        }
        blender?.state = "Blender is starting…"
        blender?.waiting = true
        Task { @MainActor [weak self] in
            while let self, self.blender?.waiting == true, self.blender?.folder == copy.folder {
                if let said = takeString(dmc_blender_result(copy.folder.path)) {
                    self.blender?.state = said
                    self.blender?.waiting = false
                    return
                }
                try? await Task.sleep(nanoseconds: 500_000_000)
            }
        }
    }

    func chooseBlender() {
        OpenPanel.choose { [weak self] url in
            guard let program = takeString(dmc_blender_find(url.path)), program.hasPrefix(url.path) else {
                self?.message = "That is not Blender."
                return
            }
            UserDefaults.standard.set(url.path, forKey: "blender")
            self?.startBlender()
        }
    }
    #endif
}

struct BlenderPanel: View {
    @ObservedObject var model: ViewerModel
    let copy: BlenderCopy
    @Environment(\.closePanel) private var dismiss

    var body: some View {
        ScrollView {
            VStack(alignment: .leading, spacing: 12) {
                Text("Open in Blender").font(.headline)
                Text(copy.message).fixedSize(horizontal: false, vertical: true)
                if !copy.state.isEmpty {
                    HStack {
                        if copy.waiting { ProgressView().controlSize(.small) }
                        Text(copy.state).fixedSize(horizontal: false, vertical: true)
                    }
                }
                Text("A copy: the game's file is not touched, and what you change in Blender does not come back into it.")
                    .font(.caption).foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
                #if os(macOS)
                Button("Start Blender again") { model.startBlender() }
                Button("Choose Blender…") { model.chooseBlender() }
                #else
                Text("Blender runs on a computer: save this copy, move it there, then in Blender File → Import → glTF 2.0.")
                    .fixedSize(horizontal: false, vertical: true)
                #endif
                Button("Save the copy (.glb)…") { save() }
                Button("Close") { dismiss() }.keyboardShortcut(.cancelAction)
            }
            .padding()
            .frame(maxWidth: .infinity, alignment: .topLeading)
        }
    }

    private func save() {
        SavePanel.choose(name: copy.model.lastPathComponent, types: []) { url in
            do { try Data(contentsOf: copy.model).write(to: url, options: .atomic) } catch {
                Platform.alert("Could not save the file", error.localizedDescription)
            }
        }
    }
}
