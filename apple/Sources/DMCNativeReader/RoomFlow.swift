// Loading the base room's archives as the core asks for them (dmc_base_rooms_load),
// an opened stage's own archives, and the game's common effect bank.
import CDMCReader
import Foundation

extension ViewerModel {
    struct RoomStep {
        let part: Int
        let file: String
        let url: URL?
    }

    func roomSteps(_ list: OpaquePointer?) -> [RoomStep] {
        ReaderSession.strings(list).compactMap { line in
            let f = line.split(separator: "\t", maxSplits: 2, omittingEmptySubsequences: false).map(String.init)
            guard f.count == 3, let part = Int(f[0]) else { return nil }
            return RoomStep(part: part, file: f[1], url: f[2].isEmpty ? nil : URL(fileURLWithPath: f[2]))
        }
    }

    /// One archive of the base room (DMC_ROOM_PART_*) and what comes with it.
    /// `keep`: the user picked it.
    @discardableResult
    func loadPart(_ part: Int, url: URL, keep: Bool) -> Bool {
        let access = url.startAccessingSecurityScopedResource()
        defer { if access { url.stopAccessingSecurityScopedResource() } }
        guard let data = try? Data(contentsOf: url, options: .mappedIfSafe) else {
            message = "Could not read \(url.lastPathComponent)."
            return false
        }
        if part == 0 { lookBeside(url) }
        var text: UnsafeMutablePointer<CChar>?
        let list = data.withUnsafeBytes { raw in
            dmc_base_rooms_load(baseRooms.handle, library?.handle, Int32(part), url.lastPathComponent, url.path,
                                url.deletingLastPathComponent().path, raw.bindMemory(to: UInt8.self).baseAddress, raw.count,
                                keep, &text)
        }
        var said = takeString(text) ?? ""
        guard list != nil else { message = said; return false }
        var found: [String] = [], missing: [String] = []
        for step in roomSteps(list) {
            if let file = step.url, loadPart(step.part, url: file, keep: false) { found.append(step.file) } else { missing.append(step.file) }
        }
        if !found.isEmpty { said += "\nLoaded with it: " + found.joined(separator: ", ") }
        if !missing.isEmpty {
            said += "\nNot beside it" + (gameFolder == nil ? " (Settings → Game folder finds them anywhere): " : " nor in the game folder: ")
                + missing.joined(separator: ", ")
        }
        message = said
        return true
    }

    /// Stores what the base rooms keep now and shows it.
    func roomsChanged() {
        baseRooms.store()
        roomPresetShown = currentRoomPreset
        let name = takeString(dmc_base_room_loaded(0)) ?? ""
        roomName = name.isEmpty ? nil : name
        refreshAfterChange()
        refreshRoomParts()
        requestFrame()
    }

    /// The stage's effect bank, configuration and sound bank onto `slot`:
    /// from `url`'s folder, else from the game folder.
    func findStageArchives(near url: URL, stage: String, slot: Int, effects: Bool, config: Bool, sounds: Bool = false) {
        guard effects || config || sounds else { return }
        lookBeside(url)
        let with = companions(of: stage)
        func entry(_ role: String) -> GameLibrary.Companion? { with.first { $0.role == role } }
        guard entry("effects") != nil else { return }
        var found: [String] = []
        if effects, let file = entry("effects")?.url, let data = try? Data(contentsOf: file, options: .mappedIfSafe) {
            let detail = data.withUnsafeBytes { raw in
                takeString(dmc_room_effects_load(file.lastPathComponent, raw.bindMemory(to: UInt8.self).baseAddress,
                                                 raw.count, Int32(slot)))
            }
            if detail != nil {
                found.append(file.lastPathComponent)
            }
        }
        if config, let file = entry("config")?.url, let data = try? Data(contentsOf: file, options: .mappedIfSafe) {
            let outcome = ReaderCore.loadStageConfig(name: file.lastPathComponent, bytes: data, slot: slot)
            if !outcome.message.isEmpty { found.append(file.lastPathComponent) }
        }
        if sounds, let file = entry("sounds")?.url, let data = try? Data(contentsOf: file, options: .mappedIfSafe) {
            let detail = data.withUnsafeBytes { raw in
                takeString(dmc_room_sounds_load(file.lastPathComponent, raw.bindMemory(to: UInt8.self).baseAddress,
                                                raw.count, Int32(slot)))
            }
            if detail != nil { found.append(file.lastPathComponent) }
        }
        if found.isEmpty {
            let names = with.filter { ($0.role == "effects" && effects) || ($0.role == "config" && config)
                                      || ($0.role == "sounds" && sounds) }.map(\.file).joined(separator: ", ")
            if !names.isEmpty {
                message = (message.map { $0 + "\n" } ?? "") + "Not beside it"
                    + (gameFolder == nil ? " (Settings → Game folder finds them anywhere): " : " nor in the game folder: ") + names
            }
        } else {
            message = (message.map { $0 + "\n" } ?? "") + "Loaded with it: " + found.joined(separator: ", ")
        }
        refreshAfterChange()
    }

    /// The game's common effect bank (static_effect.pac) from the folder of
    /// the file opened, once per folder: hits, sparks and auras the
    /// characters fire join each file's effect menu.
    func findCommonEffects(near url: URL) {
        let folder = url.deletingLastPathComponent()
        guard commonEffectsFolder != folder else { return }
        lookBeside(url)
        guard let file = gameFile(named: "static_effect.pac"),
              commonEffectsName == nil || file.deletingLastPathComponent() == folder else { return }
        loadCommonEffects(url: file)
    }

    /// Another enemy's archive this one takes effects from, when it is at hand.
    func findLenderEffects(name: String) {
        guard let file = companions(of: name).first(where: { $0.role == "lender" })?.url,
              let data = try? Data(contentsOf: file, options: .mappedIfSafe) else { return }
        let detail = data.withUnsafeBytes { raw in
            takeString(dmc_lender_effects_load(file.lastPathComponent, raw.bindMemory(to: UInt8.self).baseAddress, raw.count))
        }
        if detail != nil { refreshAfterChange() }
    }

    func loadCommonEffects(url: URL) {
        guard let data = try? Data(contentsOf: url, options: .mappedIfSafe) else { return }
        let detail = data.withUnsafeBytes { raw in
            takeString(dmc_common_effects_load(url.lastPathComponent, raw.bindMemory(to: UInt8.self).baseAddress, raw.count))
        }
        if detail != nil {
            commonEffectsFolder = url.deletingLastPathComponent()
            commonEffectsName = url.lastPathComponent
            refreshAfterChange()
        } else {
            message = "\(url.lastPathComponent) is not an effect bank."
        }
    }

    func clearCommonEffects() {
        dmc_common_effects_clear()
        commonEffectsName = nil
        commonEffectsFolder = nil
        refreshAfterChange()
    }
}
