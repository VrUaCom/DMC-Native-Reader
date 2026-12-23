// The base room's four archives as Android's Stage Ops rows (Settings → Base
// room): room, effect bank, configuration and sound bank, each named by the
// core with its state; a row picks its archive, its ✕ removes it. A part
// picked by hand is kept by the base room preset (RoomPresets.swift).
import CDMCReader
import Foundation

/// One of the four archives of the base room, as the core describes it.
struct RoomPart: Identifiable, Hashable {
    let id: Int
    let what: String      // "Room", "Effects", "Config", "Sounds"
    let detail: String    // "st003.pac · loaded", "snd_r003.pac · missing, tap to add"
    let icon: String
    let ready: Bool
    let warn: Bool
}

extension ViewerModel {
    static let partRoom = 31, partEffects = 7, partConfig = 18, partSounds = 32

    /// The four rows, refreshed after every change of the base room.
    func refreshRoomParts() {
        var facts = dmc_shell_facts()
        facts.root_scene = true
        facts.room_loaded = roomName != nil
        facts.room_shown = true
        facts.stage_sounds = true
        guard let menu = dmc_base_room_menu_facts(&facts) else { roomParts = []; return }
        defer { dmc_menu_free(menu) }
        roomParts = (0..<dmc_menu_count(menu)).compactMap { index in
            guard let item = dmc_menu_at(menu, index)?.pointee else { return nil }
            let lines = String(cString: item.label).split(separator: "\n", maxSplits: 1).map(String.init)
            return RoomPart(id: Int(item.id), what: lines.first ?? "", detail: lines.count > 1 ? lines[1] : "",
                            icon: String(cString: item.icon), ready: dmc_menu_ready(menu, item.id),
                            warn: dmc_menu_warn(menu, item.id))
        }
        roomSounds = Self.soundRows(slot: 0)
    }

    static func soundRows(slot: Int) -> [MenuRow] {
        guard let menu = dmc_room_sound_menu(Int32(slot)) else { return [] }
        defer { dmc_menu_free(menu) }
        return (0..<dmc_menu_count(menu)).compactMap { index in
            guard let item = dmc_menu_at(menu, index)?.pointee else { return nil }
            return MenuRow(id: Int(item.id), label: String(cString: item.label), icon: "")
        }
    }

    /// A row picked: its archive is chosen from disk.
    func chooseRoomPart(_ id: Int) {
        OpenPanel.choose { [weak self] url in
            guard let self else { return }
            switch id {
            case Self.partRoom: self.loadRoom(url: url)
            case Self.partEffects: self.loadBaseEffects(url: url)
            case Self.partConfig: self.loadBaseConfig(url: url)
            case Self.partSounds: _ = self.loadRoomSounds(url: url)
            default: break
            }
        }
    }

    /// A row's ✕: only that archive goes.
    func removeRoomPart(_ id: Int) {
        switch id {
        case Self.partRoom:
            ReaderCore.clearRoom()
            roomName = nil
            forgetRoom()
        case Self.partEffects:
            dmc_room_effects_clear(0)
            baseEffectsName = nil
            markPartRemoved("effects")
        case Self.partConfig:
            dmc_stage_config_clear(0)
            baseConfigName = nil
            markPartRemoved("config")
        case Self.partSounds:
            clearRoomSounds(remember: true)
        default: break
        }
        refreshAfterChange()
        refreshRoomParts()
        requestFrame()
    }

    func loadBaseEffects(url: URL, remember: Bool = true) {
        guard let data = try? Data(contentsOf: url, options: .mappedIfSafe) else {
            message = "Could not read \(url.lastPathComponent)."
            return
        }
        let text = data.withUnsafeBytes { raw in
            takeString(dmc_room_effects_load(url.lastPathComponent, raw.bindMemory(to: UInt8.self).baseAddress,
                                             raw.count, 0))
        } ?? ""
        message = text.isEmpty ? "\(url.lastPathComponent): no effects read." : "Effects: \(url.lastPathComponent) — \(text)"
        if !text.isEmpty {
            baseEffectsName = url.lastPathComponent
            if remember { rememberPart("effects", url) }
        }
        refreshAfterChange()
        refreshRoomParts()
    }

    func loadBaseConfig(url: URL, remember: Bool = true) {
        guard let data = try? Data(contentsOf: url, options: .mappedIfSafe) else {
            message = "Could not read \(url.lastPathComponent)."
            return
        }
        let outcome = ReaderCore.loadStageConfig(name: url.lastPathComponent, bytes: data, slot: 0)
        message = outcome.message.isEmpty ? "\(url.lastPathComponent) is not a stage configuration." : outcome.message
        if outcome.ok {
            baseConfigName = url.lastPathComponent
            if remember { rememberPart("config", url) }
        }
        refreshAfterChange()
        refreshRoomParts()
        requestFrame()
    }

    /// The stage's sound bank (snd_rNNN.pac) for the base room; true when it held sounds.
    @discardableResult
    func loadRoomSounds(url: URL, remember: Bool = true) -> Bool {
        guard let data = try? Data(contentsOf: url, options: .mappedIfSafe) else {
            message = "Could not read \(url.lastPathComponent)."
            return false
        }
        let detail = data.withUnsafeBytes { raw in
            takeString(dmc_room_sounds_load(url.lastPathComponent, raw.bindMemory(to: UInt8.self).baseAddress, raw.count, 0))
        }
        guard let detail else {
            message = "\(url.lastPathComponent) holds no sounds the Reader can play."
            return false
        }
        baseSoundsName = url.lastPathComponent
        if remember { rememberPart("sounds", url) }
        message = "Sounds: \(url.lastPathComponent) — \(detail)"
        refreshRoomParts()
        return true
    }

    func clearRoomSounds(remember: Bool) {
        dmc_room_sounds_clear(0)
        baseSoundsName = nil
        if remember { markPartRemoved("sounds") }
        refreshRoomParts()
    }
}
