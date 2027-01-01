// Where the motion stands, and moving it by hand: what Android does with a
// long press and a drag, and the desktop shell with the line under its cards.
import CDMCReader
import SwiftUI

@MainActor
final class MotionPosition: ObservableObject {
    @Published private(set) var frame: Float = 0
    @Published private(set) var end: Float = 0

    func set(_ clock: dmc_playback) {
        let now = clock.frame.isFinite ? clock.frame : 0
        let last = clock.frame.isFinite ? max(0, clock.end) : 0
        if now != frame { frame = now }
        if last != end { end = last }
    }
}

struct MotionSlider: View {
    @ObservedObject var position: MotionPosition
    let seek: (Float) -> Void

    var body: some View {
        if position.end > 0 {
            HStack(spacing: 6) {
                Button { seek(position.frame.rounded() - 1) } label: { Image(systemName: "backward.frame.fill") }
                    .help("One frame back")
                Slider(value: Binding(get: { min(position.frame, position.end) }, set: { seek($0) }), in: 0...position.end)
                    .frame(minWidth: 70, idealWidth: 160, maxWidth: 220)
                Button { seek(position.frame.rounded() + 1) } label: { Image(systemName: "forward.frame.fill") }
                    .help("One frame on")
                // As wide as its longest text: the strip is not laid out again with every digit.
                Text("\(Int(position.end.rounded())) / \(Int(position.end.rounded()))")
                    .hidden()
                    .overlay(alignment: .trailing) { Text("\(Int(position.frame.rounded())) / \(Int(position.end.rounded()))") }
                    .font(.system(.caption, design: .monospaced))
                    .fixedSize()
            }
            .buttonStyle(.plain)
            .foregroundStyle(Color.white)
        }
    }
}
