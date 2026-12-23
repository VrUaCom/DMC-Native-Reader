// The settings beside the view, as on Android: every row the core lists
// (graphics, lines and overlays, animation, base room) with its hint under
// it, the shell's own pieces (benchmark, the base room's file), and the
// photo camera's settings. The core writes the rows and says what the stored
// values mean; the shell only draws and stores them.

import AppKit
import SwiftUI

struct SettingsPanel: View {
    @ObservedObject var model: ViewerModel
    @Environment(\.closePanel) private var close
    @State private var tab = 0

    var body: some View {
        VStack(spacing: 0) {
            HStack {
                Text("Settings").font(.headline)
                Spacer()
                Button { close() } label: { Image(systemName: "xmark") }
                    .buttonStyle(.borderless)
                    .keyboardShortcut(.cancelAction)
                    .help("Close the settings")
            }
            .padding(.horizontal, 12)
            .padding(.vertical, 8)
            Picker("", selection: $tab) {
                Text("View").tag(0)
                Text("Camera").tag(1)
            }
            .pickerStyle(.segmented)
            .labelsHidden()
            .padding(.horizontal, 12)
            .padding(.bottom, 6)
            Divider()
            ScrollView {
                VStack(alignment: .leading, spacing: 14) {
                    if tab == 0 { viewRows } else { cameraRows }
                }
                .padding(12)
                .frame(maxWidth: .infinity, alignment: .leading)
            }
        }
        .frame(minWidth: 300, maxWidth: .infinity, maxHeight: .infinity, alignment: .top)
    }

    // MARK: View

    private var sections: [String] {
        var seen: [String] = []
        for row in model.settingRows where !seen.contains(row.section) { seen.append(row.section) }
        if !seen.contains("Base room") { seen.append("Base room") }
        return seen
    }

    @ViewBuilder private var viewRows: some View {
        ForEach(sections, id: \.self) { section in
            VStack(alignment: .leading, spacing: 10) {
                Text(section).font(.subheadline.weight(.semibold)).foregroundStyle(.secondary)
                ForEach(model.settingRows.filter { $0.section == section }) { row in
                    if row.isSlot {
                        slot(row)
                    } else if !row.roomOnly || model.roomName != nil {
                        settingRow(row)
                    }
                }
                if section == "Base room" { baseRoom }
            }
            Divider()
        }
    }

    private func settingRow(_ row: SettingRow) -> some View {
        VStack(alignment: .leading, spacing: 4) {
            Text(row.label)
                .fixedSize(horizontal: false, vertical: true)
            Picker("", selection: Binding(
                get: { closest(row) },
                set: { model.set(row, to: row.values[$0]) })) {
                ForEach(Array(row.choices.enumerated()), id: \.offset) { Text($0.element).tag($0.offset) }
            }
            .labelsHidden()
            .frame(maxWidth: .infinity, alignment: .leading)
            if !row.hint.isEmpty {
                Text(row.hint)
                    .font(.caption)
                    .foregroundStyle(.secondary)
                    .fixedSize(horizontal: false, vertical: true)
                    .frame(maxWidth: .infinity, alignment: .leading)
                    .textSelection(.enabled)
            }
        }
    }

    @ViewBuilder private func slot(_ row: SettingRow) -> some View {
        switch row.key {
        case "slot.benchmark":
            VStack(alignment: .leading, spacing: 4) {
                Button("Run the benchmark (10 s)") { model.runBenchmark() }
                    .disabled(model.session == nil || model.isPicture)
                Text("Draws the open file for ten seconds with these settings and reports the frame times.")
                    .font(.caption).foregroundStyle(.secondary)
            }
        case "slot.collisionKinds":
            Text("Which collision kinds are drawn: toolbar → Collision.")
                .font(.caption).foregroundStyle(.secondary)
        default:
            EmptyView()
        }
    }

    @ViewBuilder private var baseRoom: some View {
        VStack(alignment: .leading, spacing: 6) {
            RoomPresetSquares(model: model)
            Text(model.roomName.map { "Base room \(model.roomPresetShown): \($0)" }
                 ?? "Base room \(model.roomPresetShown) is empty: the model stands on a plain floor. "
                    + "Pick its room (stNNN.pac); its effects, config and sounds beside it load with it.")
                .font(.caption)
                .foregroundStyle(.secondary)
                .fixedSize(horizontal: false, vertical: true)
            if !model.gameRooms.isEmpty {
                Menu("Room from the game folder (\(model.gameRooms.count))") {
                    ForEach(model.gameRooms, id: \.self) { room in
                        Button(room.deletingPathExtension().lastPathComponent) { model.loadRoom(url: room) }
                    }
                }
                .fixedSize()
            }
            ForEach(model.roomParts) { part in roomPartRow(part) }
            HStack(spacing: 6) {
                Button("Next spot") { model.nextSpot() }
                    .disabled(model.roomName == nil)
                Button("Remove all") { model.clearRoom() }
                    .disabled(model.roomParts.allSatisfy { !$0.ready && !$0.warn })
            }
            roomSoundList
            gameFolderRow
            let spawns = model.roomName == nil ? [] : model.spawnPoints
            if !spawns.isEmpty {
                Menu("Spawn point") {
                    ForEach(Array(spawns.enumerated()), id: \.offset) { i, title in Button(title) { model.standOnSpawn(i) } }
                }
                .fixedSize()
            }
        }
    }

    /// One of the base room's archives: what it is, the file (or the one to
    /// add), a click picks it, ✕ removes it.
    private func roomPartRow(_ part: RoomPart) -> some View {
        HStack(spacing: 8) {
            Button { model.chooseRoomPart(part.id) } label: {
                HStack(spacing: 8) {
                    Text(part.icon).font(.system(size: 16))
                    VStack(alignment: .leading, spacing: 1) {
                        Text(part.what).font(.callout.weight(.semibold))
                        Text(part.detail)
                            .font(.caption)
                            .foregroundStyle(part.warn ? Color.orange : part.ready ? Color.green : Color.secondary)
                            .fixedSize(horizontal: false, vertical: true)
                    }
                    Spacer(minLength: 0)
                }
                .padding(6)
                .frame(maxWidth: .infinity, alignment: .leading)
                .background(Color.primary.opacity(0.06), in: RoundedRectangle(cornerRadius: 6))
                .contentShape(RoundedRectangle(cornerRadius: 6))
            }
            .buttonStyle(.plain)
            .help("Choose the \(part.what.lowercased()) archive")
            if part.ready || part.warn {
                Button { model.removeRoomPart(part.id) } label: { Image(systemName: "xmark") }
                    .buttonStyle(.borderless)
                    .help("Remove the \(part.what.lowercased()) archive")
            }
        }
    }

    /// The game folder: where a room's archives and the common effects are
    /// found when they are not beside the file (Android's Settings → Game folder).
    private var gameFolderRow: some View {
        VStack(alignment: .leading, spacing: 4) {
            Text("Game folder").font(.callout.weight(.semibold))
            Text(model.gameFolder.map { "\($0.path)\n\(model.gameRooms.count) rooms; a room's effects, config and sounds and static_effect.pac are found here." }
                 ?? "Not set. Chosen once, it is where a room's effects, config and sounds and static_effect.pac are found, and its rooms are listed above.")
                .font(.caption)
                .foregroundStyle(.secondary)
                .fixedSize(horizontal: false, vertical: true)
                .textSelection(.enabled)
            HStack(spacing: 6) {
                Button(model.gameFolder == nil ? "Choose game folder…" : "Change…") { model.chooseGameFolder() }
                if model.gameFolder != nil { Button("Forget") { model.setGameFolder(nil) } }
            }
            Button("Reset saved data…") { model.resetSavedData() }
        }
        .padding(.top, 4)
    }

    /// The base room's sounds (its snd_rNNN.pac), each with a play button.
    @ViewBuilder private var roomSoundList: some View {
        if !model.roomSounds.isEmpty {
            DisclosureGroup("Room sounds (\(model.roomSounds.count))") {
                VStack(alignment: .leading, spacing: 2) {
                    ForEach(model.roomSounds) { row in
                        Button { model.playRoomSound(row) } label: {
                            Label(row.label, systemImage: "play.fill")
                                .font(.caption)
                                .frame(maxWidth: .infinity, alignment: .leading)
                        }
                        .buttonStyle(.borderless)
                    }
                    Button("Stop") { model.stopSound() }.font(.caption)
                }
            }
            .font(.callout)
        }
    }

    /// The choice whose stored value is the current one (the core's dmc_settings_selected rule).
    private func closest(_ row: SettingRow) -> Int {
        let value = model.value(of: row)
        return row.values.indices.min { abs(row.values[$0] - value) < abs(row.values[$1] - value) } ?? 0
    }

    // MARK: Camera

    private var cameraSections: [String] {
        var seen: [String] = []
        for row in model.cameraRows where !seen.contains(row.section) { seen.append(row.section) }
        return seen
    }

    @ViewBuilder private var cameraRows: some View {
        ForEach(cameraSections, id: \.self) { section in
            VStack(alignment: .leading, spacing: 10) {
                Text(section).font(.subheadline.weight(.semibold)).foregroundStyle(.secondary)
                ForEach(model.cameraRows.filter { $0.section == section }) { row in
                    VStack(alignment: .leading, spacing: 4) {
                        Text(row.label)
                            .fixedSize(horizontal: false, vertical: true)
                        Picker("", selection: Binding(
                            get: { choice(of: row) },
                            set: { model.setCamera(row, option: $0) })) {
                            ForEach(Array(row.options.enumerated()), id: \.offset) { Text($0.element).tag($0.offset) }
                        }
                        .labelsHidden()
                        .frame(maxWidth: .infinity, alignment: .leading)
                        if !row.hint.isEmpty {
                            Text(row.hint)
                                .font(.caption)
                                .foregroundStyle(.secondary)
                                .fixedSize(horizontal: false, vertical: true)
                                .frame(maxWidth: .infinity, alignment: .leading)
                        }
                    }
                }
            }
            Divider()
        }
    }

    private func choice(of row: CameraSettingRow) -> Int {
        guard let index = model.cameraRows.firstIndex(of: row), index < model.cameraChoices.count else { return row.start }
        return model.cameraChoices[index]
    }
}

/// The five base rooms as numbered squares, the room's stage under each
/// (Android's Settings → Base room 1-5); the lit one is in use.
struct RoomPresetSquares: View {
    @ObservedObject var model: ViewerModel

    var body: some View {
        HStack(spacing: 6) {
            ForEach(1...ViewerModel.roomPresetCount, id: \.self) { preset in
                let label = model.roomPresetLabel(preset)
                Button { model.switchRoomPreset(preset) } label: {
                    VStack(spacing: 1) {
                        Text("\(preset)").font(.system(size: 13, weight: .bold))
                        Text(label.isEmpty ? "—" : label).font(.system(size: 9, design: .monospaced))
                            .lineLimit(1)
                    }
                    .foregroundStyle(Color.white.opacity(label.isEmpty ? 0.6 : 1))
                    .frame(width: 46, height: 38)
                    .background(model.roomPresetShown == preset ? Color.accentColor.opacity(0.8)
                                                                : Color(nsColor: NSColor(calibratedWhite: 0.34, alpha: 1)),
                                in: RoundedRectangle(cornerRadius: 6))
                    .contentShape(RoundedRectangle(cornerRadius: 6))
                }
                .buttonStyle(.plain)
                .help(label.isEmpty ? "Base room \(preset): empty" : "Base room \(preset): \(model.roomFile(of: preset)?.path ?? label)")
            }
        }
    }
}
