// The game folder (Settings → Game folder), as on Android: chosen once, it is
// where the shell looks for the archives a file needs when they are not
// beside it: a stage's effect bank, configuration and sound bank, and the
// common effects (static_effect.pac). Its stNNN.pac rooms are offered as a
// list, so a base room is picked without a file dialog.
import AppKit
import Foundation

extension ViewerModel {
    private static let gameFolderKey = "game.folder"

    static func storedGameFolder() -> URL? {
        UserDefaults.standard.string(forKey: gameFolderKey).map { URL(fileURLWithPath: $0, isDirectory: true) }
    }

    func chooseGameFolder() {
        let panel = NSOpenPanel()
        panel.canChooseFiles = false
        panel.canChooseDirectories = true
        panel.allowsMultipleSelection = false
        panel.message = "The game's files (the folder with stNNN.pac, static_effect.pac, snd_rNNN.pac)"
        guard panel.runModal() == .OK, let url = panel.url else { return }
        setGameFolder(url)
    }

    func setGameFolder(_ url: URL?) {
        if let url {
            UserDefaults.standard.set(url.path, forKey: Self.gameFolderKey)
        } else {
            UserDefaults.standard.removeObject(forKey: Self.gameFolderKey)
        }
        gameFolder = url
        gameIndex = nil
        indexGameFolder()
        if url != nil, commonEffectsName == nil, let file = gameFile(named: "static_effect.pac") {
            loadCommonEffects(url: file)
        }
    }

    /// Every file of the game folder by lower-cased name (sub-folders too,
    /// a few levels down), and its rooms, read once per folder.
    func indexGameFolder() {
        guard let folder = gameFolder else {
            gameIndex = nil
            gameRooms = []
            return
        }
        var index: [String: URL] = [:]
        let keys: [URLResourceKey] = [.isDirectoryKey]
        if let walk = FileManager.default.enumerator(at: folder, includingPropertiesForKeys: keys,
                                                     options: [.skipsHiddenFiles, .skipsPackageDescendants]) {
            var seen = 0
            for case let file as URL in walk {
                if walk.level > 3 { walk.skipDescendants(); continue }
                seen += 1
                if seen > 40_000 { break }
                let name = file.lastPathComponent.lowercased()
                if index[name] == nil, (try? file.resourceValues(forKeys: [.isDirectoryKey]).isDirectory) != true {
                    index[name] = file
                }
            }
        }
        gameIndex = index
        // A room is stNNN.pac (its _effect, cfg and _objects archives are not).
        gameRooms = index.filter { name, _ in
            name.count == 9 && name.hasPrefix("st") && name.hasSuffix(".pac")
                && name.dropFirst(2).prefix(3).allSatisfy(\.isNumber)
        }
        .map(\.value)
        .sorted { $0.lastPathComponent.lowercased() < $1.lastPathComponent.lowercased() }
        if gameFolder != nil, index.isEmpty {
            message = "The game folder \(folder.path) has no files the Reader can read."
        }
    }

    /// A file of the game folder by name, any case; nil when there is none.
    func gameFile(named name: String) -> URL? {
        guard gameFolder != nil, !name.isEmpty else { return nil }
        if gameIndex == nil { indexGameFolder() }
        return gameIndex?[name.lowercased()]
    }

    /// The folder's name for the settings line.
    var gameFolderTitle: String? { gameFolder?.lastPathComponent }
}
