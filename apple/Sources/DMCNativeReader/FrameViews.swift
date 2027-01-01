// What is drawn anew with every frame, each in a view of its own. The window
// watches ViewerModel; a frame that went through it rebuilt every menu, list
// and motion card 60 times a second, so a frame goes through ShownFrame.
import CDMCReader
import SwiftUI

@MainActor
final class ShownFrame: ObservableObject {
    /// The last frame, when it came back as pixels.
    @Published var image: CGImage?
    @Published var subtitle: Subtitle?
    @Published var viewfinder: Viewfinder?
}

struct FramePicture: View {
    @ObservedObject var frame: ShownFrame

    var body: some View {
        if let image = frame.image {
            Image(decorative: image, scale: 1)
                .resizable()
                .interpolation(.high)
                .aspectRatio(contentMode: .fit)
        }
    }
}

struct FinderView: View {
    @ObservedObject var frame: ShownFrame
    let model: ViewerModel
    let size: CGSize

    var body: some View {
        if let finder = frame.viewfinder { finderView(finder) }
    }

    /// The viewfinder the core lays out in frame pixels, scaled to the view.
    private func finderView(_ finder: Viewfinder) -> some View {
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
}

struct SubtitleView: View {
    @ObservedObject var frame: ShownFrame
    let size: CGSize

    var body: some View {
        if let subtitle = frame.subtitle, !subtitle.text.isEmpty { subtitleView(subtitle) }
    }

    /// A cutscene subtitle where and how the core lays it out (fractions of the view).
    private func subtitleView(_ s: Subtitle) -> some View {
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
}

/// The cards of the animation strip, made as they scroll into view (Dante has
/// over 150) and again only when the cards or the played one change.
struct MotionCards: View, Equatable {
    let model: ViewerModel
    let cards: [MotionCard]
    let active: Int?

    nonisolated static func == (a: MotionCards, b: MotionCards) -> Bool {
        a.active == b.active && a.cards == b.cards
    }

    var body: some View {
        ScrollView(.horizontal, showsIndicators: false) {
            LazyHStack(spacing: 6) {
                ForEach(cards) { card in
                    if card.separatorBefore { Divider().frame(height: 22) }
                    motionCardButton(card)
                }
            }
            .padding(.vertical, 6)
        }
    }

    @ViewBuilder
    private func motionCardButton(_ card: MotionCard) -> some View {
        let label = Text(card.stem.isEmpty ? card.name : card.stem)
            .font(.system(.caption, design: .monospaced))
            .padding(.horizontal, 8)
            .padding(.vertical, 4)
            .foregroundStyle(Color.white)
            .background(active == card.id ? Color.accentColor.opacity(0.75) : Color.grey(0.34),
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
}
