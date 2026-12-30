// Writing a handoff, finding a computer's Blender and starting it (blender.h).

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <system_error>
#include <vector>

#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif
#if defined(__ANDROID__) || (defined(TARGET_OS_IPHONE) && TARGET_OS_IPHONE)
#define DMC_NO_BLENDER 1
#elif defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
#include <thread>
extern char** environ;
#endif

#include "dmcresource/spider/blender.h"

namespace dmcresource::spider::blender {
namespace {

namespace fs = std::filesystem;

constexpr const char* kResult = "blender_result.txt";
constexpr const char* kScriptFile = "open_in_blender.py";

fs::path from_utf8(const std::string& text) { return fs::path{std::u8string{reinterpret_cast<const char8_t*>(text.data()), text.size()}}; }
[[maybe_unused]] std::string utf8(const fs::path& path) {
    const auto text = path.u8string();
    return {reinterpret_cast<const char*>(text.data()), text.size()};
}

#if !defined(DMC_NO_BLENDER)
#if defined(_WIN32)
constexpr const char* kProgram = "blender.exe";
#else
constexpr const char* kProgram = "blender";
#endif

bool is_program(const fs::path& path) {
    std::error_code error;
    if (path.empty() || !fs::is_regular_file(path, error)) return false;
#if defined(_WIN32)
    return true;
#else
    return ::access(path.c_str(), X_OK) == 0;
#endif
}

// The program in a folder or a Mac application the user pointed at.
fs::path program_in(const fs::path& chosen) {
    if (is_program(chosen)) return chosen;
    for (const fs::path& at : {chosen / kProgram, chosen / "Contents" / "MacOS" / "Blender", chosen / "Blender.app" / "Contents" / "MacOS" / "Blender"})
        if (is_program(at)) return at;
    return {};
}

// "Blender 4.10" after "Blender 4.9".
bool newer(const fs::path& a, const fs::path& b) {
    const auto numbers = [](const fs::path& path) {
        std::vector<int> out;
        bool inside = false;
        for (const char c : utf8(path.filename())) {
            if (c >= '0' && c <= '9') {
                if (!inside) out.push_back(0);
                if (out.back() < 100000) out.back() = out.back() * 10 + (c - '0');
                inside = true;
            } else inside = false;
        }
        return out;
    };
    return numbers(a) > numbers(b);
}

fs::path newest_in(const fs::path& folder) {
    std::vector<fs::path> found;
    std::error_code error;
    if (!folder.empty())
        for (fs::directory_iterator at(folder, fs::directory_options::skip_permission_denied, error), end; !error && at != end; at.increment(error)) {
            const std::string name = utf8(at->path().filename());
            if (name.starts_with("Blender") || name.starts_with("blender")) found.push_back(at->path());
        }
    std::ranges::sort(found, newer);
    for (const auto& one : found) if (fs::path program = program_in(one); !program.empty()) return program;
    return {};
}

#if defined(_WIN32)
fs::path variable(const wchar_t* name) { const wchar_t* value = _wgetenv(name); return value != nullptr ? fs::path{value} : fs::path{}; }
#else
fs::path variable(const char* name) { const char* value = std::getenv(name); return value != nullptr ? fs::path{value} : fs::path{}; }
#endif
#endif

}  // namespace

bool write(const Handoff& handoff, const fs::path& folder, std::string* error) {
    const auto fail = [error](std::string why) { if (error != nullptr) *error = std::move(why); return false; };
    if (handoff.files.empty()) return fail(handoff.message);
    std::error_code problem;
    fs::create_directories(folder, problem);
    if (problem) return fail("The folder for Blender could not be made: " + problem.message());
    fs::remove(folder / kResult, problem);
    for (const File& file : handoff.files) {
        std::ofstream out(folder / from_utf8(file.name), std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(file.bytes.data()), static_cast<std::streamsize>(file.bytes.size()));
        out.close();
        if (!out) return fail("Could not write " + file.name + ".");
    }
    return true;
}

#if defined(DMC_NO_BLENDER)

fs::path find(const fs::path&) { return {}; }
bool open(const fs::path&, const fs::path&, std::string* error, bool) {
    if (error != nullptr) *error = "Blender does not run on this device.";
    return false;
}

#else

fs::path find(const fs::path& chosen) {
    if (fs::path at = chosen.empty() ? fs::path{} : program_in(chosen); !at.empty()) return at;
#if defined(_WIN32)
    for (const wchar_t* name : {L"ProgramFiles", L"ProgramW6432", L"ProgramFiles(x86)", L"LOCALAPPDATA"}) {
        const fs::path base = variable(name);
        if (base.empty()) continue;
        if (fs::path at = newest_in(base / "Blender Foundation"); !at.empty()) return at;
        if (fs::path at = program_in(base / "Steam" / "steamapps" / "common" / "Blender"); !at.empty()) return at;
        if (fs::path at = newest_in(base / "Programs"); !at.empty()) return at;
    }
#else
    const fs::path home = variable("HOME");
#if defined(__APPLE__)
    if (fs::path at = newest_in("/Applications"); !at.empty()) return at;
    if (!home.empty()) if (fs::path at = newest_in(home / "Applications"); !at.empty()) return at;
#endif
    const std::string paths = variable("PATH").string() + ":/usr/local/bin:/usr/bin:/snap/bin:/opt/homebrew/bin";
    for (std::size_t from = 0; from <= paths.size();) {
        const std::size_t end = std::min(paths.find(':', from), paths.size());
        if (end > from && paths[from] == '/') if (const fs::path at = fs::path{paths.substr(from, end - from)} / kProgram; is_program(at)) return at;
        from = end + 1U;
    }
    if (fs::path at = newest_in("/opt"); !at.empty()) return at;
    if (!home.empty()) if (fs::path at = newest_in(home); !at.empty()) return at;
#endif
    return {};
}

bool open(const fs::path& program, const fs::path& given, std::string* error, bool window) {
    const auto fail = [error](std::string why) { if (error != nullptr) *error = std::move(why); return false; };
    std::error_code problem;
    // Whole paths: Blender is started in that folder, where a short one leads elsewhere.
    const fs::path folder = fs::absolute(given, problem);
    if (problem) return fail("The folder for Blender is not there: " + problem.message());
    const fs::path script = folder / kScriptFile;
    if (!is_program(program)) return fail("Blender was not found.");
    if (!fs::is_regular_file(script, problem)) return fail("The files for Blender are missing.");
#if defined(_WIN32)
    // Neither path can hold a quotation mark on Windows, and neither ends in a backslash.
    std::wstring line = L"\"" + program.wstring() + (window ? L"\"" : L"\" --background") + L" --python-exit-code 1 --python \"" + script.wstring() + L"\"";
    STARTUPINFOW start{};
    start.cb = sizeof start;
    PROCESS_INFORMATION made{};
    if (::CreateProcessW(program.c_str(), line.data(), nullptr, nullptr, FALSE, CREATE_NEW_PROCESS_GROUP | CREATE_NO_WINDOW, nullptr, folder.c_str(), &start, &made) == 0)
        return fail("Blender did not start (error " + std::to_string(::GetLastError()) + ").");
    ::CloseHandle(made.hThread);
    ::CloseHandle(made.hProcess);
    return true;
#else
    std::string name = program.string(), stop = "--python-exit-code", one = "1", run = "--python", file = script.string();
    std::string hidden = "--background";
    char* const words[] = {name.data(), stop.data(), one.data(), run.data(), file.data(), window ? nullptr : hidden.data(), nullptr};
    posix_spawn_file_actions_t actions;
    ::posix_spawn_file_actions_init(&actions);
    ::posix_spawn_file_actions_addopen(&actions, 0, "/dev/null", O_RDONLY, 0);
    const std::string log = (folder / "blender_log.txt").string();
    ::posix_spawn_file_actions_addopen(&actions, 1, log.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
    ::posix_spawn_file_actions_adddup2(&actions, 1, 2);
    posix_spawnattr_t attributes;
    ::posix_spawnattr_init(&attributes);
    // Closing the Reader leaves Blender open.
    ::posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETPGROUP);
    ::posix_spawnattr_setpgroup(&attributes, 0);
    pid_t child = 0;
    const int result = ::posix_spawn(&child, name.c_str(), &actions, &attributes, words, environ);
    ::posix_spawnattr_destroy(&attributes);
    ::posix_spawn_file_actions_destroy(&actions);
    if (result != 0) return fail("Blender did not start: " + std::error_code(result, std::generic_category()).message() + ".");
    std::thread([child] { int status = 0; (void)::waitpid(child, &status, 0); }).detach();
    return true;
#endif
}

#endif

std::string result(const fs::path& folder) {
    std::ifstream in(folder / kResult, std::ios::binary);
    std::string line;
    if (in) std::getline(in, line);
    while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
    if (line.starts_with("ok: ")) return line.substr(4);
    return line.starts_with("failed: ") ? line.substr(8) : line;
}

}  // namespace dmcresource::spider::blender
