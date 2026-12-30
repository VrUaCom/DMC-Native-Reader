// Which gestures of the touch screen are on (spider/touch.h). The list and its
// words are the core's.
import CDMCReader
import SwiftUI

enum Gestures {
    private static let key = "gestures"
    static var allowed: UInt32 {
        get { (UserDefaults.standard.object(forKey: key) as? Int).map { UInt32(truncatingIfNeeded: $0) } ?? UInt32(DMC_TOUCH_ALL) }
        set { UserDefaults.standard.set(Int(newValue), forKey: key) }
    }

    static func list() -> (always: String, rows: [MenuRow]) {
        guard let menu = dmc_gesture_menu() else { return ("", []) }
        defer { dmc_menu_free(menu) }
        let rows = (0..<dmc_menu_count(menu)).compactMap { index in
            dmc_menu_at(menu, index).map { MenuRow(id: Int($0.pointee.id), label: String(cString: $0.pointee.label), icon: "") }
        }
        return (dmc_menu_message(menu).map { String(cString: $0) } ?? "", rows)
    }
}

struct GesturesPanel: View {
    @Environment(\.closePanel) private var dismiss
    @State private var allowed = Gestures.allowed
    private let list = Gestures.list()

    var body: some View {
        ScrollView {
            VStack(alignment: .leading, spacing: 12) {
                Text("Gestures").font(.headline)
                Text(list.always).foregroundStyle(.secondary)
                ForEach(list.rows) { row in
                    let bit = UInt32(truncatingIfNeeded: row.id)
                    Toggle(row.label, isOn: Binding(
                        get: { allowed & bit != 0 },
                        set: { on in
                            allowed = on ? allowed | bit : allowed & ~bit
                            Gestures.allowed = allowed
                        }))
                }
                Button("Close") { dismiss() }.keyboardShortcut(.cancelAction)
            }
            .padding()
            .frame(maxWidth: .infinity, alignment: .topLeading)
        }
    }
}
