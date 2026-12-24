// The five base rooms every shell shares: what is kept, and as what text.
#include "dmcresource/spider/base_rooms.h"

#undef NDEBUG
#include <cassert>
#include <iostream>

using namespace dmcresource::spider;

int main() {
    BaseRooms rooms;
    assert(rooms.chosen() == 1 && rooms.start().empty() && rooms.text() == "chosen\t1\n");
    rooms.restore("chosen\t3\n1\troom\t/a/st001.pac\n1\tspawn\t2\n3\troom\t/b/100%25 st200.pac\n3\teffects\t/b/own.pac\n3\tconfig\t\n"
                  "9\troom\t/no\nnonsense\n2\troom\t\n3\tspawn\tx\n");
    assert(rooms.chosen() == 3 && rooms.room(1) == "/a/st001.pac" && rooms.room(3) == "/b/100% st200.pac");
    assert(rooms.room(2).empty() && rooms.room(0).empty() && rooms.room(6).empty() && rooms.spawn() == -1);

    // The room first, then what was picked by hand; a removed part is not asked for.
    const auto steps = rooms.start();
    assert(steps.size() == 2U && steps[0].part == RoomPart::room && steps[1].part == RoomPart::effects && steps[1].handle == "/b/own.pac");
    BaseRooms again;
    again.restore(rooms.text());
    assert(again.text() == rooms.text());

    assert(!rooms.choose(3) && !rooms.choose(0) && !rooms.choose(6) && rooms.choose(1) && rooms.spawn() == 2);
    rooms.remove(RoomPart::config);
    assert(rooms.spawn() == -1);
    rooms.set_spawn(2);
    rooms.remove(RoomPart::sounds);
    assert(rooms.text().find("1\tsounds\t\n") != std::string::npos);
    rooms.remove(RoomPart::room);
    assert(rooms.room(1).empty() && rooms.spawn() == -1 && rooms.text().find("1\tsounds\t\n") != std::string::npos);
    rooms.clear();
    assert(rooms.text().find("1\t") == std::string::npos && rooms.text().find("3\troom") != std::string::npos);

    // What is no archive is refused, and nothing is kept of it.
    const std::uint8_t junk[16]{};
    for (const RoomPart part : {RoomPart::room, RoomPart::effects, RoomPart::config, RoomPart::sounds}) {
        const auto loaded = rooms.load(part, "junk.pac", "/junk.pac", "/", junk, sizeof junk, true, nullptr);
        assert(!loaded.ok && !loaded.message.empty() && loaded.next.empty());
        assert(!rooms.load(part, "none.pac", "/none.pac", "/", nullptr, 0U, true, nullptr).ok);
        assert(loaded_room_part(part).empty());
    }
    assert(rooms.text().find("1\t") == std::string::npos);
    rooms.stand();
    std::cout << "base rooms: ok\n";
}
