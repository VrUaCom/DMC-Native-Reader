#pragma once

// The base room: the stage drawn around a model, one of five the user keeps
// and switches between. What each keeps, what is loaded with a room, what
// stays when another room comes and what a ✕ removed for good are decided
// here; a shell reads the files it is asked for and stores one text.

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "dmcresource/spider/game_library.h"

namespace dmcresource::spider {

enum class RoomPart : int { room = 0, effects = 1, config = 2, sounds = 3, count = 4 };

// "room", "effects", "config", "sounds": the roles of game_library.h too.
[[nodiscard]] std::string_view room_part_name(RoomPart part) noexcept;
// The archive loaded in the base room now; empty: none.
[[nodiscard]] std::string loaded_room_part(RoomPart part);

class BaseRooms final {
public:
    static constexpr int count = 5;

    // A file for the shell to read and hand to load().
    struct Step final {
        RoomPart part{};
        std::string file;
        std::string handle;  // the shell's; empty: the file was not found
    };
    struct Loaded final {
        bool ok{};
        std::string message;
        std::vector<Step> next;  // what comes with a room
    };

    // Everything that is kept, as text for the shell to store.
    [[nodiscard]] std::string text() const;
    // From that text; lines it does not know are skipped.
    void restore(std::string_view text);

    [[nodiscard]] int chosen() const noexcept { return chosen_ + 1; }  // 1..count
    bool choose(int number) noexcept;
    // The room's handle a number keeps; empty: none.
    [[nodiscard]] const std::string& room(int number) const noexcept;

    // Clears what is drawn and names what the chosen number keeps, the room
    // first. After the last one is loaded: stand().
    [[nodiscard]] std::vector<Step> start();
    // One archive. `keep`: the user picked it, so the number keeps it (a new
    // room starts over: its spawn point goes, and the parts that do not stay). A room's own effects,
    // configuration and sounds come back in `next`, but for those that stay,
    // were picked by hand or were removed.
    [[nodiscard]] Loaded load(RoomPart part, std::string_view name, std::string_view handle, std::string_view folder,
                              const std::uint8_t* bytes, std::size_t size, bool keep, const GameLibrary* library);
    // The ✕: the part goes, and stays away when this number is loaded again.
    void remove(RoomPart part);
    void clear();
    // The spawn point the model stands on; -1: the room's own spot.
    void set_spawn(int index) noexcept { slots_[index_()].spawn = index; }
    [[nodiscard]] int spawn() const noexcept { return slots_[index_()].spawn; }
    // Puts the model on the kept spawn point.
    void stand() const;

private:
    struct Kept final {
        bool set{};          // the user's own choice, or a removal
        std::string handle;  // empty with `set`: removed
    };
    struct Slot final {
        std::array<Kept, static_cast<std::size_t>(RoomPart::count)> parts;
        int spawn{-1};
    };
    [[nodiscard]] std::size_t index_() const noexcept { return static_cast<std::size_t>(chosen_); }

    std::array<Slot, static_cast<std::size_t>(count)> slots_;
    int chosen_{};
};

}  // namespace dmcresource::spider
