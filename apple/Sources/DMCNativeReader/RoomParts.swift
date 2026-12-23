// The base room's four archives as Android's Stage Ops rows (Settings → Base
// room): room, effect bank, configuration and sound bank, each named by the
// core with its state; a row picks its archive, its ✕ removes it. A part
// picked by hand is kept by the base room in use (RoomPresets.swift).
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

    /// The core's part (DMC_ROOM_PART_*) a row stands for.
    private static func part(of row: Int) -> Int {
        [partEffects: 1, partConfig: 2, partSounds: 3][row] ?? 0
    }

    /// A row picked: its archive is chosen from disk.
    func chooseRoomPart(_ id: Int) {
        OpenPanel.choose { [weak self] url in self?.pickPart(Self.part(of: id), url: url) }
    }

    /// An archive picked by hand: the base room in use keeps it.
    func pickPart(_ part: Int, url: URL) {
        loadPart(part, url: url, keep: true)
        roomsChanged()
    }

    /// A row's ✕: only that archive goes, and stays away.
    func removeRoomPart(_ id: Int) { removePart(Self.part(of: id)) }

    /// Part -1: the room and all of its archives.
    func removePart(_ part: Int) {
        if part == 3 || part < 0 { stopSound() }
        dmc_base_rooms_remove(baseRooms.handle, Int32(part))
        roomsChanged()
    }
}
