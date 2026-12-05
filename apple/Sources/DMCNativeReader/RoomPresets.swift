// Five base rooms to switch between, as on Android (Settings → Base room
// 1-5). Each keeps its room file and the spawn point picked in it, across
// launches; the room's effect bank and configuration are found again beside
// the room file when it loads (RoomFlow.swift).
import CDMCReader
import Foundation

extension ViewerModel {
    static let roomPresetCount = 5
    private static let presetKey = "room.preset"
    private static func pathKey(_ preset: Int) -> String { "room.\(preset).path" }
    private static func spawnKey(_ preset: Int) -> String { "room.\(preset).spawn" }
    private static func partKey(_ preset: Int, _ part: String) -> String { "room.\(preset).\(part)" }

    /// An archive picked by hand for the preset in use (effects, config,
    /// sounds); nil forgets it. Ones found beside the room are not kept.
    func rememberPart(_ part: String, _ url: URL?) {
        let key = Self.partKey(currentRoomPreset, part)
        if let url { UserDefaults.standard.set(url.path, forKey: key) } else { UserDefaults.standard.removeObject(forKey: key) }
    }

    /// A part removed with its ✕: it stays away, also when the room's own is beside it.
    func markPartRemoved(_ part: String) {
        UserDefaults.standard.set("", forKey: Self.partKey(currentRoomPreset, part))
    }

    private func keptPart(_ preset: Int, _ part: String) -> URL? {
        guard let path = UserDefaults.standard.string(forKey: Self.partKey(preset, part)), !path.isEmpty,
              FileManager.default.isReadableFile(atPath: path) else { return nil }
        return URL(fileURLWithPath: path)
    }

    private func partRemoved(_ preset: Int, _ part: String) -> Bool {
        UserDefaults.standard.string(forKey: Self.partKey(preset, part)) == ""
    }

    /// The base room in use, 1-5.
    var currentRoomPreset: Int {
        min(Self.roomPresetCount, max(1, UserDefaults.standard.integer(forKey: Self.presetKey)))
    }

    /// The room file a preset keeps, if any.
    func roomFile(of preset: Int) -> URL? {
        UserDefaults.standard.string(forKey: Self.pathKey(preset)).map { URL(fileURLWithPath: $0) }
    }

    /// What a preset's square shows under its number ("st001"; "" empty).
    func roomPresetLabel(_ preset: Int) -> String {
        guard let file = roomFile(of: preset) else { return "" }
        return takeString(dmc_preset_label(file.lastPathComponent)) ?? file.deletingPathExtension().lastPathComponent
    }

    /// At start: the base room in use comes back with its spawn point.
    func restoreRoomPreset() {
        roomPresetShown = currentRoomPreset
        if gameFolder != nil {
            indexGameFolder()
            if commonEffectsName == nil, let file = gameFile(named: "static_effect.pac") { loadCommonEffects(url: file) }
        }
        loadRoomPreset(announce: false)
    }

    /// Another base room: the room, its effects and configuration of the
    /// one before are dropped, the new one's are loaded.
    func switchRoomPreset(_ preset: Int) {
        guard preset != currentRoomPreset else { return }
        UserDefaults.standard.set(preset, forKey: Self.presetKey)
        roomPresetShown = preset
        loadRoomPreset(announce: true)
    }

    private func loadRoomPreset(announce: Bool) {
        ReaderCore.clearRoom()
        dmc_room_effects_clear(0)
        dmc_stage_config_clear(0)
        dmc_room_sounds_clear(0)
        baseEffectsName = nil
        baseConfigName = nil
        baseSoundsName = nil
        roomName = nil
        let preset = currentRoomPreset
        if let file = roomFile(of: preset) {
            if FileManager.default.isReadableFile(atPath: file.path) {
                loadRoom(url: file, remember: false)
                let spawn = UserDefaults.standard.object(forKey: Self.spawnKey(preset)) as? Int ?? -1
                if roomName != nil, spawn >= 0 { _ = dmc_place_at_spawn(Int32(spawn)) }
            } else {
                message = "Base room \(preset): \(file.lastPathComponent) is not there any more (\(file.deletingLastPathComponent().path))."
            }
        } else if announce {
            message = "Base room \(preset) is empty: choose a room for it."
        }
        // The archives picked by hand for this preset, over the ones found beside the room.
        if let file = keptPart(preset, "effects") { loadBaseEffects(url: file, remember: false) }
        if let file = keptPart(preset, "config") { loadBaseConfig(url: file, remember: false) }
        if let file = keptPart(preset, "sounds") { loadRoomSounds(url: file, remember: false) }
        // The ones removed with their ✕ stay removed.
        if partRemoved(preset, "effects") { dmc_room_effects_clear(0); baseEffectsName = nil }
        if partRemoved(preset, "config") { dmc_stage_config_clear(0); baseConfigName = nil }
        if partRemoved(preset, "sounds") { dmc_room_sounds_clear(0); baseSoundsName = nil }
        refreshRoomParts()
        refreshAfterChange()
        requestFrame()
    }

    /// The room just loaded is kept by the preset in use; its spawn starts over.
    func rememberRoom(_ url: URL) {
        let preset = currentRoomPreset
        UserDefaults.standard.set(url.path, forKey: Self.pathKey(preset))
        UserDefaults.standard.removeObject(forKey: Self.spawnKey(preset))
        for part in ["effects", "config", "sounds"] { UserDefaults.standard.removeObject(forKey: Self.partKey(preset, part)) }
        roomPresetShown = preset
    }

    /// The preset in use forgets its room.
    func forgetRoom() {
        let preset = currentRoomPreset
        UserDefaults.standard.removeObject(forKey: Self.pathKey(preset))
        UserDefaults.standard.removeObject(forKey: Self.spawnKey(preset))
        roomPresetShown = preset
    }

    func rememberSpawn(_ index: Int) {
        UserDefaults.standard.set(index, forKey: Self.spawnKey(currentRoomPreset))
    }
}
