// Five base rooms to switch between, as on every platform (Settings → Base
// room 1-5). What each keeps, what is loaded with a room and what stays or
// goes with it is the core's (dmc_base_rooms_*, spider/base_rooms.h); the
// shell reads the files it is asked for and stores one text.
import AppKit
import CDMCReader
import Foundation

/// The core's base rooms; handles are paths.
final class BaseRooms {
    let handle: OpaquePointer?
    private static let key = "base.rooms"

    init() { handle = dmc_base_rooms_new(UserDefaults.standard.string(forKey: Self.key) ?? Self.oldKeys()) }
    deinit { dmc_base_rooms_free(handle) }

    func store() { UserDefaults.standard.set(takeString(dmc_base_rooms_text(handle)) ?? "", forKey: Self.key) }

    /// What versions before kept in keys of their own, as the core's text.
    private static func oldKeys() -> String {
        let old = UserDefaults.standard
        var text = "chosen\t\(max(1, old.integer(forKey: "room.preset")))\n"
        for number in 1...Int(DMC_BASE_ROOMS) {
            for (key, part) in [("path", "room"), ("effects", "effects"), ("config", "config"), ("sounds", "sounds")] {
                guard let path = old.string(forKey: "room.\(number).\(key)") else { continue }
                text += "\(number)\t\(part)\t\(path.replacingOccurrences(of: "%", with: "%25"))\n"
            }
            if let spawn = old.object(forKey: "room.\(number).spawn") as? Int { text += "\(number)\tspawn\t\(spawn)\n" }
        }
        return text
    }
}

extension ViewerModel {
    /// Everything the app keeps (settings, base rooms, the game folder), as on
    /// the first run; it closes, and the user's files stay as they are.
    func resetSavedData() {
        let ask = NSAlert()
        ask.messageText = "Reset saved data?"
        ask.informativeText = "Base rooms 1-5, every setting and the game folder go back to a first run. The app closes; your game files are not touched."
        ask.addButton(withTitle: "Reset")
        ask.addButton(withTitle: "Cancel")
        guard ask.runModal() == .alertFirstButtonReturn, let name = Bundle.main.bundleIdentifier else { return }
        UserDefaults.standard.removePersistentDomain(forName: name)
        UserDefaults.standard.synchronize()
        NSApp.terminate(nil)
    }

    static let roomPresetCount = Int(DMC_BASE_ROOMS)

    /// The base room in use, 1-5.
    var currentRoomPreset: Int { Int(dmc_base_rooms_chosen(baseRooms.handle)) }

    /// The room file a preset keeps, if any.
    func roomFile(of preset: Int) -> URL? {
        guard let path = takeString(dmc_base_rooms_room(baseRooms.handle, Int32(preset))), !path.isEmpty else { return nil }
        return URL(fileURLWithPath: path)
    }

    /// What a preset's square shows under its number ("st001"; "" empty).
    func roomPresetLabel(_ preset: Int) -> String {
        guard let file = roomFile(of: preset) else { return "" }
        return takeString(dmc_preset_label(file.lastPathComponent)) ?? file.deletingPathExtension().lastPathComponent
    }

    /// At start: the base room in use comes back with its spawn point.
    func restoreRoomPreset() {
        if gameFolder != nil {
            indexGameFolder()
            if commonEffectsName == nil, let file = gameFile(named: "static_effect.pac") { loadCommonEffects(url: file) }
        }
        loadRoomPreset(announce: false)
    }

    /// Another base room: what the one before drew goes, the new one's is loaded.
    func switchRoomPreset(_ preset: Int) {
        guard dmc_base_rooms_choose(baseRooms.handle, Int32(preset)) else { return }
        loadRoomPreset(announce: true)
    }

    private func loadRoomPreset(announce: Bool) {
        let steps = roomSteps(dmc_base_rooms_start(baseRooms.handle))
        if steps.isEmpty, announce { message = "Base room \(currentRoomPreset) is empty: choose a room for it." }
        for step in steps {
            guard let url = step.url else { continue }
            if FileManager.default.isReadableFile(atPath: url.path) {
                loadPart(step.part, url: url, keep: false)
            } else {
                message = "Base room \(currentRoomPreset): \(url.lastPathComponent) is not there any more (\(url.deletingLastPathComponent().path))."
            }
        }
        dmc_base_rooms_stand(baseRooms.handle)
        roomsChanged()
    }

    /// The model stands on spawn point `index` whenever this base room is loaded; -1: the room's own spot.
    func rememberSpawn(_ index: Int) {
        dmc_base_rooms_set_spawn(baseRooms.handle, Int32(index))
        baseRooms.store()
    }
}
