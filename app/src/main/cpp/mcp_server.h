// A Model Context Protocol server over the Reader: an AI program asks for the
// game's files in a folder and gets what the Reader knows of them, as text and
// pictures. Read only: it opens the files under that one folder and writes none.
#pragma once

#include <cstddef>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace dmc_mcp {

class Server final {
public:
    explicit Server(const std::filesystem::path& folder);
    ~Server();
    Server(const Server&) = delete;
    Server& operator=(const Server&) = delete;

    [[nodiscard]] std::size_t files() const noexcept;
    // One message (a line of JSON-RPC) and its answer, none for a notification.
    [[nodiscard]] std::optional<std::string> answer(std::string_view line);

private:
    struct State;
    std::unique_ptr<State> state_;
};

// Reads lines until the input ends.
int run(const std::filesystem::path& folder);

}  // namespace dmc_mcp
