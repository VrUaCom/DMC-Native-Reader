#pragma once

// What an open session holds, as plain lines for a reader that wants numbers:
// the joints of the pose shown, what happens along a motion and at which
// frame, and which files of an archive belong together. Nothing is guessed:
// what no file and no known code gives is said to be missing.

#include <cstddef>
#include <string>
#include <string_view>

namespace dmcresource {
struct Session;
}

namespace dmcresource::session_tables {

// One line a joint whose name or number has one of the words (all for none),
// at most `most`: number, name, parent, place, turn in the world and against
// the parent. Empty: the session has no joints.
[[nodiscard]] std::string joints(const Session& session, std::string_view words, std::size_t most);

// Row-vector rotation of a matrix as turns about X, then Y, then Z, in degrees.
struct Turns final { float x{}, y{}, z{}; };
[[nodiscard]] Turns turns_of(const float (&rows)[3][3]) noexcept;

// What the action scripts and the class's known code do along the motion
// `motion` of the archive's library. Empty: no such motion.
[[nodiscard]] std::string motion_events(const Session& session, std::size_t motion);

// The files this one belongs with: inside an archive, or of an archive's own
// files each with its parts. Empty: none are known.
[[nodiscard]] std::string related_files(const Session& session);

}  // namespace dmcresource::session_tables
