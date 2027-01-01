#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

// What the commands of the game's two small languages do: a mission's script
// (EventTbl, played by CEventTblInterpreter) and the fights of a stage (EST).
// Both are: u8 command, u8 argument count, two zero bytes, then the arguments.
namespace dmcresource::script_words {

struct Word final {
    std::string_view name;                         // empty: the game has no such command
    std::array<std::string_view, 6> arguments{};   // by place
    std::string_view meaning;
};

[[nodiscard]] Word mission(std::uint8_t command) noexcept;
[[nodiscard]] Word wave(std::uint8_t command) noexcept;

// "room 101, entrance 2"; an argument without a word by its number.
[[nodiscard]] std::string arguments(const Word& word, std::span<const std::int32_t> values);

}  // namespace dmcresource::script_words
