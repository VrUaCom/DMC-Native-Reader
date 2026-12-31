// The game folder (Settings → Game folder). The shell walks it and the folder
// of the opened file; what the files are, and which belong together, is the
// core's (dmc_library_*, spider/game_library.h), the same on every platform.
import CDMCReader
import Foundation

extension ViewerModel {
    private static let gameFolderKey = "game.folder"

    static func storedGameFolder() -> URL? {
        #if os(iOS)
        // A folder outside the app needs the system's own note of it; without
        // one the app's folder is the library (files put there with Files).
        var stale = false
        if let note = UserDefaults.standard.data(forKey: gameFolderKey + ".note"),
           let url = try? URL(resolvingBookmarkData: note, bookmarkDataIsStale: &stale), url.startAccessingSecurityScopedResource() {
            return url
        }
        return FileManager.default.urls(for: .documentDirectory, in: .userDomainMask).first
        #else
        return UserDefaults.standard.string(forKey: gameFolderKey).map { URL(fileURLWithPath: $0, isDirectory: true) }
        #endif
    }

    func chooseGameFolder() {
        OpenPanel.chooseFolder(message: "The game's files (the folder with stNNN.pac, static_effect.pac, snd_rNNN.pac)") { [weak self] in
            self?.setGameFolder($0)
        }
    }

    func setGameFolder(_ url: URL?) {
        if let url {
            UserDefaults.standard.set(url.path, forKey: Self.gameFolderKey)
            #if os(iOS)
            UserDefaults.standard.set(try? url.bookmarkData(), forKey: Self.gameFolderKey + ".note")
            #endif
        } else {
            UserDefaults.standard.removeObject(forKey: Self.gameFolderKey + ".note")
            UserDefaults.standard.removeObject(forKey: Self.gameFolderKey)
        }
        gameFolder = url
        indexGameFolder()
        if url != nil, commonEffectsName == nil, let file = gameFile(named: "static_effect.pac") {
            loadCommonEffects(url: file)
        }
    }

    /// Walks the game folder again and rebuilds the library.
    func indexGameFolder() {
        gameFiles = gameFolder.map { Self.files(in: $0, depth: Int(DMC_LIBRARY_MAX_DEPTH)) } ?? []
        if let folder = gameFolder, gameFiles.isEmpty, UserDefaults.standard.string(forKey: Self.gameFolderKey) != nil {
            message = "The game folder \(folder.path) has no files the Reader can read."
        }
        buildLibrary()
    }

    /// The files beside `url` join the library, before the game folder's.
    func lookBeside(_ url: URL) {
        // Beside a volume's file is where the volume is.
        let folder = takeString(dmc_volume_home(url.path)).map { URL(fileURLWithPath: $0, isDirectory: true) }
            ?? url.deletingLastPathComponent()
        guard library == nil || nearFolder != folder else { return }
        nearFolder = folder
        buildLibrary()
    }

    func buildLibrary() {
        let made = GameLibrary()
        let beside = nearFolder.map { Self.files(in: $0, depth: 0) } ?? []
        for file in openedVolumes + beside + gameFiles where !made.add(file) { break }
        library = made
        libraryGroups = made.groups()
    }

    private static func files(in folder: URL, depth: Int) -> [URL] {
        let entries = (try? FileManager.default.contentsOfDirectory(at: folder, includingPropertiesForKeys: [.isDirectoryKey],
                                                                    options: [.skipsHiddenFiles])) ?? []
        var files: [URL] = []
        var folders: [URL] = []
        for entry in entries {
            let isFolder = (try? entry.resourceValues(forKeys: [.isDirectoryKey]).isDirectory) == true
            if isFolder { folders.append(entry) } else { files.append(entry) }
        }
        if depth > 0 { for sub in folders { files += Self.files(in: sub, depth: depth - 1) } }
        return files
    }

    /// The stages of the library: the base room is picked from them.
    var gameRooms: [URL] {
        libraryGroups.first { $0.id == Int(DMC_LIBRARY_STAGES) }?.files.map(\.url) ?? []
    }

    /// A file by name, any case, the opened file's folder first; nil when there is none.
    func gameFile(named name: String) -> URL? {
        if library == nil { indexGameFolder() }
        return library?.find(name, near: nearFolder)
    }

    /// What comes with the archive `name`, found or not.
    func companions(of name: String) -> [GameLibrary.Companion] {
        if library == nil { indexGameFolder() }
        return library?.companions(of: name, near: nearFolder) ?? []
    }

    /// The folder's name for the settings line.
    var gameFolderTitle: String? { gameFolder?.lastPathComponent }
}

/// The core's library of the game's files (dmc_library_*); handles are paths.
final class GameLibrary {
    struct File: Identifiable, Hashable {
        let name: String
        let label: String
        let url: URL
        var id: URL { url }
    }

    struct Group: Identifiable {
        let id: Int
        let title: String
        let files: [File]
    }

    struct Companion {
        let role: String
        let file: String
        let label: String
        let start: Bool
        let url: URL?
    }

    let handle = dmc_library_new()

    /// Where files inside volumes are brought to: the system's cache folder, set once.
    private static let cache: Void = {
        guard let caches = FileManager.default.urls(for: .cachesDirectory, in: .userDomainMask).first else { return }
        dmc_volume_cache(caches.appendingPathComponent("DMC Native Reader/volumes", isDirectory: true).path)
    }()

    init() { _ = Self.cache }

    deinit { dmc_library_free(handle) }

    /// False when the library is full.
    func add(_ url: URL) -> Bool {
        dmc_library_add(handle, url.lastPathComponent, url.deletingLastPathComponent().path, url.path)
    }

    func find(_ name: String, near folder: URL?) -> URL? {
        takeString(dmc_library_find(handle, name, folder?.path ?? "")).map { URL(fileURLWithPath: $0) }
    }

    func groups() -> [Group] {
        (0..<Int(DMC_LIBRARY_GROUPS)).compactMap { index in
            let files = ReaderSession.strings(dmc_library_group(handle, Int32(index))).compactMap { line -> File? in
                let f = line.split(separator: "\t", maxSplits: 2, omittingEmptySubsequences: false).map(String.init)
                return f.count == 3 ? File(name: f[0], label: f[1], url: URL(fileURLWithPath: f[2])) : nil
            }
            guard !files.isEmpty else { return nil }
            return Group(id: index, title: takeString(dmc_library_group_title(Int32(index))) ?? "", files: files)
        }
    }

    func companions(of name: String, near folder: URL?) -> [Companion] {
        ReaderSession.strings(dmc_library_companions(handle, name, folder?.path ?? "")).compactMap { line in
            let f = line.split(separator: "\t", maxSplits: 4, omittingEmptySubsequences: false).map(String.init)
            guard f.count == 5 else { return nil }
            return Companion(role: f[0], file: f[1], label: f[2], start: f[3] == "1",
                             url: f[4].isEmpty ? nil : URL(fileURLWithPath: f[4]))
        }
    }
}
