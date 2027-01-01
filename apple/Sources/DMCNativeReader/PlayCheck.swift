#if os(macOS)
// apple/mac-check.sh: opens a file, plays its first motion and counts what a
// second of it costs. A playing motion must not rebuild the window.
import AppKit
import CDMCReader

@MainActor
enum PlayCheck {
    /// Frames shown, and how often the window's views were built.
    static var frames = 0
    static var windows = 0

    static func startIfAsked(_ model: ViewerModel) {
        let asked = ProcessInfo.processInfo.environment
        guard let path = asked["DMC_PLAY_CHECK"] else { return }
        if asked["DMC_PLAY_THROUGH"] == "picture" {
            var stored = model.stored
            stored["set.gpuPresent"] = model.settingRows.first { $0.key == "set.gpuPresent" }?.values.last ?? 0
            model.settings = ReaderCore.apply(stored: stored)
        }
        model.open(url: URL(fileURLWithPath: path))
        after(4) {
            guard let card = model.motionCards.first else { finish("no motion yet", 3) }
            model.play(card: card)
            after(2) {
                let frames = Self.frames, windows = Self.windows, cpu = clock(), start = Date()
                after(5) {
                    let seconds = Date().timeIntervalSince(start)
                    let line = String(format: "cards %d, %@: %.1f frames a second, window rebuilt %d times, processor %.0f%%",
                                      model.motionCards.count, model.shownDirectly ? "straight on the screen" : "through a picture",
                                      Double(Self.frames - frames) / seconds, Self.windows - windows,
                                      Double(clock() - cpu) / Double(CLOCKS_PER_SEC) / seconds * 100)
                    finish(line, !model.playing || Self.windows - windows > 5 ? 1 : Self.frames - frames < 10 ? 3 : 0)
                }
            }
        }
    }

    private static func after(_ seconds: Double, _ run: @escaping @MainActor () -> Void) {
        DispatchQueue.main.asyncAfter(deadline: .now() + seconds) { Task { @MainActor in run() } }
    }

    private static func finish(_ line: String, _ code: Int32) -> Never {
        print("PLAY CHECK " + line)
        fflush(stdout)
        exit(code)
    }
}
#endif
