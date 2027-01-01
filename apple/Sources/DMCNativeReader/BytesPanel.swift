// The bytes of the open file and what each of them is (dmc_bytes_page): a part
// opens the parts in it; the field looks for a place, bytes, a number or text.
import CDMCReader
import SwiftUI

struct BytesPanel: View {
    @ObservedObject var model: ViewerModel
    @Environment(\.closePanel) private var dismiss
    @State private var page: Page?
    @State private var wanted = ""
    @State private var said = ""

    struct Page {
        struct Line: Identifiable {
            let id: Int
            let title: String
            let detail: String
            let at: UInt64
            let part: Int32
        }
        let title: String, about: String, bytes: String
        let at: UInt64, back: UInt64, next: UInt64
        let part: Int32, up: Int32
        let lines: [Line]

        init?(_ words: [String]) {
            guard words.count >= 9 else { return nil }
            title = words[0]; about = words[1]; bytes = words[2]
            at = UInt64(words[4]) ?? 0; back = UInt64(words[5]) ?? 0; next = UInt64(words[6]) ?? 0
            part = Int32(words[7]) ?? 0; up = Int32(words[8]) ?? -1
            lines = stride(from: 9, to: words.count - 3, by: 4).map {
                Line(id: $0, title: words[$0], detail: words[$0 + 1], at: UInt64(words[$0 + 2]) ?? 0, part: Int32(words[$0 + 3]) ?? 0)
            }
        }
    }

    var body: some View {
        VStack(alignment: .leading, spacing: 8) {
            HStack {
                Text("Bytes and file map").font(.headline)
                Spacer()
                Button("Save…") { TextFile.save(takeString(dmc_file_map(model.session?.handle)) ?? "", name: "File map") }
                Button("Close") { dismiss() }.keyboardShortcut(.cancelAction)
            }
            TextField("Find: 0x1A0, 4D 4F 44, 1.5f, text", text: $wanted)
                .textFieldStyle(.roundedBorder)
                .autocorrectionDisabled()
                #if os(iOS)
                .textInputAutocapitalization(.never)
                #endif
                .onSubmit(find)
            if !said.isEmpty { Text(said).font(.caption).foregroundStyle(Color.orange) }
            if let page {
                Text(page.title).font(.subheadline.bold()).textSelection(.enabled)
                Text(page.about).font(.caption).foregroundStyle(.secondary).textSelection(.enabled)
                ScrollView(.horizontal, showsIndicators: false) {
                    Text(page.bytes).font(.system(size: 11, design: .monospaced)).textSelection(.enabled).fixedSize()
                }
                .frame(height: 16 * 14.5)
                HStack {
                    Button("Up") { show(0, -2 - page.up) }.disabled(page.up < 0)
                    Spacer()
                    Button("Bytes before") { show(page.back, page.part) }.disabled(page.back >= page.at)
                    Button("Bytes after") { show(page.next, page.part) }.disabled(page.next <= page.at)
                }
                List(page.lines) { line in
                    Button { show(line.at, line.part) } label: {
                        VStack(alignment: .leading, spacing: 2) {
                            Text(line.title)
                            Text(line.detail).font(.caption).foregroundStyle(.secondary)
                        }
                        .frame(maxWidth: .infinity, alignment: .leading)
                        .contentShape(Rectangle())
                    }
                    .buttonStyle(.plain)
                }
                .listStyle(.plain)
            } else {
                Text("The bytes of this file are not at hand.").foregroundStyle(.secondary)
                Spacer()
            }
        }
        .padding()
        .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .topLeading)
        .onAppear { show(0, 0) }
        .onChange(of: model.session.map(ObjectIdentifier.init)) { _ in said = ""; show(0, 0) }
    }

    private func show(_ at: UInt64, _ part: Int32, said text: String = "") {
        said = text
        page = Page(ReaderSession.strings(dmc_bytes_page(model.session?.handle, at, part, 16, 8)))
    }

    private func find() {
        let found = ReaderSession.strings(dmc_bytes_find(model.session?.handle, wanted, (page?.at ?? 0) + 1))
        guard found.count >= 2 else { return }
        if let at = UInt64(found[1]) { show(at, -1, said: found[0]) } else { said = found[0] }
    }
}
