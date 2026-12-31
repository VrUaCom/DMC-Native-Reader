// DMC Native Reader for macOS and iOS: one window, the file's picture or 3D
// view, Info and file health; files open from ⌘O, by drag and drop, or from
// Finder; on iOS from the folder button, Files and the share sheet.
import CDMCReader
import SwiftUI
import UniformTypeIdentifiers
#if os(macOS)
import AppKit

@main
struct DMCNativeReaderApp: App {
    @NSApplicationDelegateAdaptor(AppDelegate.self) private var appDelegate
    @StateObject private var model = ViewerModel()

    var body: some Scene {
        WindowGroup {
            ContentView(model: model)
                .onAppear {
                    appDelegate.model = model
                    model.restoreRoomPreset()
                    if model.crashReport == nil, let report = appDelegate.lastCrash {
                        model.crashReport = report
                        appDelegate.lastCrash = nil
                    }
                }
                .onOpenURL { model.open(url: $0) }
                // One window: a file opened from Finder goes to it, not to a new
                // window that would share its model.
                .handlesExternalEvents(preferring: ["*"], allowing: ["*"])
        }
        .handlesExternalEvents(matching: ["*"])
        Settings {
            TabView {
                SettingsView(model: model).tabItem { Label("View", systemImage: "eye") }
                CameraSettingsView(model: model).tabItem { Label("Camera", systemImage: "camera") }
            }
        }
        .commands {
            CommandGroup(replacing: .newItem) {
                Button("Open…") { OpenPanel.choose { model.open(url: $0) } }
                    .keyboardShortcut("o")
            }
            CommandGroup(replacing: .appInfo) {
                Button("About DMC Native Reader") { AboutPanel.show() }
            }
            CommandGroup(after: .toolbar) {
                Button("Zoom In") { model.zoom(by: 1.25) }.keyboardShortcut("+")
                Button("Zoom Out") { model.zoom(by: 0.8) }.keyboardShortcut("-")
                Button("Reset View") { model.resetCamera() }.keyboardShortcut("0")
                Divider()
            }
            CommandMenu("Library") { LibraryMenuItems(model: model) }
            CommandMenu("Model") { ModelMenuItems(model: model) }
            CommandMenu("Scene") { SceneMenuItems(model: model) }
            CommandMenu("Inspect") { InspectMenuItems(model: model) }
            CommandMenu("Camera") { CameraMenuItems(model: model) }
        }
    }
}

/// Files opened from Finder ("Open With") before or after the window exists.
final class AppDelegate: NSObject, NSApplicationDelegate {
    weak var model: ViewerModel? {
        didSet { if let model, !waiting.isEmpty { waiting.forEach { url in Task { @MainActor in model.open(url: url) } }; waiting.removeAll() } }
    }
    private var waiting: [URL] = []
    /// The last run's crash report (CrashReports), until the window shows it.
    var lastCrash: String? = CrashReports.install()

    func applicationWillTerminate(_ notification: Notification) { CrashReports.left() }

    func applicationDidFinishLaunching(_ notification: Notification) {
        // Started from Terminal (swift run) the app would stay in the background.
        NSApp.setActivationPolicy(.regular)
        NSApp.activate(ignoringOtherApps: true)
        Platform.checkCore()
    }

    func application(_ application: NSApplication, open urls: [URL]) {
        guard let model else { waiting.append(contentsOf: urls); return }
        for url in urls { Task { @MainActor in model.open(url: url) } }
    }

    func applicationShouldTerminateAfterLastWindowClosed(_ sender: NSApplication) -> Bool { true }
}

#else
import UIKit

@main
struct DMCNativeReaderApp: App {
    @StateObject private var model = ViewerModel()
    @Environment(\.scenePhase) private var phase
    private let lastCrash = CrashReports.install()

    /// A link of another device's page, not yet agreed to.
    @State private var joining: URL?

    var body: some Scene {
        WindowGroup {
            ContentView(model: model)
                .preferredColorScheme(.dark)
                .onAppear {
                    Platform.prepareSound()
                    Platform.checkCore()
                    model.restoreRoomPreset()
                    if let lastCrash { model.crashReport = lastCrash }
                    startAsAsked()
                }
                .onOpenURL { url in
                    if url.scheme == "dmcreader" { joining = url } else { model.open(url: url) }
                }
                .alert("Share a scene", isPresented: Binding(get: { joining != nil }, set: { if !$0 { joining = nil } }), presenting: joining) { url in
                    Button("Join") { model.joinScene(url.absoluteString) }
                    Button("Not now", role: .cancel) {}
                } message: { url in
                    Text("This device becomes that scene's camera and shows its picture. No file is needed here, and none is sent. "
                         + "Do it only with your own device's code: "
                         + url.absoluteString.replacingOccurrences(of: "dmcreader://join/", with: "").prefix { $0 != ":" })
                }
        }
        .onChange(of: phase) { now in
            // Leaving the app is no crash of the file being opened.
            if now == .background { CrashReports.left() }
        }
    }

    /// The check on a simulator (apple/ios-check.sh) names a file and what to show.
    private func startAsAsked() {
        let asked = ProcessInfo.processInfo.environment
        guard let path = asked["DMC_OPEN"] else { return }
        model.open(url: URL(fileURLWithPath: path))
        DispatchQueue.main.asyncAfter(deadline: .now() + 3) {
            switch asked["DMC_SHOW"] {
            case "info": model.toggle(.info)
            case "settings": model.toggle(.settings)
            case "fly": model.toggleFly()
            case "motion":  // the motion file of the same name, standing at its seventh frame
                let motion = URL(fileURLWithPath: path).deletingPathExtension().appendingPathExtension("mot")
                model.stagedMotions = [motion]
                model.loadMotion(url: motion)
                model.seekMotion(to: 7)
            default: break
            }
        }
    }
}
#endif

/// The app's C API and its core's differ.
var dmcApiMismatch: Bool { dmc_api_version() != DMC_API_VERSION }

struct ContentView: View {
    @ObservedObject var model: ViewerModel
    /// Where a gesture was at its last event: kept outside SwiftUI's state so
    /// that moving the camera never rebuilds the window's views.
    final class GestureTrack {
        var dragLast: CGSize?
        var panned = false
        var zoomStart: Float?
        var twistLast: Double?
    }
    @State private var track = GestureTrack()
    @State private var spinTimer: Timer?
    /// The column with the archive's files: shown until the user hides it.
    #if os(macOS)
    @AppStorage("files.shown") var filesShown = true
    #else
    @AppStorage("files.shown") var filesShown = false
    #endif

    /// The side panel's width: its share of the window, so the view keeps its own.
    private func panelWidth(_ total: CGFloat) -> CGFloat { min(400, max(300, total * 0.36)) }

    /// The view, and beside it the open panel; under it on a tall screen.
    private var layout: some View {
        GeometryReader { window in
            let tall = window.size.width < 600 && window.size.height > window.size.width
            let place = tall ? AnyLayout(VStackLayout(spacing: 0)) : AnyLayout(HStackLayout(spacing: 0))
            place {
                VStack(spacing: 0) {
                    if model.variants.count > 1, !model.barsHidden { VariantBar(model: model) }
                    main
                    if !model.about.isEmpty, !model.barsHidden {
                        Text(model.about)
                            .font(.callout)
                            .lineLimit(2)
                            .frame(maxWidth: .infinity, alignment: .leading)
                            .padding(.horizontal, 10)
                            .padding(.vertical, 5)
                            .background(Color.barBackground)
                    }
                    if let message = model.message {
                        // The status line: below the view, never over it.
                        Text(message)
                            .font(.callout)
                            .lineLimit(2)
                            .frame(maxWidth: .infinity, alignment: .leading)
                            .padding(.horizontal, 10)
                            .padding(.vertical, 5)
                            .background(Color.barBackground)
                    }
                }
                if hasPanel {
                    Divider()
                    if tall {
                        sidePanel.frame(height: window.size.height * 0.52)
                    } else {
                        sidePanel.frame(width: panelWidth(window.size.width))
                    }
                }
            }
        }
    }

    var body: some View {
        #if os(macOS)
        window
            .frame(minWidth: 640, minHeight: 480)
            .onAppear { FlyKeys.install(model: model); model.loadCameraChoices() }
        #else
        NavigationStack {
            window
                .navigationBarTitleDisplayMode(.inline)
                .toolbarBackground(.visible, for: .navigationBar)
        }
        .onAppear { model.loadCameraChoices() }
        #endif
    }

    private var window: some View {
        layout
        .navigationTitle(model.title)
        .toolbar { toolbar }
        .onDrop(of: [.fileURL], isTargeted: nil) { providers in
            guard let provider = providers.first else { return false }
            _ = provider.loadObject(ofClass: URL.self) { url, _ in
                if let url { Task { @MainActor in model.open(url: url) } }
            }
            return true
        }
    }

    /// What used to be sheets over the window: one at a time, in a panel beside the view.
    private var hasPanel: Bool {
        model.settingsShown || model.texturesShown || model.crashReport != nil || model.infoShown || model.markerCard != nil || model.collisionReport != nil ||
            model.askTextureFormat || !model.partsShown.isEmpty || !model.diagnosticsText.isEmpty || model.phoneShown || model.searchShown || model.gesturesShown || model.blender != nil
    }

    @ViewBuilder private var sidePanel: some View {
        if let report = model.crashReport {
            TextSheet(title: "The reader closed by itself last time",
                      text: report + "\n\nThat file now opens as its description, once.")
                .environment(\.closePanel, ClosePanelAction { model.crashReport = nil })
        } else if let card = model.markerCard {
            MarkerCardSheet(model: model, card: card)
                .environment(\.closePanel, ClosePanelAction { model.markerCard = nil })
        } else if let report = model.collisionReport {
            CollisionReportSheet(report: report)
                .environment(\.closePanel, ClosePanelAction { model.collisionReport = nil })
        } else if model.gesturesShown {
            GesturesPanel()
                .environment(\.closePanel, ClosePanelAction { model.gesturesShown = false })
        } else if model.searchShown {
            FileSearchPanel(model: model)
                .environment(\.closePanel, ClosePanelAction { model.searchShown = false })
        } else if model.phoneShown {
            PhoneCameraPanel(model: model)
                .environment(\.closePanel, ClosePanelAction { model.phoneShown = false })
        } else if let copy = model.blender {
            BlenderPanel(model: model, copy: copy)
                .environment(\.closePanel, ClosePanelAction { model.blender = nil })
        } else if model.askTextureFormat {
            TextureFormatSheet(model: model)
                .environment(\.closePanel, ClosePanelAction { model.askTextureFormat = false })
        } else if !model.partsShown.isEmpty {
            PartsSheet(model: model)
                .environment(\.closePanel, ClosePanelAction { model.partsShown = [] })
        } else if !model.diagnosticsText.isEmpty {
            TextSheet(title: model.diagnosticsTitle, text: model.diagnosticsText)
                .environment(\.closePanel, ClosePanelAction { model.diagnosticsText = "" })
        } else if model.infoShown {
            InfoSheet(model: model)
                .environment(\.closePanel, ClosePanelAction { model.infoShown = false })
        } else if model.texturesShown {
            TexturesPanel(model: model)
                .environment(\.closePanel, ClosePanelAction { model.texturesShown = false })
        } else if model.settingsShown {
            SettingsPanel(model: model)
                .environment(\.closePanel, ClosePanelAction { model.settingsShown = false })
        }
    }

    private var main: some View {
        #if os(iOS)
        if model.looksThrough { return AnyView(HandCameraScreen(model: model).ignoresSafeArea(edges: .horizontal)) }
        #endif
        return AnyView(scene)
    }

    private var scene: some View {
        ZStack {
            Color.grey(0.09).ignoresSafeArea()
            if model.session == nil {
                start
            } else if (model.children.isEmpty || !filesShown) && model.collisionRoles == nil {
                viewer
            } else {
                #if os(iOS)
                // The files over the view, closed again by their button.
                ZStack(alignment: .leading) {
                    viewer
                    Group { if model.collisionRoles != nil { collisionList } else { files } }
                        .listStyle(.plain)
                        .frame(width: 270)
                        .background(Color.barBackground)
                        .overlay(alignment: .trailing) { Divider() }
                }
                #else
                HSplitView {
                    Group {
                        if model.collisionRoles != nil {
                            collisionList.frame(minWidth: 280, idealWidth: 320, maxWidth: 480)
                        } else {
                            files.frame(minWidth: 130, idealWidth: 260, maxWidth: 420)
                        }
                    }
                    viewer.frame(minWidth: 180)
                }
                #endif
            }
        }
    }

    private var start: some View {
        VStack(spacing: 16) {
            #if os(macOS)
            Text("Drop a DMC file here, or")
                .foregroundStyle(.secondary)
            #endif
            Button("Open…") { OpenPanel.choose { model.open(url: $0) } }
                .keyboardShortcut("o")
            ScrollView {
                Text(model.welcome)
                    .font(.system(.footnote, design: .monospaced))
                    .foregroundStyle(.secondary)
                    .frame(maxWidth: .infinity, alignment: .leading)
                    .textSelection(.enabled)
                    .padding()
            }
            .frame(maxWidth: 640, maxHeight: 320)
        }
        .padding()
    }

    /// The character collision entries of the shown roles: All, or one entry,
    /// drawn on the model. The files come back when collision is turned off.
    private var collisionList: some View {
        let roles = Array(Set(model.collisionEntries.map(\.role))).sorted()
        return List {
            Button { model.showHitboxes(-1) } label: {
                collisionRow("All (\(model.collisionEntries.count))", selected: model.hitboxAttack == -1)
            }
            .buttonStyle(.plain)
            ForEach(roles, id: \.self) { role in
                Section(role) {
                    ForEach(model.collisionEntries.filter { $0.role == role }) { entry in
                        Button { model.showHitboxes(entry.id) } label: {
                            collisionRow(entry.short, selected: model.hitboxAttack == entry.id)
                        }
                        .help(entry.text)
                        .buttonStyle(.plain)
                    }
                }
            }
        }
    }

    private func collisionRow(_ text: String, selected: Bool) -> some View {
        Text(text)
            .font(.system(.callout, design: .monospaced))
            .lineLimit(1)
            .truncationMode(.tail)
            .frame(maxWidth: .infinity, alignment: .leading)
            .padding(.vertical, 1)
            .background(selected ? Color.accentColor.opacity(0.25) : Color.clear, in: RoundedRectangle(cornerRadius: 4))
    }

    /// An archive's files: each opens as its own session; Back returns.
    private var files: some View {
        List(model.children) { child in
            Button { model.openChild(child.index) } label: {
                Text(child.title)
                    .font(.system(.callout, design: .monospaced))
                    .frame(maxWidth: .infinity, alignment: .leading)
                    .padding(.vertical, 1)
                    .background(model.selectedChild == child.index ? Color.accentColor.opacity(0.25) : Color.clear,
                                in: RoundedRectangle(cornerRadius: 4))
            }
            .buttonStyle(.plain)
        }
    }

    /// The view, with the animation strip under it when the session has motions
    /// and the view tools (the Android bottom bar) under that.
    private var viewer: some View {
        VStack(spacing: 0) {
            viewport
            if !model.motionCards.isEmpty, !model.barsHidden {
                Divider()
                motionStrip
            }
            if model.session != nil, !model.barsHidden {
                Divider()
                ToolBar(model: model)
            }
        }
    }

    /// The listed files as tiles (the Android gallery): a UV map, a texture or
    /// a model's preview over its title; a click opens it like its list row.
    private var thumbnailGrid: some View {
        ScrollView {
            LazyVGrid(columns: [GridItem(.adaptive(minimum: 150, maximum: 260), spacing: 10)], spacing: 10) {
                ForEach(model.children) { child in
                    Button { model.openChild(child.index) } label: {
                        VStack(spacing: 6) {
                            Group {
                                if let image = model.thumbnails[child.index] {
                                    Image(decorative: image, scale: 1)
                                        .resizable()
                                        .interpolation(.high)
                                        .aspectRatio(contentMode: .fit)
                                } else {
                                    Image(systemName: "doc").font(.system(size: 28)).foregroundStyle(.secondary)
                                }
                            }
                            .frame(maxWidth: .infinity)
                            .frame(height: 140)
                            Text(child.title)
                                .font(.system(.caption, design: .monospaced))
                                .foregroundStyle(Color.white)
                                .lineLimit(2)
                                .multilineTextAlignment(.center)
                        }
                        .padding(8)
                        .background(model.selectedChild == child.index ? Color.accentColor.opacity(0.5) : Self.buttonGreyDisabled,
                                    in: RoundedRectangle(cornerRadius: 8))
                        .contentShape(RoundedRectangle(cornerRadius: 8))
                    }
                    .buttonStyle(.plain)
                    .help(child.title)
                }
            }
            .padding(12)
        }
    }

    /// Grey square buttons on the dark strips: readable on black, lit when on.
    private static let stripBackground = Color.grey(0.12)
    private static let buttonGrey = Color.grey(0.34)
    private static let buttonGreyDisabled = Color.grey(0.20)

    /// The animation strip: one card per motion; a card's scripts are in its menu.
    private var motionStrip: some View {
        HStack(spacing: 8) {
            Button { model.togglePlaying() } label: {
                Image(systemName: model.playing ? "pause.fill" : "play.fill")
                    .foregroundStyle(!model.hasMotion ? Color.white.opacity(0.35) : Color.white)
                    .frame(width: 34, height: 28)
                    .background(!model.hasMotion ? Self.buttonGreyDisabled : Self.buttonGrey,
                                in: RoundedRectangle(cornerRadius: 6))
            }
            .buttonStyle(.plain)
            .help(model.playing ? "Pause" : "Play")
            .disabled(!model.hasMotion)
            ScrollView(.horizontal, showsIndicators: false) {
                HStack(spacing: 6) {
                    ForEach(model.motionCards) { card in
                        if card.separatorBefore { Divider().frame(height: 22) }
                        motionCardButton(card)
                    }
                }
                .padding(.vertical, 6)
            }
            MotionSlider(position: model.motionPosition) { model.seekMotion(to: $0) }
        }
        .padding(.horizontal, 10)
        .frame(height: 44)
        .background(Self.stripBackground)
    }

    @ViewBuilder
    private func motionCardButton(_ card: MotionCard) -> some View {
        let label = Text(card.stem.isEmpty ? card.name : card.stem)
            .font(.system(.caption, design: .monospaced))
            .padding(.horizontal, 8)
            .padding(.vertical, 4)
            .foregroundStyle(Color.white)
            .background(model.activeCard == card.id ? Color.accentColor.opacity(0.75) : Self.buttonGrey,
                        in: RoundedRectangle(cornerRadius: 6))
        if card.scripts.isEmpty {
            Button { model.play(card: card) } label: { label }
                .buttonStyle(.plain)
                .help(card.description)
                .disabled(card.libraryIndex < 0 && card.stagedIndex < 0)
        } else {
            Menu {
                Section(card.name) {
                    Button("▶ Play the motion as it is") { model.play(card: card) }
                }
                Section("With its MotionScript (effects, sounds, events)") {
                    ForEach(card.scripts, id: \.self) { script in
                        // The core's square label ("▶\nS3") is for Android's
                        // small squares; a menu row says it in words.
                        Button(script.slot >= 0 ? "▶ Through MotionScript slot \(script.slot)"
                                                : "▶ Through MotionScript \(script.scriptIndex)") {
                            model.play(card: card, script: script)
                        }
                        .help(script.description)
                    }
                }
            } label: { label }
                // A plain-styled button menu draws the label as it is, so
                // script cards are grey like the others (borderless drops it).
                .menuStyle(.button)
                .buttonStyle(.plain)
                .menuIndicator(.hidden)
                .fixedSize()
                .help(card.description)
        }
    }

    /// The viewfinder the core lays out in frame pixels, scaled to the view.
    private func viewfinderView(_ finder: Viewfinder, in size: CGSize) -> some View {
        let sx = size.width / max(1, model.finderFrameSize.width)
        let sy = size.height / max(1, model.finderFrameSize.height)
        return ZStack(alignment: .topLeading) {
            Path { path in
                path.addRect(CGRect(x: finder.frame.minX * sx, y: finder.frame.minY * sy,
                                    width: finder.frame.width * sx, height: finder.frame.height * sy))
                for line in finder.lines {
                    path.move(to: CGPoint(x: line.minX * sx, y: line.minY * sy))
                    path.addLine(to: CGPoint(x: line.maxX * sx, y: line.maxY * sy))
                }
            }
            .stroke(Color.white.opacity(0.8), lineWidth: 1)
            if !finder.status.isEmpty {
                Text(finder.status)
                    .font(.system(.caption, design: .monospaced))
                    .padding(4)
                    .background(.black.opacity(0.5))
                    .position(x: size.width / 2, y: max(12, finder.frame.minY * sy - 12))
            }
        }
        .allowsHitTesting(false)
    }

    /// A cutscene subtitle where and how the core lays it out (fractions of the view).
    private func subtitleView(_ s: Subtitle, in size: CGSize) -> some View {
        let color = { (c: (UInt8, UInt8, UInt8)) in Color(red: Double(c.0) / 255, green: Double(c.1) / 255, blue: Double(c.2) / 255) }
        return Text(s.text)
            .font(.system(size: max(10, CGFloat(s.size) * size.height), weight: .semibold))
            .multilineTextAlignment(.center)
            .foregroundStyle(color(s.front))
            .shadow(color: color(s.back), radius: 1.5)
            .shadow(color: color(s.back), radius: 1.5)
            .opacity(Double(s.alpha))
            .frame(width: size.width * 0.9)
            .position(x: CGFloat(s.centreX) * size.width, y: CGFloat(s.top) * size.height + CGFloat(s.size) * size.height)
            .allowsHitTesting(false)
    }

    private var viewport: some View {
        GeometryReader { geometry in
            ZStack {
                // Frames the GPU puts straight on the screen land here; the
                // picture covers it whenever a frame came back as pixels.
                PresentSurface(model: model)
                    .opacity(model.shownDirectly && !model.isPicture ? 1 : 0)
                    .allowsHitTesting(false)
                if model.shownDirectly && !model.isPicture {
                    EmptyView()
                } else if model.isPicture, let image = model.image {
                    // A flat picture, whole or enlarged; close up its own pixels show.
                    let rect = model.pictureRect(in: geometry.size)
                    Image(decorative: image, scale: 1)
                        .resizable()
                        .interpolation(rect.width >= CGFloat(image.width) ? .none : .high)
                        .frame(width: max(1, rect.width), height: max(1, rect.height))
                        .position(x: rect.midX, y: rect.midY)
                } else if let image = model.image {
                    Image(decorative: image, scale: 1)
                        .resizable()
                        .interpolation(.high)
                        .aspectRatio(contentMode: .fit)
                } else if model.drawsNothing && !model.thumbnails.isEmpty {
                    thumbnailGrid
                } else if !model.drawsNothing {
                    ProgressView()
                }
            }
            .frame(width: geometry.size.width, height: geometry.size.height)
            .clipped()
            .overlay {
                if let opening = model.opening {
                    VStack(spacing: 8) {
                        ProgressView()
                        Text("Opening \(opening)…").font(.callout)
                    }
                    .padding(14)
                    .background(.regularMaterial, in: RoundedRectangle(cornerRadius: 10))
                }
            }
            .overlay(alignment: .topLeading) {
                if let subtitle = model.subtitle, !subtitle.text.isEmpty {
                    subtitleView(subtitle, in: geometry.size)
                }
            }
            #if os(iOS)
            .overlay(alignment: .bottom) { if model.flying { FlySticks(model: model) } }
            #endif
            .overlay { if let finder = model.viewfinder { viewfinderView(finder, in: geometry.size) } }
            #if os(iOS)
            // The gestures are the core's (Touch.swift); the dials stay above them.
            .overlay { if model.isPicture || (model.has3D && !model.flying) { TouchSurface(model: model) } }
            .overlay { TouchReadoutView() }
            #endif
            .overlay(alignment: .bottom) {
                if !model.dials.isEmpty {
                    HStack(spacing: 14) {
                        ForEach(Array(model.dials.enumerated()), id: \.offset) { _, dial in
                            Button { model.stepDial(key: dial.key) } label: {
                                VStack(spacing: 1) {
                                    Text(dial.title).font(.caption2).foregroundStyle(.secondary)
                                    Text(dial.value).font(.system(.caption, design: .monospaced))
                                }
                            }
                            .buttonStyle(.plain)
                            .help("Click: the next \(dial.title)")
                        }
                    }
                    .padding(8)
                    .background(.black.opacity(0.55), in: RoundedRectangle(cornerRadius: 8))
                    .padding(.bottom, 10)
                }
            }
            .contentShape(Rectangle())
            #if os(macOS)
            .onContinuousHover { phase in
                switch phase {
                case .active(let point):
                    ScrollOverView.inside = true
                    ScrollOverView.pointer = point
                case .ended:
                    ScrollOverView.inside = false
                    ScrollOverView.pointer = nil
                }
            }
            .gesture(orbit)
            .simultaneousGesture(LongPressGesture(minimumDuration: 0.5).sequenced(before: DragGesture(minimumDistance: 0))
                .onEnded { value in
                    if case .second(true, let drag?) = value { model.hold(at: drag.location) }
                })
            .simultaneousGesture(SpatialTapGesture().onEnded {
                if model.inCameraMode { model.focus(at: $0.location) } else { model.click(at: $0.location) }
            })
            .simultaneousGesture(SpatialTapGesture(count: 2).onEnded { if model.isPicture { model.togglePicture(at: $0.location) } })
            .simultaneousGesture(magnify)
            .simultaneousGesture(twist)
            #endif
            .onAppear {
                #if os(macOS)
                ScrollOverView.install(model: model)
                #endif
                model.viewChanged(size: geometry.size, scale: Platform.screenScale)
            }
            .onChange(of: geometry.size) { size in
                model.viewChanged(size: size, scale: Platform.screenScale)
            }
        }
    }

    /// Drag turns the camera round the model (the core's grab-and-turn); a
    /// flick keeps it turning and slowing down.
    private var orbit: some Gesture {
        DragGesture(minimumDistance: 1)
            .onChanged { value in
                stopSpin()
                if track.dragLast == nil { model.claimCutsceneCamera() }
                let last = track.dragLast ?? .zero
                track.dragLast = value.translation
                let dx = Float(value.translation.width - last.width), dy = Float(value.translation.height - last.height)
                if model.isPicture || model.isFlat {
                    track.panned = true
                    return model.panView(dx: dx, dy: dy)
                }
                #if os(macOS)
                if NSEvent.modifierFlags.contains(.option) {
                    track.panned = true
                    return model.panView(dx: dx, dy: dy)
                }
                #endif
                model.camera.drag(dx: dx, dy: dy)
            }
            .onEnded { value in
                track.dragLast = nil
                if track.panned { track.panned = false; return }
                // The flick's speed in points per second, from where the drag would have ended.
                let vx = Float(value.predictedEndTranslation.width - value.translation.width) * 4
                let vy = Float(value.predictedEndTranslation.height - value.translation.height) * 4
                var spin = dmc_spin()
                if dmc_fling(vx, vy, 1, &spin) { startSpin(spin) }
            }
    }

    private func startSpin(_ first: dmc_spin) {
        stopSpin()
        var spin = first
        var last = Date()
        spinTimer = Timer.scheduledTimer(withTimeInterval: 1.0 / 60.0, repeats: true) { timer in
            Task { @MainActor in
                let now = Date()
                let dt = Float(now.timeIntervalSince(last))
                last = now
                if !model.camera.spin(&spin, dt: dt) { timer.invalidate() }
            }
        }
    }

    private func stopSpin() {
        spinTimer?.invalidate()
        spinTimer = nil
    }

    /// Pinch on the trackpad zooms (the core's limits).
    private var magnify: some Gesture {
        MagnificationGesture()
            .onChanged { scale in
                if model.isPicture {
                    let last = track.zoomStart ?? 1
                    track.zoomStart = Float(scale)
                    #if os(macOS)
                    return model.zoomPicture(by: Float(scale) / max(0.01, last), at: ScrollOverView.pointer)
                    #else
                    return model.zoomPicture(by: Float(scale) / max(0.01, last))
                    #endif
                }
                if track.zoomStart == nil { model.claimCutsceneCamera() }
                let start = track.zoomStart ?? model.camera.zoom
                if track.zoomStart == nil { track.zoomStart = start }
                model.camera.pinch(startZoom: start, scale: Float(scale))
            }
            .onEnded { _ in track.zoomStart = nil }
    }

    /// Two fingers turning on the trackpad turn the view.
    private var twist: some Gesture {
        RotationGesture()
            .onChanged { angle in
                let last = track.twistLast ?? 0
                track.twistLast = angle.radians
                let delta = dmc_angle_delta(Float(last), Float(angle.radians))
                if model.inCameraMode {
                    model.cameraTwist(delta)
                } else {
                    // With a room drawn the room turns, not the picture (as on Android).
                    model.camera.twist(radians: delta, roomShown: model.roomName != nil && model.roomShown)
                }
            }
            .onEnded { _ in track.twistLast = nil }
    }
}

/// Info and, when the file has something to say, its health report.
struct InfoSheet: View {
    @ObservedObject var model: ViewerModel
    @Environment(\.closePanel) private var dismiss
    @State private var showHealth = false

    var body: some View {
        VStack(alignment: .leading, spacing: 12) {
            HStack {
                Text(showHealth ? "File health" : "Info").font(.headline)
                Spacer()
                if model.healthLevel > 0 {
                    Button(showHealth ? "Info" : "File health") { showHealth.toggle() }
                }
                Button("Copy") {
                    Platform.copy(text)
                }
                Button("Save…") { TextFile.save(text, name: (model.session?.title ?? "file") + " Info") }
                Button("Close") { dismiss() }.keyboardShortcut(.cancelAction)
            }
            ScrollView {
                Text(text)
                    .font(.system(.footnote, design: .monospaced))
                    .frame(maxWidth: .infinity, alignment: .leading)
                    .textSelection(.enabled)
            }
        }
        .padding()
        .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .topLeading)
    }

    private var text: String { showHealth ? model.healthReport() : model.infoText() }
}

/// The core's settings schema, grouped by section; each choice is stored and applied at once.
struct SettingsView: View {
    @ObservedObject var model: ViewerModel

    private var sections: [String] {
        var seen: [String] = []
        for row in model.settingRows where !row.isSlot && !seen.contains(row.section) { seen.append(row.section) }
        return seen
    }

    var body: some View {
        Form {
            ForEach(sections, id: \.self) { section in
                Section(section) {
                    ForEach(model.settingRows.filter { $0.section == section && !$0.isSlot }) { row in
                        Picker(selection: Binding(
                            get: { closest(row) },
                            set: { model.set(row, to: row.values[$0]) })) {
                            ForEach(Array(row.choices.enumerated()), id: \.offset) { Text($0.element).tag($0.offset) }
                        } label: {
                            Text(row.label)
                        }
                        .help(row.hint)
                    }
                }
            }
        }
        .formStyle(.grouped)
        .frame(minWidth: 520, minHeight: 480)
    }

    /// The choice whose stored value is the current one (the core's dmc_settings_selected rule).
    private func closest(_ row: SettingRow) -> Int {
        let value = model.value(of: row)
        return row.values.indices.min { abs(row.values[$0] - value) < abs(row.values[$1] - value) } ?? 0
    }
}

/// A configuration marker's card: its rows, then its buttons (the core's).
/// The formats textures can be re-encoded to (the core's list), DX10 header optional.
struct TextureFormatSheet: View {
    @ObservedObject var model: ViewerModel
    @Environment(\.closePanel) private var dismiss
    @State private var dx10 = false
    private let formats = ReaderSession.textureFormats

    var body: some View {
        VStack(alignment: .leading, spacing: 10) {
            Text("Texture format").font(.headline)
            List(formats, id: \.name) { format in
                Button(format.label) {
                    dismiss()
                    model.reencodeTextures(format: format.name, dx10: dx10)
                }
                .buttonStyle(.plain)
            }
            .frame(minHeight: 220)
            Toggle("Always write the DX10 header", isOn: $dx10)
            HStack { Spacer(); Button("Cancel") { dismiss() }.keyboardShortcut(.cancelAction) }
        }
        .padding()
        .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .topLeading)
    }
}

/// A composite model's parts: each hangs from a joint of the host, or sits where its file put it.
struct PartsSheet: View {
    @ObservedObject var model: ViewerModel
    @Environment(\.closePanel) private var dismiss
    @State private var joints: [Int: Int] = [:]

    var body: some View {
        VStack(alignment: .leading, spacing: 10) {
            Text("Model parts").font(.headline)
            let host = model.partsShown.first
            List(model.partsShown) { part in
                VStack(alignment: .leading, spacing: 4) {
                    Text("\(part.id). \(part.name)").font(.subheadline.bold())
                    Text(part.state).font(.caption).foregroundStyle(.secondary)
                    if part.id > 0, let host {
                        HStack {
                            Picker("Joint of \(host.name)", selection: Binding(
                                get: { joints[part.id] ?? max(0, part.defaultAttachment) },
                                set: { joints[part.id] = $0 })) {
                                ForEach(Array(host.nodes.enumerated()), id: \.offset) { Text($0.element).tag($0.offset) }
                            }
                            Button("Attach") {
                                model.attachPart(host: 0, child: part.id,
                                                 joint: joints[part.id] ?? max(0, part.defaultAttachment))
                            }
                            Button("Reset") { model.resetPart(part.id) }
                        }
                    }
                }
                .padding(.vertical, 2)
            }
            .frame(minHeight: 260)
            HStack { Spacer(); Button("Close") { dismiss() }.keyboardShortcut(.cancelAction) }
        }
        .padding()
        .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .topLeading)
    }
}

/// Plain selectable text (diagnostics).
struct TextSheet: View {
    let title: String
    let text: String
    @Environment(\.closePanel) private var dismiss

    var body: some View {
        VStack(alignment: .leading, spacing: 10) {
            Text(title).font(.headline)
            ScrollView {
                Text(text).font(.system(.caption, design: .monospaced)).textSelection(.enabled)
                    .frame(maxWidth: .infinity, alignment: .leading)
            }
            HStack {
                Button("Copy") {
                    Platform.copy(text)
                }
                Button("Save…") { TextFile.save(text, name: title) }
                Spacer()
                Button("Close") { dismiss() }.keyboardShortcut(.cancelAction)
            }
        }
        .padding()
        .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .topLeading)
    }
}

/// The core's collision report: each group's colour (as drawn), heading and lines.
struct CollisionReportSheet: View {
    let report: CollisionReport
    @Environment(\.closePanel) private var dismiss

    var body: some View {
        VStack(alignment: .leading, spacing: 10) {
            Text(report.title).font(.headline)
            if !report.summary.isEmpty { Text(report.summary).foregroundStyle(.secondary) }
            ScrollView {
                VStack(alignment: .leading, spacing: 12) {
                    ForEach(report.groups) { group in
                        VStack(alignment: .leading, spacing: 3) {
                            HStack(spacing: 6) {
                                if group.rgb >= 0 {
                                    RoundedRectangle(cornerRadius: 2)
                                        .fill(Color(red: Double((group.rgb >> 16) & 0xFF) / 255,
                                                    green: Double((group.rgb >> 8) & 0xFF) / 255,
                                                    blue: Double(group.rgb & 0xFF) / 255))
                                        .frame(width: 12, height: 12)
                                }
                                Text(group.heading).font(.subheadline.bold())
                            }
                            Text(group.lines).font(.system(.caption, design: .monospaced)).textSelection(.enabled)
                        }
                    }
                }
                .frame(maxWidth: .infinity, alignment: .leading)
            }
            HStack {
                Spacer()
                Button("Close") { dismiss() }.keyboardShortcut(.cancelAction)
            }
        }
        .padding()
        .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .topLeading)
    }
}

struct MarkerCardSheet: View {
    @ObservedObject var model: ViewerModel
    let card: MarkerCardInfo
    @Environment(\.closePanel) private var dismiss

    var body: some View {
        VStack(alignment: .leading, spacing: 10) {
            Text(card.title).font(.headline)
            Grid(alignment: .leading, horizontalSpacing: 12, verticalSpacing: 4) {
                ForEach(card.rows, id: \.self) { row in
                    GridRow {
                        Text(row.name).foregroundStyle(.secondary)
                        Text(row.value).textSelection(.enabled)
                    }
                }
            }
            .font(.system(.callout, design: .monospaced))
            // Three fit in a row; a list of files stands one under another.
            if card.buttons.count > 3 || card.rows.isEmpty {
                ScrollView {
                    VStack(alignment: .leading, spacing: 8) {
                        ForEach(card.buttons) { button in
                            Button(button.label) { model.runCard(button: button) }
                        }
                    }
                }
            }
            HStack {
                if card.buttons.count <= 3, !card.rows.isEmpty {
                    ForEach(card.buttons) { button in
                        Button(button.label) { model.runCard(button: button) }
                    }
                }
                Spacer()
                Button("Close") { dismiss() }.keyboardShortcut(.cancelAction)
            }
        }
        .padding()
        .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .topLeading)
    }
}

#if os(macOS)
/// The wheel and two-finger scroll over the view (SwiftUI has no gesture for them on macOS 13).
@MainActor
enum ScrollOverView {
    static var inside = false
    static var pointer: CGPoint?
    private static var monitor: Any?

    static func install(model: ViewerModel) {
        guard monitor == nil else { return }
        monitor = NSEvent.addLocalMonitorForEvents(matching: .scrollWheel) { [weak model] event in
            guard let model, inside, model.has3D || model.isPicture else { return event }
            model.scrolled(dx: Float(event.scrollingDeltaX), dy: Float(event.scrollingDeltaY),
                           precise: event.hasPreciseScrollingDeltas, control: event.modifierFlags.contains(.control), at: pointer)
            return nil
        }
    }
}

/// Keys for fly mode: held keys go to the core as the two sticks (see ViewerModel.flyStep).
@MainActor
enum FlyKeys {
    private static var monitor: Any?

    static func install(model: ViewerModel) {
        guard monitor == nil else { return }
        monitor = NSEvent.addLocalMonitorForEvents(matching: [.keyDown, .keyUp]) { [weak model] event in
            guard let model else { return event }
            // The photo camera's keys: , . turn the focus ring, K locks focus, L levels.
            if !model.flying, model.inCameraMode, event.type == .keyDown,
               event.modifierFlags.intersection([.command, .control, .option]).isEmpty,
               !(event.window?.firstResponder is NSText),
               let c = event.charactersIgnoringModifiers?.lowercased() {
                switch c {
                case ",": model.focusRing(-1); return nil
                case ".": model.focusRing(1); return nil
                case "k": model.focusLock(); return nil
                case "l": model.levelCamera(); return nil
                default: break
                }
            }
            guard model.flying, let key = name(of: event) else { return event }
            model.flyKey(key, down: event.type == .keyDown)
            return nil  // the keys steer while flying
        }
    }

    private static func name(of event: NSEvent) -> String? {
        switch event.keyCode {
        case 123: return "left"
        case 124: return "right"
        case 125: return "down"
        case 126: return "up"
        default:
            guard let c = event.charactersIgnoringModifiers?.lowercased(), ["w", "a", "s", "d"].contains(c) else { return nil }
            return c
        }
    }
}

#endif

/// The photo camera's settings: the core's schema, each choice stored and handed to the core.
struct CameraSettingsView: View {
    @ObservedObject var model: ViewerModel

    private var sections: [String] {
        var seen: [String] = []
        for row in model.cameraRows where !seen.contains(row.section) { seen.append(row.section) }
        return seen
    }

    var body: some View {
        Form {
            ForEach(sections, id: \.self) { section in
                Section(section) {
                    ForEach(model.cameraRows.filter { $0.section == section }) { row in
                        Picker(selection: Binding(
                            get: { choice(of: row) },
                            set: { model.setCamera(row, option: $0) })) {
                            ForEach(Array(row.options.enumerated()), id: \.offset) { Text($0.element).tag($0.offset) }
                        } label: { Text(row.label) }
                        .help(row.hint)
                    }
                }
            }
        }
        .formStyle(.grouped)
        .frame(minWidth: 520, minHeight: 480)
    }

    private func choice(of row: CameraSettingRow) -> Int {
        guard let index = model.cameraRows.firstIndex(of: row), index < model.cameraChoices.count else { return row.start }
        return model.cameraChoices[index]
    }
}

/// About: the app's version and the commit its core was built from.
@MainActor
enum AboutPanel {
    static func show() {
        let version = Bundle.main.infoDictionary?["CFBundleShortVersionString"] as? String ?? "0.1"
        let build = takeString(dmc_build_identity()) ?? "unknown"
        #if os(macOS)
        NSApp.orderFrontStandardAboutPanel(options: [
            .applicationVersion: version,
            .version: "core \(build), C API \(dmc_api_version())",
            .credits: NSAttributedString(string: "A read-only viewer of the game's files: the core decides, this shell shows."),
        ])
        #else
        Platform.alert("DMC Native Reader \(version)", "Core \(build), C API \(dmc_api_version()). A read-only viewer of the game's files: the core decides, this shell shows.")
        #endif
    }
}

/// Closes the side panel a former sheet sits in (the panel's owner sets it).
struct ClosePanelAction {
    let run: () -> Void
    init(_ run: @escaping () -> Void = {}) { self.run = run }
    func callAsFunction() { run() }
}

private struct ClosePanelKey: EnvironmentKey {
    static let defaultValue = ClosePanelAction()
}

extension EnvironmentValues {
    var closePanel: ClosePanelAction {
        get { self[ClosePanelKey.self] }
        set { self[ClosePanelKey.self] = newValue }
    }
}
