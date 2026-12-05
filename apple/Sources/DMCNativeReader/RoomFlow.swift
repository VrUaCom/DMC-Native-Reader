// A full stage is four archives (stNNN.pac, stNNN_effect.pac, stNNNcfg.pac,
// snd_rNNN.pac: dmc3.exe's stage table 0x1405C4AA8). When a base room loads, the core says which of the previous
// stage's effect bank and configuration stay (dmc_after_new_room); the shell
// then looks beside the file for the stage's own (dmc_stage_archives), as
// Android looks in its game folder.
import CDMCReader
import Foundation

extension ViewerModel {
    /// After a base room loaded from `url`: drop the old stage's bank and
    /// configuration unless they belong to it, then load its own from beside it.
    func afterNewRoom(url: URL) {
        let room = url.lastPathComponent
        var change = dmc_after_new_room(room, baseEffectsName ?? "", baseConfigName ?? "")
        defer { dmc_room_change_free(&change) }
        if !change.keep_effects {
            dmc_room_effects_clear(0)
            baseEffectsName = nil
        }
        if !change.keep_config {
            dmc_stage_config_clear(0)
            baseConfigName = nil
        }
        // The sound bank stays when it is this stage's own (snd_rNNN.pac).
        let ownSounds = takeString(dmc_stage_sound_archive(room)) ?? ""
        let keepSounds = !ownSounds.isEmpty && baseSoundsName?.caseInsensitiveCompare(ownSounds) == .orderedSame
        if !keepSounds { clearRoomSounds(remember: false) }
        findStageArchives(near: url, stage: room, slot: 0, effects: !change.keep_effects, config: !change.keep_config,
                          sounds: !keepSounds)
    }

    /// The stage's effect bank, configuration and sound bank onto `slot`:
    /// from `url`'s folder, else from the game folder.
    func findStageArchives(near url: URL, stage: String, slot: Int, effects: Bool, config: Bool, sounds: Bool = false) {
        guard effects || config || sounds else { return }
        var effectsName: UnsafeMutablePointer<CChar>?
        var configName: UnsafeMutablePointer<CChar>?
        guard dmc_stage_archives(stage, &effectsName, &configName) else { return }
        let wantedEffects = takeString(effectsName) ?? ""
        let wantedConfig = takeString(configName) ?? ""
        let wantedSounds = sounds ? takeString(dmc_stage_sound_archive(stage)) ?? "" : ""
        let folder = url.deletingLastPathComponent()
        let files = (try? FileManager.default.contentsOfDirectory(atPath: folder.path)) ?? []
        func find(_ wanted: String) -> URL? {
            guard !wanted.isEmpty else { return nil }
            return files.first { $0.caseInsensitiveCompare(wanted) == .orderedSame }.map { folder.appendingPathComponent($0) }
                ?? gameFile(named: wanted)
        }
        var found: [String] = []
        if effects, let file = find(wantedEffects), let data = try? Data(contentsOf: file, options: .mappedIfSafe) {
            let detail = data.withUnsafeBytes { raw in
                takeString(dmc_room_effects_load(file.lastPathComponent, raw.bindMemory(to: UInt8.self).baseAddress,
                                                 raw.count, Int32(slot)))
            }
            if detail != nil {
                found.append(file.lastPathComponent)
                if slot == 0 { baseEffectsName = file.lastPathComponent }
            }
        }
        if config, let file = find(wantedConfig), let data = try? Data(contentsOf: file, options: .mappedIfSafe) {
            let outcome = ReaderCore.loadStageConfig(name: file.lastPathComponent, bytes: data, slot: slot)
            if !outcome.message.isEmpty { found.append(file.lastPathComponent) }
            if slot == 0 { baseConfigName = file.lastPathComponent }
        }
        if sounds, slot == 0, let file = find(wantedSounds), loadRoomSounds(url: file, remember: false) {
            found.append(file.lastPathComponent)
        }
        if found.isEmpty {
            let names = [wantedEffects, wantedConfig, wantedSounds].filter { !$0.isEmpty }.joined(separator: ", ")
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
        let files = (try? FileManager.default.contentsOfDirectory(atPath: folder.path)) ?? []
        if let name = files.first(where: { $0.caseInsensitiveCompare("static_effect.pac") == .orderedSame }) {
            loadCommonEffects(url: folder.appendingPathComponent(name))
        } else if commonEffectsName == nil, let file = gameFile(named: "static_effect.pac") {
            loadCommonEffects(url: file)
        }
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
