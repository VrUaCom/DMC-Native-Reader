// The bar of view tools under the picture. Which buttons a file has, their
// order and their names are the core's (dmc_tool_bar, spider/tool_bar.h), the
// same on Android, Linux and Windows; a right click opens what a long press
// opens there.
import CDMCReader
import SwiftUI
import UniformTypeIdentifiers

struct ToolItem: Identifiable {
    let id: Int
    let glyph: String
    let name: String
    let help: String
    let detail: String
    let on: Bool
}

extension ViewerModel {
    var tools: [ToolItem] {
        var facts = dmc_tool_facts()
        facts.uv_view = session?.state.contains(.uvMapView) ?? false
        facts.wireframe = switched(RenderFlag.wireframe)
        facts.bones = switched(RenderFlag.hierarchy)
        facts.shadows = shadowsShown
        facts.bounds = switched(RenderFlag.bounds)
        facts.normals = switched(RenderFlag.normals)
        facts.stage_collision = switched(RenderFlag.roomCollision)
        facts.sound_playing = soundOn
        facts.flying = flying
        facts.info_shown = isShown(.info)
        facts.camera_tools = true
        facts.recording = recording
        facts.hitboxes = hitboxView
        return ReaderSession.strings(dmc_tool_bar(session?.handle, &facts)).compactMap { line in
            let f = line.split(separator: "\t", omittingEmptySubsequences: false).map(String.init)
            guard f.count == 6, let id = Int(f[0]) else { return nil }
            return ToolItem(id: id, glyph: f[1], name: f[2], help: f[3], detail: f[4], on: f[5] == "1")
        }
    }

    func run(tool id: Int) {
        switch id {
        case Int(DMC_TOOL_OPEN): OpenPanel.choose { [weak self] in self?.open(url: $0) }
        case Int(DMC_TOOL_RESET): resetCamera()
        case Int(DMC_TOOL_EXPORT_PNG): askSave(suffix: ".png", types: [.png]) { exportPNG(to: $0) }
        case Int(DMC_TOOL_WIREFRAME), Int(DMC_TOOL_BONES), Int(DMC_TOOL_SHADOWS), Int(DMC_TOOL_BOUNDS),
             Int(DMC_TOOL_NORMALS), Int(DMC_TOOL_STAGE_COLLISION): pressSwitch(id)
        case Int(DMC_TOOL_HITBOXES): cycleHitboxes()
        case Int(DMC_TOOL_BODY_COLLISION): toggleBodyCollision()
        case Int(DMC_TOOL_SOUND): if soundOn { stopSound() } else if let first = sounds.first { playSound(first) }
        case Int(DMC_TOOL_FLY): toggleFly()
        case Int(DMC_TOOL_BREAK_ROOM): setRoomBroken(!roomBroken)
        case Int(DMC_TOOL_UV_MAPS): openUVMaps()
        case Int(DMC_TOOL_GAME_CAMERA): runCompanion(MenuRow(id: CompanionID.gameCamera, label: "", icon: ""))
        case Int(DMC_TOOL_INFO): toggle(.info)
        case Int(DMC_TOOL_CAMERA_MODE): setCameraMode(!cameraModeChoice)
        case Int(DMC_TOOL_PICTURE): takePhoto()
        case Int(DMC_TOOL_RAW_PICTURE): takePhoto(raw: true)
        case Int(DMC_TOOL_VIDEO):
            if recording { toggleRecording() } else { askSave(suffix: ".mov", types: [.quickTimeMovie]) { self.toggleRecording(to: $0) } }
        case Int(DMC_TOOL_FOCUS_NEAR): focusRing(-1)
        case Int(DMC_TOOL_FOCUS_FAR): focusRing(1)
        case Int(DMC_TOOL_FOCUS_LOCK): focusLock()
        case Int(DMC_TOOL_LEVEL): levelCamera()
        case Int(DMC_TOOL_LIGHTS): cameraStep(session.flatMap { dmc_lights_view($0.handle) })
        case Int(DMC_TOOL_FLAT): toggleFlat()
        case Int(DMC_TOOL_PLACES): cameraStep(session.flatMap { dmc_places_view($0.handle) })
        case Int(DMC_TOOL_LIGHT_BEFORE): cameraStep(session.flatMap { dmc_lights_step($0.handle, -1) })
        case Int(DMC_TOOL_LIGHT_NEXT): cameraStep(session.flatMap { dmc_lights_step($0.handle, 1) })
        case Int(DMC_TOOL_TILT_LEFT): cameraStep(dmc_tilt_camera(-1))
        case Int(DMC_TOOL_TILT_RIGHT): cameraStep(dmc_tilt_camera(1))
        case Int(DMC_TOOL_POLARIZER): cameraStep(dmc_turn_filter())
        case Int(DMC_TOOL_CAMERA_SETTINGS): settingsShown.toggle()
        default: break
        }
    }

    func showDetail(ofTool id: Int) {
        switch id {
        case Int(DMC_TOOL_WIREFRAME): showInspection(2, title: "Meshes")
        case Int(DMC_TOOL_BONES): showInspection(3, title: "Hierarchy")
        case Int(DMC_TOOL_LIGHTS): showInspection(4, title: "Lights")
        case Int(DMC_TOOL_UV_MAPS): showInspection(1, title: "UV")
        case Int(DMC_TOOL_HITBOXES), Int(DMC_TOOL_BODY_COLLISION): showCollisionReport(attack: true)
        case Int(DMC_TOOL_STAGE_COLLISION): showCollisionReport(attack: false)
        default: break
        }
    }
}

struct ToolBar: View {
    @ObservedObject var model: ViewerModel

    var body: some View {
        let tools = model.tools
        // One row when the view is wide enough, two when it is not: every
        // button stays visible.
        #if os(iOS)
        LazyVGrid(columns: [GridItem(.adaptive(minimum: 40), spacing: 6)], alignment: .leading, spacing: 6) { buttons(tools[...]) }
            .padding(.vertical, 6)
            .padding(.horizontal, 10)
            .background(Color.grey(0.12))
        #else
        ViewThatFits(in: .horizontal) {
            HStack(spacing: 6) { buttons(tools[...]) }
            VStack(alignment: .leading, spacing: 6) {
                HStack(spacing: 6) { buttons(tools.prefix((tools.count + 1) / 2)) }
                HStack(spacing: 6) { buttons(tools.dropFirst((tools.count + 1) / 2)) }
            }
        }
        .padding(.vertical, 6)
        .padding(.horizontal, 10)
        .frame(maxWidth: .infinity, alignment: .leading)
        .background(Color.grey(0.12))
        #endif
    }

    #if os(iOS)
    private static let side = CGSize(width: 40, height: 34)  // a thumb's
    #else
    private static let side = CGSize(width: 34, height: 28)
    #endif

    private func buttons(_ tools: ArraySlice<ToolItem>) -> some View {
        ForEach(Array(tools)) { tool in
            Button { model.run(tool: tool.id) } label: {
                picture(of: tool)
                    .foregroundStyle(Color.white)
                    .frame(width: Self.side.width, height: Self.side.height)
                    .background(tool.on ? Color.accentColor.opacity(0.75) : Color.grey(0.34),
                                in: RoundedRectangle(cornerRadius: 6))
                    .contentShape(RoundedRectangle(cornerRadius: 6))
            }
            .buttonStyle(.plain)
            .help(tool.detail.isEmpty ? tool.help : "\(tool.help) (hold or right click: \(tool.detail))")
            .accessibilityLabel(tool.name)
            .contextMenu {
                if tool.id == Int(DMC_TOOL_SOUND) {
                    ForEach(model.sounds) { row in Button(row.label) { model.playSound(row) } }
                } else if !tool.detail.isEmpty {
                    Button("\(tool.detail)…") { model.showDetail(ofTool: tool.id) }
                }
            }
        }
    }

    /// The system's symbol for a tool, else the core's glyph.
    @ViewBuilder private func picture(of tool: ToolItem) -> some View {
        if let symbol = Self.symbols[tool.id] {
            Image(systemName: tool.id == Int(DMC_TOOL_SOUND) && tool.on ? "stop.fill" : symbol)
        } else {
            Text(tool.glyph).font(.system(size: 12, weight: .bold))
        }
    }

    private static let symbols: [Int: String] = [
        Int(DMC_TOOL_OPEN): "folder", Int(DMC_TOOL_RESET): "arrow.counterclockwise", Int(DMC_TOOL_EXPORT_PNG): "square.and.arrow.down",
        Int(DMC_TOOL_SHADOWS): "circle.lefthalf.filled", Int(DMC_TOOL_HITBOXES): "scope",
        Int(DMC_TOOL_BODY_COLLISION): "shield.lefthalf.filled", Int(DMC_TOOL_STAGE_COLLISION): "square.grid.3x3",
        Int(DMC_TOOL_SOUND): "play.fill", Int(DMC_TOOL_FLY): "airplane", Int(DMC_TOOL_BREAK_ROOM): "hammer",
        Int(DMC_TOOL_GAME_CAMERA): "video", Int(DMC_TOOL_INFO): "info.circle",
        Int(DMC_TOOL_CAMERA_MODE): "camera.viewfinder", Int(DMC_TOOL_PICTURE): "camera", Int(DMC_TOOL_FOCUS_NEAR): "minus.magnifyingglass",
        Int(DMC_TOOL_FOCUS_FAR): "plus.magnifyingglass", Int(DMC_TOOL_FOCUS_LOCK): "lock",
        Int(DMC_TOOL_LIGHTS): "lightbulb", Int(DMC_TOOL_PLACES): "mappin.and.ellipse", Int(DMC_TOOL_FLAT): "map", Int(DMC_TOOL_LIGHT_BEFORE): "chevron.left", Int(DMC_TOOL_LIGHT_NEXT): "chevron.right",
        Int(DMC_TOOL_CAMERA_SETTINGS): "slider.horizontal.3",
    ]
}
