#pragma once

// Spider Orb Weaver: what is put on around one opened character (its weapons,
// motions, a Devil Trigger body, its look), the same for every shell.
//
// A change is woven first and fastened after: an operation only proposes the
// next set; the shell opens pacs() and assembles them, then answers with
// settle() when the scene stands or refuse() when it does not. A refused set
// leaves the one before it, so a menu never ticks what is not on the screen.
//
// The names and handles are the shell's; no file is read here. Every function
// may be called from any thread (offer() walks a library and is not for the
// one that draws).

#include <cstddef>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#include "dmcresource/spider/game_library.h"

namespace dmcresource::spider {

class OrbWeaver final {
public:
    struct Pac final {
        std::string name;
        std::string handle;
    };

    // Another character (an empty name: none). Whatever was put on is gone.
    void open(std::string_view name, std::string_view handle);

    // The character's kit out of the game's files, with what is on now; kept
    // for start(), whole() and toggle().
    std::vector<KitRow> offer(const GameLibrary& library, std::string_view near);

    // Each proposes a set; true: open pacs() and assemble them. False: nothing
    // to assemble, says() tells why when there is something to tell.
    bool start();                       // what the character starts with, unless something was put on already
    bool whole();                       // the whole kit, without a Devil Trigger body
    bool toggle(std::string_view file); // one PAC of the kit on or off
    bool add(std::string_view name, std::string_view handle);  // by hand; several in a row make one set
    bool look(int index);               // a row of looks()
    bool step_look(int by);             // round and round

    // The answer to the set proposed.
    void settle();
    void refuse(std::string_view unreadable = {});  // the file that could not be read, if one

    // In the order they are assembled, the body first: the proposed set while
    // there is one, else what is on.
    [[nodiscard]] std::vector<Pac> pacs() const;
    [[nodiscard]] int look() const;     // the proposed one while there is one
    [[nodiscard]] std::string title() const;
    [[nodiscard]] std::string says() const;  // about the last operation
    [[nodiscard]] std::vector<std::string> looks() const;

private:
    struct Set final {
        Pac body;  // a Devil Trigger body in the character's place; empty: the character
        std::vector<Pac> added;
        int look{};
    };
    [[nodiscard]] static bool has(const Set& set, std::string_view file) noexcept;
    [[nodiscard]] const Set& shown() const noexcept { return proposed_ ? next_ : now_; }
    bool propose(Set set);
    bool nothing(std::string why);

    mutable std::mutex lock_;
    Pac character_;
    std::vector<KitRow> kit_;
    std::vector<std::string> looks_;
    Set now_, next_;
    bool proposed_{};
    std::string says_;
};

}  // namespace dmcresource::spider
