// The viewer's state: the open session and the way back (a PAC's files),
// the camera, and the picture on the screen. Frames are drawn by the core on
// a background queue; only the newest request is drawn.
import CDMCReader
import CoreGraphics
import Foundation
import ImageIO
import QuartzCore

@MainActor
final class ViewerModel: ObservableObject {
    @Published private(set) var session: ReaderSession?
    /// What changes with every frame, for the few views that draw it: the
    /// window (its menus, lists and motion cards) is not rebuilt with it.
    let frameShown = ShownFrame()
    private(set) var image: CGImage? {
        get { frameShown.image }
        set { frameShown.image = newValue }
    }
    /// The last frame went straight onto the view's Metal layer (no picture).
    @Published private(set) var shownDirectly = false
    /// The view's Metal layer (PresentSurface) frames may go straight to.
    weak var presentLayer: CAMetalLayer?
    @Published private(set) var isPicture = false
    /// A UV map: a canvas, moved and enlarged, not turned.
    var isFlat: Bool { session?.state.contains(.uvMapView) ?? false }
    /// How a flat picture is enlarged and moved (the core's rules).
    @Published private(set) var pictureView = dmc_picture_view()
    @Published private(set) var healthLevel = 0
    @Published var message: String?
    /// Not published: no view shows it, and publishing it rebuilt the whole
    /// window on every pointer event while the camera turned.
    var camera = ViewCamera() { didSet { requestFrame() } }

    /// Sessions under the current one (Back returns to the last).
    var stack: [ReaderSession] = []
    /// The settings schema and the user's stored choices (UserDefaults), applied by the core.
    let settingRows = ReaderCore.settingsSchema()
    @Published private(set) var stored: [String: Float] =
        (UserDefaults.standard.dictionary(forKey: "settings") as? [String: Float]) ?? [:]
    lazy var settings = ReaderCore.apply(stored: stored)

    /// The value a setting has now (stored, else the core's fallback).
    func value(of row: SettingRow) -> Float { stored[row.key] ?? row.fallback }

    /// A setting chosen: stored, applied by the core, and the view drawn again.
    func set(_ row: SettingRow, to value: Float) {
        stored[row.key] = value
        UserDefaults.standard.set(stored, forKey: "settings")
        settings = ReaderCore.apply(stored: stored)
        requestFrame()
    }
    private let renderQueue = DispatchQueue(label: "dmc.render", qos: .userInitiated)
    var viewSize = CGSize(width: 800, height: 600)
    private var scale: CGFloat = 2
    private var generation = 0
    private var drawing = false
    private var pending = false

    let welcome = ReaderCore.welcomeText(
        version: Bundle.main.object(forInfoDictionaryKey: "CFBundleShortVersionString") as? String ?? "dev")

    var title: String { session?.title ?? "DMC Native Reader" }
    /// What the opened file is, in plain words: always under the view.
    @Published private(set) var about = ""
    var canGoBack: Bool { !stack.isEmpty || listBehind }
    /// The open file was chosen from the list of files (or is a volume's): the list is one Back above it.
    @Published var listBehind = false
    @Published var searchWords = ""
    /// The files inside the open session (a PAC's slots, a PTX's textures).
    @Published private(set) var children: [ChildFile] = []
    /// Thumbnails of the listed files by index (the Android gallery tiles),
    /// filled in the background while the list is shown.
    @Published private(set) var thumbnails: [Int: CGImage] = [:]
    private var thumbnailGeneration = 0

    // MARK: Animation state
    /// The animation strip of the open session (its motions and scripts).
    @Published var motionCards: [MotionCard] = []
    /// The card whose motion is loaded, if any.
    @Published private(set) var activeCard: Int?
    @Published private(set) var playing = false
    /// The motion frame shown (60 per second), NaN: the pose as it is.
    var motionFrame: Float { clock.frame }
    /// The motion's clock, moved by the core (spider/playback.h).
    private var clock = dmc_playback_bind(nil) {
        didSet {
            motionPosition.set(clock)
            if hasMotion != clock.frame.isFinite { hasMotion = clock.frame.isFinite }
        }
    }
    /// A motion is loaded, from the strip or from a file of its own.
    @Published private(set) var hasMotion = false
    /// Where it stands, for the slider alone: the window is not rebuilt with every frame.
    let motionPosition = MotionPosition()
    private var playTimer: Timer?
    /// A cutscene's sound and the subtitle shown now (both the core's).
    private let cutsceneAudio = CutsceneAudio()
    private var subtitle: Subtitle? {
        get { frameShown.subtitle }
        set { frameShown.subtitle = newValue }
    }
    private var lastTick = Date()
    /// The companion menu of the open session, written by the core.
    @Published private(set) var actions: [MenuRow] = []
    @Published private(set) var moreActions: [MenuRow] = []

    // MARK: Opening

    /// The file being opened (read and parsed off the main thread), if any.
    @Published private(set) var opening: String?
    private var openRequest = 0

    func open(url: URL) {
        let name = url.lastPathComponent
        if dmc_volume_is(name) { return openVolume(url) }
        openRequest += 1
        let request = openRequest
        opening = name
        // The file the reader closed on the last time opens as its description.
        let describeOnly = CrashReports.takeClosedOn(name)
        CrashReports.opening(name)
        // The core parses without the session lock (B7): a large PAC opens
        // while the window stays live and the current view keeps drawing.
        Task { @MainActor [weak self] in
            let result = await Task.detached(priority: .userInitiated) { () -> Result<(ReaderSession, Data), OpenFailure> in
                let access = url.startAccessingSecurityScopedResource()
                defer { if access { url.stopAccessingSecurityScopedResource() } }
                do {
                    let data = try gameData(url)
                    return ReaderSession.open(name: name, bytes: data, describeOnly: describeOnly).map { ($0, data) }
                } catch {
                    return .failure(OpenFailure(message: "Could not read \(name): \(error.localizedDescription)"))
                }
            }.value
            CrashReports.shown(name)
            guard let self, request == self.openRequest else { return }  // a newer file was picked
            self.opening = nil
            switch result {
            case .success(let (opened, data)):
                self.stack.removeAll()
                self.sourceFile = (name, data)
                self.sourceOpenedAs = opened.openedAs
                dmc_weave_open(self.weaver.handle, opened.openedAs == .assembledPac ? name : "", url.path)
                self.worn.removeAll()
                self.variantIndex = 0
                self.variants = opened.openedAs == .assembledPac ? ReaderSession.variantNames(name) : []
                self.sourceURL = url
                self.listBehind = url == self.chosenFromList || dmc_volume_is_inside(url.path)
                // The set of the stage opened before does not stay with this file.
                dmc_room_effects_clear(1)
                dmc_stage_config_clear(1)
                dmc_room_sounds_clear(1)
                self.stageSounds = []
                self.staged.removeAll()
                self.stagedMotions.removeAll()
                self.show(opened)
                self.loadKit(near: url)
                // An opened stage brings its own effect bank and configuration from beside it.
                self.findCommonEffects(near: url)
                self.findLenderEffects(name: name)
                if opened.openedAs == .stage {
                    self.findStageArchives(near: url, stage: name, slot: 1, effects: true, config: true, sounds: true)
                    self.stageSounds = Self.soundRows(slot: 1)
                }
            case .failure(let failure):
                self.message = failure.message
            }
        }
    }

    /// The archive whose files the left column lists; it stays while one of
    /// its files is shown, so the column never disappears.
    private(set) var listOwner: ReaderSession?
    @Published private(set) var selectedChild: Int?

    func openChild(_ index: Int) {
        guard let owner = listOwner ?? session, let child = owner.openChild(index) else {
            message = "This file could not be opened."
            return
        }
        // Going back returns to the archive, not through every file looked at.
        if session === owner { stack.append(owner) }
        keepList = true
        show(child)
        selectedChild = index
    }
    private var keepList = false

    // MARK: UV maps, the Info picture

    var canShowUV: Bool { !isPicture && (session?.state.contains(.canShowUv) ?? false) }
    @Published private(set) var dualPreview = false
    @Published private(set) var infoPreviewShown = false

    func openUVMaps() {
        guard let session else { return }
        guard let gallery = session.openUVGallery() else {
            message = "UV maps unavailable: incomplete bindings"
            return
        }
        stack.append(session)
        show(gallery)
    }

    func setInfoPreview(_ info: Bool) {
        guard let session, session.hasDualPreview, session.setInfoPreview(info) else { return }
        infoPreviewShown = session.infoPreviewActive
        if let picture = session.picture() {
            objectWillChange.send()
            image = Self.cgImage(picture)
        }
    }

    func goBack() {
        guard let previous = stack.popLast() else {
            if listBehind { searchShown = true }
            return
        }
        show(previous)
    }

    /// The 2D / 3D button: the plan from above or the scene, the same file.
    func toggleFlat() {
        guard let session else { return }
        let line = takeString(dmc_flat_view(session.handle))
        keepList = true
        show(session)
        message = line
    }

    func show(_ next: ReaderSession) {
        // The picture is known before the camera resets: resetting it asks
        // for a frame, and a picture session draws none.
        let picture = next.picture()
        isPicture = picture != nil
        pictureView = dmc_picture_view()
        image = picture.flatMap(Self.cgImage)
        shownDirectly = false
        session = next
        about = takeString(dmc_about_line(next.handle, next.title)) ?? ""
        message = nil
        textureSlots = texturesShown ? next.textureSlots() : []
        healthLevel = next.health().level
        if next.childCount > 0 || !keepList || listOwner == nil {
            // A new archive (or a file with files of its own) takes the column.
            children = (0..<next.childCount).map { ChildFile(index: $0, title: next.childTitle($0)) }
            listOwner = next.childCount > 0 ? next : nil
            selectedChild = nil
            loadThumbnails(of: next)
        }
        keepList = false
        forgetTouch()
        stopMotion()
        subtitle = nil
        clock = dmc_playback_bind(nil)
        activeCard = nil
        motionCards = isPicture ? [] : next.motionCards(staged: stagedMotionNames)
        let menu = next.companionRows(shellFacts())
        actions = menu.rows
        moreActions = menu.more
        effects = isPicture ? [] : next.effectRows()
        scriptActions = isPicture ? [] : next.actionRows()
        stopSound()
        shadowsHere = nil
        sounds = next.soundRows().rows
        hitboxAttack = nil
        collisionRoles = nil
        collisionEntries = []
        classEvents = isPicture ? [] : next.classEvents()
        dualPreview = next.hasDualPreview
        infoPreviewShown = dualPreview && next.infoPreviewActive
        switches = 0
        attackIDs = next.state.contains(.canShowHitboxes) ? next.attackIDs() : []
        camera = startCamera(of: next)  // draws the first frame of a 3D session
    }

    // MARK: Info

    func infoText() -> String {
        guard let session else { return welcome }
        return session.infoText(navigationDepth: stack.count, backTitle: stack.last?.title ?? "", staged: staged)
    }

    func healthReport() -> String { session?.health().report ?? "" }

    // MARK: Frames

    func viewChanged(size: CGSize, scale: CGFloat) {
        guard size != viewSize || scale != self.scale else { return }
        viewSize = size
        self.scale = scale
        requestFrame()
    }

    /// The view's and the picture's size, in points and pixels.
    private var pictureSizes: [Float] {
        [Float(viewSize.width), Float(viewSize.height), Float(image?.width ?? 0), Float(image?.height ?? 0)]
    }

    /// Where the flat picture is drawn in a view of this size.
    func pictureRect(in size: CGSize) -> CGRect {
        var sizes = pictureSizes
        sizes[0] = Float(size.width)
        sizes[1] = Float(size.height)
        var state = pictureView
        var rect = [Float](repeating: 0, count: 4)
        dmc_picture_place(&state, sizes, &rect)
        return CGRect(x: CGFloat(rect[0]), y: CGFloat(rect[1]), width: CGFloat(rect[2]), height: CGFloat(rect[3]))
    }

    /// Enlarges the flat picture about a point of the view (its middle without one).
    func zoomPicture(by factor: Float, at point: CGPoint? = nil) {
        var state = pictureView
        let at = point ?? CGPoint(x: viewSize.width / 2, y: viewSize.height / 2)
        if dmc_picture_zoom(&state, factor, Float(at.x), Float(at.y), pictureSizes) { pictureView = state }
    }

    func movePicture(dx: Float, dy: Float) {
        var state = pictureView
        if dmc_picture_move(&state, dx, dy, pictureSizes) { pictureView = state }
    }

    /// Filling the view about that point, or whole again.
    func togglePicture(at point: CGPoint) {
        var state = pictureView
        if dmc_picture_toggle(&state, Float(point.x), Float(point.y), pictureSizes) { pictureView = state }
    }

    /// Fingers on the flat picture, in points.
    func touchPicture(phase: Int, changed: Int64, fingers: [dmc_finger], seconds: Double) {
        var state = pictureView
        _ = dmc_picture_touch(&state, Int32(phase), changed, fingers, fingers.count, seconds, 1, pictureSizes)
        pictureView = state
    }

    /// Zooms the view by `factor` (within the core's limits).
    func zoom(by factor: Float) {
        if isPicture { return zoomPicture(by: factor) }
        guard session != nil else { return }
        camera.zoom = dmc_pinch_zoom(camera.zoom, factor)
    }

    /// The view slides by dx, dy points (the core's limits).
    func panView(dx: Float, dy: Float) {
        if isPicture { return movePicture(dx: dx, dy: dy) }
        guard session != nil, !dmc_camera_mode() else { return }
        camera.pan(dx: dx, dy: dy, width: Int(viewSize.width), height: Int(viewSize.height))
    }

    /// The wheel or a two-finger scroll over the view: a trackpad slides it,
    /// a wheel zooms, either with ⌃ moves the camera itself.
    func scrolled(dx: Float, dy: Float, precise: Bool, control: Bool, at point: CGPoint? = nil) {
        if isPicture {
            if precise && !control { movePicture(dx: dx, dy: dy) }
            else { zoomPicture(by: pow(1.2, max(-5, min(5, precise ? dy / 20 : dy))), at: point) }
            return
        }
        guard session != nil else { return }
        if control { moveCamera(steps: precise ? dy / 20 : dy) }
        else if precise { panView(dx: dx, dy: dy) }
        else { zoom(by: pow(1.1, max(-5, min(5, dy)))) }
    }

    /// Moves the camera itself towards its subject (steps > 0) or back,
    /// slower the closer it is, as Android's hold-and-slide.
    func moveCamera(steps: Float) {
        guard let session, !isPicture, let limit = session.dollyLimit() else { return }
        camera.dolly = dmc_dolly_step(camera.dolly, steps * 0.05, limit)
    }

    /// What this shell holds and shows, for the core's companion menu.
    func shellFacts() -> dmc_shell_facts {
        var facts = dmc_shell_facts()
        facts.root_scene = stack.isEmpty
        facts.assembled_pac_source = sourceFile != nil && sourceOpenedAs == .assembledPac
        facts.stage_source = sourceFile != nil && sourceOpenedAs == .stage
        facts.room_loaded = roomName != nil
        facts.room_shown = roomShown
        facts.recording = recording
        facts.stage_sounds = true
        return facts
    }

    /// Touch screens: the fingers' state goes with the view it moved (TouchHostView).
    var forgetTouch: () -> Void = {}
    /// Touch screens: the frame a held finger scrubs from.
    var scrubFrame: Float = 0
    var scrubWasPlaying = false
    /// Touch screens: only the view, without the bars under it.
    @Published var barsHidden = false

    func resetCamera() {
        forgetTouch()
        guard let session else { camera = ViewCamera(); return }
        if flying { toggleFly() }
        camera = startCamera(of: session)
    }

    /// A model's start view, or a stage's (the game's camera at its first spawn point).
    private func startCamera(of session: ReaderSession) -> ViewCamera {
        // The core keeps the point a flight ended at until it is told (Android's
        // resetView): without this the next file was seen from there.
        dmc_camera_reset()
        var start = ViewCamera()
        start.follow = camera.follow
        if let stage = session.stageStartView() {
            start.yaw = stage.yaw
            start.pitch = stage.pitch
            start.zoom = stage.zoom
        }
        return start
    }

    /// The phone's fingers, or the scene shared with its Reader (PhoneCamera.swift).
    func syncPhone(over: Bool) {
        // Something inside the archive is this side's own business.
        let root = !isPicture && stack.isEmpty && selectedChild == nil
        let file = root ? sourceFile?.name ?? "" : ""
        let size = frameSize()
        let was = playing
        var next = camera
        next.flags = viewFlags
        var time = clock
        var changed = file.withCString { name -> dmc_phone_changed in
            var here = dmc_phone_here(file: name, look: Int32(variantIndex), width: Int32(size.0), height: Int32(size.1),
                                      room_shown: roomName != nil && roomShown, recording: recording)
            var result = dmc_phone_changed()
            next.touched { view in
                result = dmc_phone_sync(isPicture ? nil : session?.handle, ProcessInfo.processInfo.systemUptime, &here, &time, &view)
            }
            return result
        }
        defer { dmc_phone_changed_free(&changed) }
        next.flags = 0
        if changed.motion { activeCard = nil }
        if changed.motion || changed.clock {
            let plays = time.playing
            clock = time
            if plays, !was { startMotion() } else if !plays, was { stopMotion() }
            showSubtitle()
        }
        if changed.flying { heldFromAfar = true }
        if changed.view { camera = next }
        if over, heldFromAfar {
            // From where the hand left it, the orbit again.
            heldFromAfar = false
            if !flying, let session {
                session.flyLeave(yaw: camera.yaw, pitch: camera.pitch)
                camera.panX = 0
                camera.panY = 0
                camera.dolly = 0
            }
        }
        if let line = changed.say { message = String(cString: line) }
        if changed.record { recordFromAfar() }
        // Both replace the session: last.
        if changed.look >= 0 { selectVariant(Int(changed.look)) }
        if let name = changed.open { openShared(String(cString: name)) }
    }
    private var heldFromAfar = false

    /// The phone's button: nobody may be here to answer a save panel.
    private func recordFromAfar() {
        if recording { return toggleRecording() }
        let place: FileManager.SearchPathDirectory
        #if os(macOS)
        place = .moviesDirectory
        #else
        place = .documentDirectory
        #endif
        let stamp = DateFormatter()
        stamp.locale = Locale(identifier: "en_US_POSIX")
        stamp.dateFormat = "yyyy-MM-dd HH-mm-ss"
        let folder = FileManager.default.urls(for: place, in: .userDomainMask)[0]
        toggleRecording(to: folder.appendingPathComponent("DMC film \(stamp.string(from: Date())).mov"))
        if recording { message = "Recording into \(folder.lastPathComponent)…" }
    }

    // MARK: Animations

    /// Loads a card's motion (the library's, or driven by one of its scripts) and plays it.
    func play(card: MotionCard, script: MotionCard.Script? = nil) {
        guard let session else { return }
        // A staged motion file: the shell reads it, the core loads it.
        if card.libraryIndex < 0, card.stagedIndex >= 0, card.stagedIndex < stagedMotions.count {
            loadMotion(url: stagedMotions[card.stagedIndex])
            activeCard = card.id
            return
        }
        guard card.libraryIndex >= 0 else { return }
        let report = script.map { session.loadScriptedMotion(script: $0.scriptIndex, motion: card.libraryIndex) }
            ?? session.loadLibraryMotion(card.libraryIndex)
        if !report.isEmpty { message = report }
        clock = dmc_playback_bind(session.handle)
        activeCard = card.id
        if !startMotion() { requestFrame() }
    }

    /// Plays one action of the archive's scripts.
    func playAction(_ row: MenuRow) {
        guard let session else { return }
        let report = session.loadAction(row.id)
        if !report.isEmpty { message = report }
        clock = dmc_playback_bind(session.handle)
        activeCard = nil
        if !startMotion() { requestFrame() }
    }

    /// A motion file the user picked onto the model.
    func loadMotion(url: URL) {
        guard let session else { return }
        let access = url.startAccessingSecurityScopedResource()
        defer { if access { url.stopAccessingSecurityScopedResource() } }
        guard let data = try? gameData(url) else {
            message = "Could not read \(url.lastPathComponent)."
            return
        }
        message = session.loadMotion(name: url.lastPathComponent, bytes: data)
        clock = dmc_playback_bind(session.handle)
        motionCards = session.motionCards(staged: stagedMotionNames)
        if !startMotion() { requestFrame() }
    }

    func togglePlaying() {
        if playing { stopMotion() } else { startMotion() }
    }

    /// To a frame of the motion, standing (the slider, a step).
    func seekMotion(to frame: Float) {
        guard clock.frame.isFinite else { return }
        if playing { stopMotion() }
        dmc_playback_seek(&clock, frame)
        showSubtitle()
        requestFrame()
    }

    /// Plays on from where it stands; one that ended plays from the start. False: no motion.
    @discardableResult
    private func startMotion() -> Bool {
        stopMotion()
        guard dmc_playback_start(&clock) else { return false }
        playing = true
        lastTick = Date()
        if let session { cutsceneAudio.play(session, frame: motionFrame) }
        playTimer = Timer.scheduledTimer(withTimeInterval: 1.0 / 60.0, repeats: true) { [weak self] _ in
            Task { @MainActor in self?.tick() }
        }
        return true
    }

    private func stopMotion() {
        dmc_playback_stop(&clock)
        playTimer?.invalidate()
        playTimer = nil
        playing = false
        cutsceneAudio.stop()
    }

    /// One step of the playing motion: the core's clock, as in every shell.
    private func tick() {
        guard playing else { return }
        let now = Date()
        let seconds = Float(now.timeIntervalSince(lastTick))
        lastTick = now
        // Settings → playback speed; the sound of a cutscene cannot be stretched here.
        let step = Int(dmc_playback_advance(&clock, seconds, settings.speed, false))
        if step & Int(DMC_PLAYBACK_SOUND_AGAIN) != 0, let session { cutsceneAudio.play(session, frame: motionFrame) }
        if step & Int(DMC_PLAYBACK_ENDED) != 0 { stopMotion() }
        showSubtitle()
        requestFrame()
    }

    private func showSubtitle() {
        let shown = session?.subtitle()
        if shown != subtitle { subtitle = shown }
    }

    // MARK: Base room, effects, export

    @Published var roomName: String?
    /// The base room preset shown as chosen (1-5), republished when it or its room changes.
    @Published var roomPresetShown = 1
    /// The base room is drawn (Scene → Show base room), kept across launches.
    @Published var roomShown = UserDefaults.standard.object(forKey: "room.shown") as? Bool ?? true {
        didSet { UserDefaults.standard.set(roomShown, forKey: "room.shown"); requestFrame() }
    }
    /// The settings panel beside the view (the toolbar's gear).
    @Published var settingsShown = false
    /// The Info panel is open (beside the view).
    @Published var infoShown = false
    /// The textures panel beside the view, and its rows.
    @Published var texturesShown = false
    @Published var textureSlots: [TextureSlot] = []
    /// The common effect bank (static_effect.pac) and the folder it came from.
    @Published var commonEffectsName: String?
    var commonEffectsFolder: URL?
    @Published private(set) var effects: [MenuRow] = []
    /// Every action of the archive's scripts.
    @Published private(set) var scriptActions: [MenuRow] = []

    /// The five base rooms and what each keeps (RoomPresets.swift).
    let baseRooms = BaseRooms()

    func loadRoom(url: URL) { pickPart(0, url: url) }
    func clearRoom() { removePart(-1) }

    // MARK: Shell steps of the companion menu (ShellActions.swift)

    /// The file opened from disk: the source for adding PACs or MOD parts.
    var sourceFile: (name: String, data: Data)?
    /// What the core made of it: an assembled character, a stage, or the file itself.
    var sourceOpenedAs = OpenedAs.plain
    /// What is put on around the character: the core's (dmc_weave_*); here only the files' bytes, by handle.
    let weaver = Weaver()
    var worn: [String: Data] = [:]
    /// The opened file on disk (its folder holds the character's other PACs).
    var sourceURL: URL?
    /// The opened character's kit, with what is on.
    @Published var kit: [KitItem] = []
    /// The opened archive's in-game looks (dmc_variant_names) and the one shown.
    @Published var variants: [String] = []
    @Published var variantIndex = 0
    @Published var askTextureFormat = false
    @Published var partsShown: [PartInfo] = []
    @Published var diagnosticsText = ""
    @Published var diagnosticsTitle = "Diagnostics"
    /// The window of a phone as the camera (PhoneCamera.swift).
    @Published var phoneShown = false
    /// The screen shows the other device's picture; the camera follows the hand.
    @Published var looksThrough = false
    @Published var handHeld = false
    /// Which touch gestures are on (Gestures.swift).
    @Published var gesturesShown = false
    var phoneTimer: Timer?
    /// The last copy made for Blender (Blender.swift).
    @Published var blender: BlenderCopy?
    @Published var classEvents: [String] = []
    @Published var roomBroken = false
    /// Files staged beside the model, listed in Info.
    var staged: [(role: String, name: String)] = []
    /// Motion files staged beside the model: cards of the animation strip.
    var stagedMotions: [URL] = []
    var stagedMotionNames: [String] { stagedMotions.map(\.lastPathComponent) }

    // MARK: Crash report

    /// The last run's crash report, shown once at start.
    @Published var crashReport: String?

    // MARK: Collision

    /// Hitboxes: nil off, -1 every attack, else the attack shown.
    @Published private(set) var hitboxAttack: Int?
    @Published private(set) var attackIDs: [Int] = []
    @Published var collisionReport: CollisionReport?
    var canShowHitboxes: Bool { session?.state.contains(.canShowHitboxes) ?? false }
    var canShowStageCollision: Bool {
        (session?.stageCollisionSources ?? 0) > 0 || (roomName != nil && dmc_room_collision_source_count() > 0)
    }

    /// The character collision roles shown: nil off, else DMC_COLLISION_* bits
    /// (hit: the attacks' hitboxes; hurt + push: the body).
    @Published private(set) var collisionRoles: UInt32?
    /// The entries of the shown roles, listed on the left while collision is on.
    @Published private(set) var collisionEntries: [CollisionEntry] = []
    static let hitRoles = UInt32(DMC_COLLISION_HIT)
    static let bodyRoles = UInt32(DMC_COLLISION_HURT) | UInt32(DMC_COLLISION_PUSH)

    /// Shows `attack`'s entries (-1: all of the shown roles), or hides them (nil).
    func showHitboxes(_ attack: Int?) {
        guard let session else { return }
        hitboxAttack = attack
        if let attack {
            if collisionRoles == nil {
                collisionRoles = 7
                _ = session.selectCollisionRoles(7)
                attackIDs = session.attackIDs()
            }
            let label = session.selectAttack(attack)
            message = "Collision: \(label)"
            // The core's account of what is shown sits beside the view, and its
            // entries are listed on the left.
            collisionReport = session.collisionReport(attack: true)
            collisionEntries = collisionReport.map(CollisionEntry.parse) ?? []
        } else {
            collisionRoles = nil
            collisionEntries = []
            message = "Collision off"
            if collisionReport?.title == "Character collision" { collisionReport = nil }
        }
        requestFrame()
    }

    /// What is shown, as the core's steps count it (spider/tool_bar.h).
    var hitboxView: Int32 {
        guard let roles = collisionRoles else { return DMC_HITBOXES_HIDDEN }
        return roles == Self.bodyRoles ? DMC_HITBOXES_BODY : Int32(hitboxAttack ?? -1)
    }

    /// The attacks' hitboxes: every one, each in turn, off. The core's step.
    func cycleHitboxes() {
        guard let session, canShowHitboxes else { return }
        var view = hitboxView
        let text = takeString(dmc_next_hitboxes(session.handle, &view)) ?? ""
        showStep(view, text)
    }

    /// The body: where the character is struck and what bumps. On, or off.
    func toggleBodyCollision() {
        guard let session, canShowHitboxes else { return }
        var view = hitboxView
        let text = takeString(dmc_toggle_body_collision(session.handle, &view)) ?? ""
        showStep(view, text)
    }

    private func showStep(_ view: Int32, _ text: String) {
        if view == DMC_HITBOXES_HIDDEN {
            showHitboxes(nil)
        } else if let session {
            collisionRoles = view == DMC_HITBOXES_BODY ? Self.bodyRoles : Self.hitRoles
            attackIDs = session.attackIDs()
            hitboxAttack = view >= 0 ? Int(view) : -1
            collisionReport = session.collisionReport(attack: true)
            collisionEntries = collisionReport.map(CollisionEntry.parse) ?? []
            requestFrame()
        }
        message = text
    }

    // MARK: Shadows (the button over Settings, for the file open)

    @Published private var shadowsHere: Bool?
    var shadowsShown: Bool { shadowsHere ?? settings.shadows }

    // MARK: Meshes and bones (the Android W and bone buttons)

    /// The bar's switches that are on, as render flags.
    @Published private var switches: UInt32 = 0
    func switched(_ flag: UInt32) -> Bool { switches & flag != 0 }
    private var photoTask: Task<Void, Never>?

    /// A switch of the bar (DMC_TOOL_*): the core turns it and says the line.
    func pressSwitch(_ tool: Int) {
        guard let session else { return }
        var flags = switches | (shadowsShown ? RenderFlag.shadows : 0)
        let line = (takeString(dmc_press_switch(session.handle, Int32(tool), &flags)) ?? "")
        if line.isEmpty { return }
        if tool == Int(DMC_TOOL_SHADOWS) { shadowsHere = flags & RenderFlag.shadows != 0 }
        // The base room's collision brings the room with it.
        if flags & RenderFlag.room != 0, !roomShown { roomShown = true }
        switches = flags & ~(RenderFlag.shadows | RenderFlag.room)
        message = line
        requestFrame()
    }

    func showCollisionReport(attack: Bool) {
        collisionReport = session?.collisionReport(attack: attack)
        if collisionReport == nil { message = "No collision to report." }
    }

    // MARK: Sounds

    @Published private(set) var sounds: [MenuRow] = []
    /// A sound of the file or the room plays.
    @Published private(set) var soundOn = false
    private lazy var soundPlayer: SoundPlayer = {
        let player = SoundPlayer()
        player.ended = { [weak self] in self?.soundOn = false }
        return player
    }()
    /// The base room's four archives (RoomParts.swift) and its sound bank's sounds.
    @Published var roomParts: [RoomPart] = []
    @Published var roomSounds: [MenuRow] = []
    /// The opened stage's own sounds (slot 1); `roomSounds` are the base room's.
    @Published var stageSounds: [MenuRow] = []
    /// The game folder (GameFolder.swift): where missing archives are looked for, and its rooms.
    @Published var gameFolder: URL? = ViewerModel.storedGameFolder()
    @Published var libraryGroups: [GameLibrary.Group] = []
    var library: GameLibrary?
    var gameFiles: [URL] = []
    /// NBZ volumes opened by themselves in this run.
    var openedVolumes: [URL] = []
    /// The list of every file of the library, by the words typed (FileSearch.swift).
    @Published var searchShown = false
    /// The bytes of the open file and what each of them is.
    @Published var bytesShown = false
    var chosenFromList: URL?
    var nearFolder: URL?

    /// One sound of the base room's sound bank (snd_rNNN.pac), played like a file's.
    func playRoomSound(_ row: MenuRow, slot: Int = 0) {
        var pcm = dmc_room_sound_pcm(Int32(slot), Int32(row.id))
        defer { dmc_pcm_free(&pcm) }
        let text = pcm.message.map { String(cString: $0) } ?? ""
        guard pcm.sample_count > 0, let samples = pcm.samples else {
            message = text.isEmpty ? "This sound could not be decoded." : text
            return
        }
        soundOn = true
        let sound = Array(UnsafeBufferPointer(start: samples, count: pcm.sample_count))
        soundPlayer.play(samples: sound, rate: pcm.sample_rate)
        filmSound?.play(sound, rate: pcm.sample_rate)
        if !text.isEmpty { message = text }
    }

    func playSound(_ row: MenuRow) {
        guard let session else { return }
        let pcm = session.soundPCM(row.id)
        if pcm.samples.isEmpty {
            message = pcm.message.isEmpty ? "This sound could not be decoded." : pcm.message
            return
        }
        soundOn = true
        soundPlayer.play(samples: pcm.samples, rate: pcm.rate)
        filmSound?.play(pcm.samples, rate: pcm.rate)
        if !pcm.message.isEmpty { message = pcm.message }
    }

    func stopSound() {
        soundPlayer.stop()
        filmSound?.stop()
        soundOn = false
    }

    func playEffect(_ row: MenuRow) {
        guard let session else { return }
        let text = session.playEffect(row.id)
        if !text.isEmpty { message = text }
        requestFrame()
    }

    /// Saves the stage's export picture, or else the view as it is now, as PNG.
    func exportPNG(to url: URL) {
        let picture = session?.exportPicture().flatMap(Self.cgImage) ?? image
        guard let picture,
              let destination = CGImageDestinationCreateWithURL(url as CFURL, "public.png" as CFString, 1, nil) else {
            message = "Nothing to export."
            return
        }
        CGImageDestinationAddImage(destination, picture, nil)
        message = CGImageDestinationFinalize(destination)
            ? "Saved \(url.lastPathComponent) (\(picture.width) × \(picture.height))."
            : "Could not write \(url.lastPathComponent)."
    }

    // MARK: Long press, configurations, marker cards

    @Published var markerCard: MarkerCardInfo?

    /// The view's long press at `point` (view points): a marker's card, a joint, or the core's note.
    /// True: a scrub of the motion begins (only where `scrub` offers it).
    @discardableResult
    func hold(at point: CGPoint, scrub: Bool = false) -> Bool {
        guard let session, !isPicture else { return false }
        let (width, height) = frameSize()
        let x = Float(point.x / max(1, viewSize.width)) * Float(width)
        let y = Float(point.y / max(1, viewSize.height)) * Float(height)
        let outcome = session.hold(width: width, height: height, camera: camera, flags: viewFlags,
                                   x: x, y: y, scrub: scrub && motionFrame.isFinite)
        handle(outcome)
        return outcome.step == Int32(DMC_STEP_START_SCRUB.rawValue)
    }

    func loadStageConfig(url: URL) {
        let slot = session.map { dmc_stage_slot($0.handle) } ?? 0
        if slot == 0 { return pickPart(2, url: url) }
        let access = url.startAccessingSecurityScopedResource()
        defer { if access { url.stopAccessingSecurityScopedResource() } }
        guard let data = try? gameData(url) else {
            message = "Could not read \(url.lastPathComponent)."
            return
        }
        handle(ReaderCore.loadStageConfig(name: url.lastPathComponent, bytes: data, slot: Int(slot)))
        refreshAfterChange()
    }

    /// A cutscene's .ogg the user picked.
    func loadCutsceneSound(url: URL) {
        guard let session else { return }
        let access = url.startAccessingSecurityScopedResource()
        defer { if access { url.stopAccessingSecurityScopedResource() } }
        guard let data = try? gameData(url) else {
            message = "Could not read \(url.lastPathComponent)."
            return
        }
        var result = data.withUnsafeBytes { raw in
            dmc_cutscene_sound_load(session.handle, url.lastPathComponent, raw.bindMemory(to: UInt8.self).baseAddress, raw.count)
        }
        defer { dmc_outcome_free(&result) }
        message = String(cString: result.message)
        // The new sound joins the cutscene where it stands.
        let (frame, was) = (motionFrame, playing)
        clock = dmc_playback_bind(session.handle)
        dmc_playback_seek(&clock, frame)
        if was { startMotion() }
    }

    func runCard(button: MenuRow) {
        guard let card = markerCard else { return }
        markerCard = nil
        handle(ReaderCore.runCardAction(marker: card.marker, id: button.id))
    }

    /// The one platform step the core leaves to the shell.
    func handle(_ outcome: Outcome) {
        if !outcome.message.isEmpty { message = outcome.message }
        if let opened = outcome.opened, let session {
            stack.append(session)
            show(opened)
            return
        }
        switch outcome.step {
        case Int32(DMC_STEP_SHOW_MARKER_CARD.rawValue):
            markerCard = ReaderCore.markerCard(Int(outcome.marker))
        case Int32(DMC_STEP_RESET_VIEW.rawValue):
            resetCamera()
        case Int32(DMC_STEP_PICK_STAGE_CONFIG.rawValue):
            OpenPanel.choose { [weak self] in self?.loadStageConfig(url: $0) }
        case Int32(DMC_STEP_PICK_CUTSCENE_SOUND.rawValue):
            OpenPanel.choose { [weak self] in self?.loadCutsceneSound(url: $0) }
        default:
            requestFrame()
        }
    }

    // MARK: Photo camera and fly mode

    /// What the view shows now, for the screen, the pictures and the film alike.
    var viewFlags: UInt32 {
        var flags = settings.renderFlags
        guard let session else { return flags }
        let flat = session.state.contains(.uvMapView)
        if flat { flags = RenderFlag.uvLayout } else if shadowsShown { flags |= RenderFlag.shadows }
        if hitboxAttack != nil { flags |= RenderFlag.collision }
        flags |= switches
        // The base room is drawn around the model only when the shell asks
        // (Android's setRoomVisible); without it a loaded room stayed unseen.
        if roomName != nil, roomShown, !flat { flags |= RenderFlag.room }
        return flags
    }

    /// dmc_picture_run.format.
    private enum PhotoFormat { static let png: Int32 = 0, jpeg: Int32 = 1, webp: Int32 = 2, raw: Int32 = 3, rawAndJpeg: Int32 = 4 }

    /// The photo camera's picture as its settings say: PNG, JPEG, RAW or both,
    /// after the self-timer, one or a burst. `raw`: a RAW whatever the format is.
    func takePhoto(raw: Bool = false) {
        guard session != nil, !isPicture, photoTask == nil else { return }
        let (width, height) = frameSize()
        let begun = dmc_picture_begin(Int32(width), Int32(height), raw)
        askSave(suffix: " photo" + String(cString: dmc_picture_extension(begun.format)), types: []) { url in
            photoTask = Task { @MainActor [weak self] in
                // The self-timer's count and the shots of a burst, as the core says.
                var run = begun
                var last: Date?
                while let self, self.session != nil, dmc_picture_running(&run) {
                    let now = Date()
                    var line: UnsafeMutablePointer<CChar>?
                    if dmc_picture_advance(&run, Float(now.timeIntervalSince(last ?? now)), &line) {
                        let name = (takeString(dmc_picture_file(url.lastPathComponent, run.taken)) ?? "")
                        let saved = self.shoot(to: url.deletingLastPathComponent().appendingPathComponent(name),
                                               format: run.format, quality: Int(run.quality))
                        self.message = (takeString(dmc_picture_line(&run, saved)) ?? "")
                    } else if line != nil {
                        self.message = (takeString(line) ?? "")
                    }
                    last = now
                    try? await Task.sleep(nanoseconds: 40_000_000)
                }
                self?.photoTask = nil
            }
        }
    }

    private func shoot(to url: URL, format: Int32, quality: Int) -> String {
        guard let session else { return "Nothing to take a picture of." }
        let name = url.lastPathComponent
        let (width, height) = frameSize()
        if format >= PhotoFormat.raw {
            FileManager.default.createFile(atPath: url.path, contents: nil)
            guard let file = try? FileHandle(forWritingTo: url) else { return "Could not write \(name)." }
            defer { try? file.close() }
            if format == PhotoFormat.raw {
                return session.captureDNG(viewWidth: width, viewHeight: height, camera: camera, flags: viewFlags,
                                          motionFrame: motionFrame, fd: file.fileDescriptor)
                    ? "Saved \(name)." : "The camera took no RAW picture of this view."
            }
            guard let developed = session.captureDNGDeveloped(viewWidth: width, viewHeight: height, camera: camera, flags: viewFlags,
                                                              motionFrame: motionFrame, fd: file.fileDescriptor)
            else { return "The camera took no RAW picture of this view." }
            return "Saved \(name). " + write(developed, to: url.deletingPathExtension().appendingPathExtension("jpg"), jpeg: quality)
        }
        guard let photo = session.capturePhoto(viewWidth: width, viewHeight: height, camera: camera, flags: viewFlags,
                                               motionFrame: motionFrame) else { return "The camera took no picture of this view." }
        if format == PhotoFormat.webp {
            return dmc_write_webp(url.path, photo.pixels, Int32(photo.width), Int32(photo.height))
                ? "Saved \(name) (\(photo.width) × \(photo.height))." : "Could not write \(name)."
        }
        return write(photo, to: url, jpeg: format == PhotoFormat.jpeg ? quality : nil)
    }

    private func write(_ image: RGBAImage, to url: URL, jpeg quality: Int?) -> String {
        let type = quality == nil ? "public.png" : "public.jpeg"
        guard let picture = Self.cgImage(image),
              let destination = CGImageDestinationCreateWithURL(url as CFURL, type as CFString, 1, nil) else {
            return "Could not write \(url.lastPathComponent)."
        }
        let options = quality.map { [kCGImageDestinationLossyCompressionQuality as String: Double($0) / 100] as CFDictionary }
        CGImageDestinationAddImage(destination, picture, options)
        return CGImageDestinationFinalize(destination)
            ? "Saved \(url.lastPathComponent) (\(picture.width) × \(picture.height))." : "Could not write \(url.lastPathComponent)."
    }

    // MARK: Camera settings and viewfinder

    let cameraRows = ReaderCore.cameraSettings()
    @Published var cameraChoices: [Int] = []
    private var viewfinder: Viewfinder? {
        get { frameShown.viewfinder }
        set { frameShown.viewfinder = newValue }
    }
    @Published private(set) var dials: [(key: Int, title: String, value: String)] = []
    /// The frame size the viewfinder was laid out for (pixels).
    private(set) var finderFrameSize = CGSize(width: 1, height: 1)

    func loadCameraChoices() {
        let stored = UserDefaults.standard.dictionary(forKey: "camera") as? [String: Int] ?? [:]
        cameraChoices = cameraRows.map { stored[$0.id] ?? $0.start }
        ReaderCore.setCameraChoices(cameraChoices)
        refreshFinder()
    }

    func setCamera(_ row: CameraSettingRow, option: Int) {
        guard let index = cameraRows.firstIndex(of: row) else { return }
        if cameraChoices.count != cameraRows.count { cameraChoices = cameraRows.map(\.start) }
        cameraChoices[index] = option
        var stored = UserDefaults.standard.dictionary(forKey: "camera") as? [String: Int] ?? [:]
        stored[row.id] = option
        // What changes with it (a camera's M dial sets the shutter, ...): the core's follow-up.
        var follow = dmc_camera_follow_up()
        if dmc_camera_follow_up_of(Int32(row.key), Int32(option), &follow) {
            for i in 0..<follow.count {
                let key = Int(follow.keys[i])
                if let other = cameraRows.firstIndex(where: { $0.key == key }) {
                    cameraChoices[other] = Int(follow.options[i])
                    stored[cameraRows[other].id] = Int(follow.options[i])
                }
            }
            if let text = follow.message.map({ String(cString: $0) }), !text.isEmpty { message = text }
            dmc_camera_follow_up_free(&follow)
        }
        UserDefaults.standard.set(stored, forKey: "camera")
        ReaderCore.setCameraChoices(cameraChoices)
        refreshFinder()
        requestFrame()
    }

    /// The viewfinder and the dials, when the camera mode is on.
    func refreshFinder() {
        guard let session, !isPicture, dmc_camera_mode() else {
            if viewfinder != nil { viewfinder = nil }
            if !dials.isEmpty { dials = [] }
            return
        }
        let (width, height) = frameSize()
        finderFrameSize = CGSize(width: width, height: height)
        // Only real changes are published.
        let finder = session.viewfinder(width: width, height: height, zoom: camera.zoom, recording: recording, seconds: 0)
        if finder != viewfinder { viewfinder = finder }
        let next = ReaderCore.cameraDials()
        if !next.elementsEqual(dials, by: { $0.key == $1.key && $0.title == $1.title && $0.value == $1.value }) {
            dials = next
        }
    }

    private let recorder = ViewRecorder()
    private var recordingID = 0
    /// The film's sound while one is recorded (dmc_film_sound_*).
    private var filmSound: FilmSound?
    @Published private(set) var recording = false

    /// Starts or stops a video of the view (the core's frames, AVAssetWriter's file).
    func toggleRecording(to url: URL? = nil) {
        if recording {
            recorder.stop { [weak self] text in self?.message = text }
            filmSound = nil
            recording = false
            return
        }
        guard let session, let url else { return }
        let (width, height) = frameSize()
        let track = FilmSound()
        let error = recorder.start(url: url, viewWidth: width, viewHeight: height, frame: { [weak self] rgba, capacity in
            guard let self else { return false }
            return session.videoFrame(viewWidth: width, viewHeight: height, camera: self.camera,
                                      flags: self.viewFlags, motionFrame: self.motionFrame,
                                      rgba: rgba, capacity: capacity)
        }, sound: { [weak self] frames in
            track.read(session, frame: self?.motionFrame ?? .nan, playing: self?.playing ?? false, frames: frames)
        })
        filmSound = error == nil ? track : nil
        if let error { message = error } else { recording = true; message = "Recording… (Camera menu → Stop recording)" }
        // The camera's own limit (Camera settings → video).
        let limit = dmc_camera_plan_of(true, Int32(width), Int32(height)).limit_seconds
        recordingID += 1
        guard error == nil, limit > 0 else { return }
        let id = recordingID
        Task { @MainActor [weak self] in
            try? await Task.sleep(nanoseconds: UInt64(limit) * 1_000_000_000)
            if let self, self.recording, self.recordingID == id { self.toggleRecording() }
        }
    }

    @Published private(set) var flying = false
    private var flyTimer: Timer?
    private var flyKeys = Set<String>()
    /// The two sticks on a touch screen, -120..120 each way; nil: let go.
    var flyMove: (Float, Float)?
    var flyLook: (Float, Float)?
    private var flyLast = Date()

    func toggleFly() {
        guard let session else { return }
        if flying {
            flyTimer?.invalidate()
            flyTimer = nil
            session.flyLeave(yaw: camera.yaw, pitch: camera.pitch)
            flying = false
            // The orbit turns about where the flight looked: the pan is spent.
            camera.panX = 0
            camera.panY = 0
            camera.dolly = 0
            requestFrame()
            return
        }
        let (width, height) = frameSize()
        guard session.flyEnter(width: width, height: height, camera: camera, flags: viewFlags) else {
            message = "This view has no eye to fly from."
            return
        }
        flying = true
        flyLast = Date()
        #if os(iOS)
        message = "Fly: the left stick moves, the right one looks; the airplane leaves."
        #else
        message = "Fly: W A S D move, arrow keys look, F leaves."
        #endif
        flyTimer = Timer.scheduledTimer(withTimeInterval: 1.0 / 60.0, repeats: true) { [weak self] _ in
            Task { @MainActor in self?.flyStep() }
        }
    }

    /// Keys held while flying (a lowercase letter, or "up"/"down"/"left"/"right").
    func flyKey(_ key: String, down: Bool) {
        if down { flyKeys.insert(key) } else { flyKeys.remove(key) }
    }

    /// The keys as the two on-screen sticks Android has: pixels from the stick's base.
    private func flyStep() {
        guard flying, let session else { return }
        let now = Date()
        let dt = Float(min(0.1, now.timeIntervalSince(flyLast)))
        flyLast = now
        let reach: Float = 120
        func stick(_ left: String, _ right: String, _ up: String, _ down: String) -> (Float, Float)? {
            let x: Float = (flyKeys.contains(right) ? reach : 0) - (flyKeys.contains(left) ? reach : 0)
            let y: Float = (flyKeys.contains(down) ? reach : 0) - (flyKeys.contains(up) ? reach : 0)
            return x == 0 && y == 0 ? nil : (x, y)
        }
        let step = session.flyTick(yaw: camera.yaw, pitch: camera.pitch, move: flyMove ?? stick("a", "d", "w", "s"),
                                   look: flyLook ?? stick("left", "right", "up", "down"), dt: dt)
        if step.yaw != camera.yaw || step.pitch != camera.pitch || !flyKeys.isEmpty || flyMove != nil || flyLook != nil {
            camera.yaw = step.yaw
            camera.pitch = step.pitch
        }
    }

    func refreshAfterChange() {
        guard let session else { return }
        let menu = session.companionRows(shellFacts())
        actions = menu.rows
        moreActions = menu.more
        effects = session.effectRows()
        scriptActions = session.actionRows()
        requestFrame()
    }

    // MARK: Actions

    /// A companion menu row chosen: the core runs it and says what is left to do.
    func run(action: MenuRow) {
        guard let session else { return }
        let outcome = session.runCompanionAction(action.id)
        if outcome.opened != nil { handle(outcome); return }
        handle(outcome)
        // The session may have changed (a part attached, a texture re-encoded): refresh what depends on it.
        let menu = session.companionRows(shellFacts())
        actions = menu.rows
        moreActions = menu.more
        motionCards = session.motionCards(staged: stagedMotionNames)
        requestFrame()
    }

    func requestFrame() {
        guard let session, !isPicture else { return }
        if dmc_camera_mode() || viewfinder != nil { refreshFinder() }
        if drawing {
            pending = true
            return
        }
        drawing = true
        generation += 1
        let request = generation
        let (width, height) = frameSize()
        let flags = viewFlags
        let camera = self.camera
        let motionFrame = self.motionFrame
        let window = presentLayer
        renderQueue.async { [weak self] in
            let frame = session.render(width: width, height: height, camera: camera, flags: flags,
                                       motionFrame: motionFrame, window: window)
            var shown = false
            var picture: CGImage?
            switch frame {
            case .pixels(let pixels): picture = Self.cgImage(pixels)
            case .shown: shown = true
            case nil: break
            }
            Task { @MainActor in
                guard let self else { return }
                self.drawing = false
                #if os(macOS)
                if frame != nil { PlayCheck.frames += 1 }
                #endif
                if request == self.generation, self.session === session {
                    // Published values change only when they differ: an
                    // equal assignment still rebuilds the views.
                    if shown {
                        if !self.shownDirectly { self.shownDirectly = true }
                    } else if let picture {
                        // The first picture takes the place of the thumbnails or the wait.
                        if self.image == nil { self.objectWillChange.send() }
                        self.image = picture
                        if self.shownDirectly { self.shownDirectly = false }
                    }
                    if frame == nil, self.image == nil, !self.shownDirectly {
                        self.message = self.children.isEmpty
                            ? "Nothing to draw in this file: see Info."
                            : "Pick one of its files to open it."
                    }
                }
                if self.pending {
                    self.pending = false
                    self.requestFrame()
                }
            }
        }
    }

    /// The files' thumbnails, a few at a time on the render queue, so a long
    /// list shows its first tiles at once. A newer list cancels an older one.
    private func loadThumbnails(of owner: ReaderSession) {
        thumbnailGeneration += 1
        let generation = thumbnailGeneration
        thumbnails = [:]
        let count = min(owner.childCount, 1024)
        guard count > 0, !isPicture else { return }
        renderQueue.async { [weak self] in
            var batch: [Int: CGImage] = [:]
            for index in 0..<count {
                if let preview = owner.childPreview(index), let image = Self.cgImage(preview) {
                    batch[index] = image
                }
                if batch.count >= 8 || index == count - 1 {
                    let ready = batch
                    batch = [:]
                    Task { @MainActor in
                        guard let self, self.thumbnailGeneration == generation else { return }
                        self.thumbnails.merge(ready) { _, new in new }
                    }
                }
            }
        }
    }

    /// Nothing to draw and no picture: the session is only its files or its Info.
    var drawsNothing: Bool { session != nil && image == nil && !shownDirectly && message != nil }

    /// The view's size in pixels, the longest side capped by the settings and
    /// each side within what the core draws (a thin view is scaled up from it).
    func frameSize() -> (Int, Int) {
        var width = max(1, viewSize.width * scale)
        var height = max(1, viewSize.height * scale)
        let longest = max(width, height)
        let cap = CGFloat(max(360, settings.maxSide))
        if longest > cap {
            width *= cap / longest
            height *= cap / longest
        }
        let side = { (value: CGFloat) in
            min(Int(DMC_RENDER_MAX_SIDE), max(Int(DMC_RENDER_MIN_SIDE), Int(value.rounded())))
        }
        return (side(width), side(height))
    }

    nonisolated private static func cgImage(_ image: RGBAImage) -> CGImage? {
        let data = Data(image.pixels) as CFData
        guard let provider = CGDataProvider(data: data) else { return nil }
        return CGImage(width: image.width, height: image.height, bitsPerComponent: 8, bitsPerPixel: 32,
                       bytesPerRow: image.width * 4, space: CGColorSpaceCreateDeviceRGB(),
                       bitmapInfo: CGBitmapInfo(rawValue: CGImageAlphaInfo.last.rawValue),
                       provider: provider, decode: nil, shouldInterpolate: true, intent: .defaultIntent)
    }
}

/// One entry of the character collision as the core's report lists it
/// ("attack 4: bone 3, sphere #4, radius 100.0" under its role heading).
struct CollisionEntry: Identifiable, Hashable {
    let id: Int
    let role: String
    let text: String

    /// One line for the list: "15 · bone 13 · sphere · r 20". The shape's
    /// number is left out when it is the entry's own, and whole sizes lose
    /// their ".0", so the radius fits the column; the full line is the tooltip.
    var short: String {
        var rest = text.drop(while: { $0 != ":" }).dropFirst().trimmingCharacters(in: .whitespaces)
        rest = rest.replacingOccurrences(of: " #\(id),", with: ",")
            .replacingOccurrences(of: ", radius ", with: " · r ")
            .replacingOccurrences(of: ", half size ", with: " · ½ ")
            .replacingOccurrences(of: ", ", with: " · ")
            .replacingOccurrences(of: #"(\d)\.0\b"#, with: "$1", options: .regularExpression)
        return "\(id) · \(rest)"
    }

    static func parse(_ report: CollisionReport) -> [CollisionEntry] {
        var out: [CollisionEntry] = []
        for group in report.groups {
            for line in group.lines.split(separator: "\n") {
                guard line.hasPrefix("attack "), let colon = line.firstIndex(of: ":"),
                      let id = Int(line[line.index(line.startIndex, offsetBy: 7)..<colon]) else { continue }
                out.append(CollisionEntry(id: id, role: group.heading, text: String(line)))
            }
        }
        return out
    }
}

struct ChildFile: Identifiable, Hashable {
    let index: Int
    let title: String
    var id: Int { index }
}

/// The core's Orb Weaver: what is put on around the opened character.
final class Weaver {
    let handle = dmc_weave_new()
    deinit { dmc_weave_free(handle) }
    var says: String { takeString(dmc_weave_says(handle)) ?? "" }
    var title: String { takeString(dmc_weave_title(handle)) ?? "" }
    var look: Int { Int(dmc_weave_look_now(handle)) }
    /// The files to assemble, the body first.
    var pacs: [(name: String, handle: String)] {
        ReaderSession.strings(dmc_weave_pacs(handle)).compactMap { line in
            let f = line.split(separator: "\t", maxSplits: 1, omittingEmptySubsequences: false).map(String.init)
            return f.count == 2 ? (f[0], f[1]) : nil
        }
    }
}

/// One PAC of a character's kit (dmc_weave_offer); `url` when it was found.
struct KitItem: Identifiable, Hashable {
    let title: String  // the group: "Weapons", "Motions by weapon", "Devil Trigger"
    let label: String
    let file: String
    let dt: Bool
    let on: Bool
    let url: URL?
    var id: String { title + file }
}
