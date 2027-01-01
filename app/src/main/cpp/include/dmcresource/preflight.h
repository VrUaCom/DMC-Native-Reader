#pragma once

// Preflight (v2.0 V2-08): what can be said, before the game or the engine is
// started, about the exact bytes that were opened and the files that come with
// them. A report belongs to the SHA-256 of the file, of every companion, to
// the rules and to the profile: when one of them changes it is another report.
//
// Three verdicts are kept apart. `structure` is what this Reader checked.
// `engine` and `original_game` need a recorded run of the same bytes; the
// Reader has none, so it says UNKNOWN and never turns "reads well" into
// "works in the game".
//
// The file's slots are listed with the route each takes (v2.0 V2-03): which
// reader, and whether its contents or only a name said so.

#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "dmcresource/file_facts.h"
#include "dmcresource/file_health.h"

namespace dmcresource {
struct Session;
}

namespace dmcresource::preflight {

// Raise when a rule changes: a report of older rules no longer counts.
inline constexpr std::string_view kRules = "nr-preflight-2";
inline constexpr std::string_view kProfile = "dmc3-hd-pc/view";
inline constexpr std::string_view kSchema = "dmc.preflight/1";

struct SlotRoute final {
    enum class State : std::uint8_t { routed, unknown, empty, alias, broken };
    std::string path;         // slot chain in the archive: "12", "3/0"
    State state{State::routed};
    std::uint64_t offset{};   // in its archive (as stored)
    std::uint64_t size{};     // stored bytes
    bool compressed{};        // a zlib stream; the route is its contents'
    std::string route;        // the format's id ("MOD"), empty without one
    std::string reason;
    std::uint64_t digest{};   // of its contents, unpacked; 0 without any
    std::vector<Fact> facts;  // models, texture sets, pictures, motions
};

// One file as it was handed over: made when it is opened, because its bytes
// are not kept.
struct Receipt final {
    std::string role;   // "file", "added archive", "textures", "stage effects", ...
    std::string name;
    std::uint64_t size{};
    std::string sha256;
    std::string route;  // the file's own format id
    std::vector<Fact> facts;
    std::vector<Remark> remarks;  // of every file in it, its slot first
    bool recognized{};
    file_health::Report health;
    std::vector<SlotRoute> slots;
    bool slots_cut{};   // more than the list holds
};
[[nodiscard]] std::shared_ptr<const Receipt> receive(std::string_view role, std::string_view name,
                                                     std::span<const std::uint8_t> bytes) noexcept;

// The slots whose contents name no format, by what the reader of the whole
// archive made of them (a player's tables go by their slot).
[[nodiscard]] std::shared_ptr<const Receipt> placed(std::shared_ptr<const Receipt> file, const Session& session) noexcept;

// Two files as they were handed over, in words: the same bytes, or which
// slots differ and in what, which are only in one of them, and what is wrong
// with the second. For a file of the game and a changed copy of it.
struct Difference final {
    bool same_bytes{};
    std::size_t same{}, changed{}, only_first{}, only_second{};  // files (slots)
    std::string brief;  // one line, for a list of many files
    std::string text;
};
[[nodiscard]] Difference compare(const Receipt& first, const Receipt& second);
// What is open against a file's bytes, for the shells.
[[nodiscard]] std::string compare_with(const Session* session, std::string_view name, std::span<const std::uint8_t> bytes);

enum class Status : std::uint8_t { pass, fail, unknown };

struct Verdict final {
    Status status{Status::unknown};
    std::string operation;             // what the status is about
    std::vector<std::string> reasons;  // "[rule] text"
};

struct Report final {
    std::string key;  // SHA-256 over rules, profile and every file
    std::vector<std::shared_ptr<const Receipt>> files;  // the opened one first
    std::vector<std::string> missing;                   // companions not loaded
    Verdict structure, engine, original_game;
    std::string changed;  // what differs from this session's report before it
};

// The report of what is open now; remembers its files, so the next one can
// say what changed since.
[[nodiscard]] Report check(Session* session);

[[nodiscard]] std::string text(const Report& report);
// A value as JSON writes it, in its quotes.
[[nodiscard]] std::string json_text(std::string_view value);
[[nodiscard]] std::string json(const Report& report);
[[nodiscard]] std::string_view status_name(Status status) noexcept;

}  // namespace dmcresource::preflight
