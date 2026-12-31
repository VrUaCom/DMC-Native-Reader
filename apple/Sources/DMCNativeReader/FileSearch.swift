// NBZ volumes, read in place, and the list of every file of the library. What
// a volume holds, the game's order between volumes and the search are the
// core's (dmc_volume_*, dmc_library_search).
import CDMCReader
import SwiftUI

struct VolumeError: LocalizedError {
    let text: String
    var errorDescription: String? { text }
}

/// The bytes of a game file; one inside a volume is brought to the cache first.
func gameData(_ url: URL) throws -> Data {
    if let why = takeString(dmc_volume_fetch(url.path)) { throw VolumeError(text: why) }
    return try Data(contentsOf: url, options: .mappedIfSafe)
}

extension ViewerModel {
    /// A volume opened by itself: its files join the library and are listed.
    func openVolume(_ url: URL) {
        let access = url.startAccessingSecurityScopedResource()
        defer { if access { url.stopAccessingSecurityScopedResource() } }
        if !openedVolumes.contains(url) { openedVolumes.append(url) }
        nearFolder = url.deletingLastPathComponent()
        searchWords = ""
        chosenFromList = nil
        buildLibrary()
        message = volumeLines.first { $0.hasPrefix(url.lastPathComponent + ":") }
        searchShown = true
    }

    var volumeLines: [String] {
        ReaderSession.strings(dmc_library_volumes(library?.handle)).map { $0.replacingOccurrences(of: "\t", with: ": ") }
    }

    /// A shortcut of one letter; none while words are typed.
    func letterKey(_ key: KeyEquivalent) -> KeyboardShortcut? {
        searchShown ? nil : KeyboardShortcut(key, modifiers: [])
    }
}

struct FileSearchPanel: View {
    @ObservedObject var model: ViewerModel
    @Environment(\.closePanel) private var dismiss
    @State private var found: [Line] = []
    @State private var total = 0

    struct Line: Identifiable {
        let id: Int
        let title: String
        let detail: String
        let url: URL
    }

    var body: some View {
        VStack(alignment: .leading, spacing: 10) {
            HStack {
                Text("Find a file").font(.headline)
                Spacer()
                Button("Close") { dismiss() }.keyboardShortcut(.cancelAction)
            }
            TextField("st001, em028, .ogg…", text: $model.searchWords)
                .textFieldStyle(.roundedBorder)
                .autocorrectionDisabled()
                #if os(iOS)
                .textInputAutocapitalization(.never)
                #endif
                .onChange(of: model.searchWords) { _ in search() }
            ForEach(model.volumeLines, id: \.self) { Text($0).font(.caption).foregroundStyle(.secondary) }
            Text(total == 0 ? "No file has these words" : found.count < total ? "The first \(found.count) of \(total): type to narrow" : "\(total) files")
                .font(.caption).foregroundStyle(.secondary)
            ScrollViewReader { place in
            List(found) { line in
                Button {
                    model.chosenFromList = line.url
                    model.open(url: line.url)
                } label: {
                    VStack(alignment: .leading, spacing: 2) {
                        Text(line.title).foregroundStyle(line.url == model.chosenFromList ? Color.orange : Color.primary)
                        Text(line.detail).font(.caption).foregroundStyle(.secondary)
                    }
                    .frame(maxWidth: .infinity, alignment: .leading)
                    .contentShape(Rectangle())
                }
                .buttonStyle(.plain)
            }
            .listStyle(.plain)
            // The file last opened is seen again.
            .onChange(of: found.first?.url) { _ in
                if let line = found.first(where: { $0.url == model.chosenFromList }) { place.scrollTo(line.id, anchor: .center) }
            }
            }
        }
        .padding()
        .frame(minWidth: 300, minHeight: 320)
        .onAppear {
            if model.library == nil { model.indexGameFolder() }
            search()
        }
    }

    private func search() {
        var count = 0
        let lines = ReaderSession.strings(dmc_library_search(model.library?.handle, model.searchWords, 300, &count))
        found = lines.enumerated().compactMap { index, line in
            let f = line.split(separator: "\t", maxSplits: 2, omittingEmptySubsequences: false).map(String.init)
            return f.count == 3 ? Line(id: index, title: f[0], detail: f[1], url: URL(fileURLWithPath: f[2])) : nil
        }
        total = count
    }
}
