#pragma once

// Tarantula's first jobs: every game file of a folder or an NBZ volume
// checked (preflight.h), and two such sets compared. Files are read one by
// one and not kept; nothing is written.

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include "dmcresource/spider/tarantula.h"

namespace dmcresource::spider::many_files {

struct File final {
    std::string name;  // inside the set, with '/': "GData.afs/pl000.pac"
    std::uint64_t size{};
    std::function<bool(std::vector<std::uint8_t>*, std::string* why)> read;
};

struct Set final {
    std::string name;  // the folder's or the volume's
    std::vector<File> files;  // by name
    std::size_t left_out{};   // names that are no game file's
    std::string error;        // why there is nothing
};

// A folder (and the volumes in it) or one volume; UTF-8.
[[nodiscard]] Set gather(std::string_view path);

enum class State : std::uint8_t { good, look, broken };

struct Row final {
    std::string name;
    State state{State::good};
    std::vector<std::string> said;
};
struct Checked final {
    bool stopped{};
    std::size_t total{}, good{}, look{}, broken{}, left_out{};
    std::vector<Row> rows;  // every file begun, by name
};
[[nodiscard]] Checked check(const Set& set, const tarantula::Control& control = {});
[[nodiscard]] std::string text(const Set& set, const Checked& checked);
[[nodiscard]] std::string json(const Set& set, const Checked& checked);

struct Compared final {
    bool stopped{};
    std::size_t same{}, changed{}, only_first{}, only_second{}, unread{};
    std::string text;
};
// Files are paired by name alone where a set has the name once, else by path.
[[nodiscard]] Compared compare(const Set& first, const Set& second, const tarantula::Control& control = {});

}  // namespace dmcresource::spider::many_files
