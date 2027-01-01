#include "dmcresource/spider/many_files.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <unordered_map>

#include "dmcresource/preflight.h"
#include "dmcresource/resource_limits.h"
#include "dmcresource/spider/game_volume.h"

namespace dmcresource::spider::many_files {
namespace fs = std::filesystem;
namespace {

constexpr int kDeepest = 12;
constexpr std::size_t kMost = 50000U;

std::string lower(std::string_view text) {
    std::string out{text};
    for (char& c : out)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return out;
}

std::string_view last_name(std::string_view path) noexcept { return path.substr(path.find_last_of('/') + 1U); }

std::string utf8(const fs::path& path) {
    const auto text = path.generic_u8string();
    return {text.begin(), text.end()};
}

fs::path native(std::string_view text) { return fs::path{std::u8string{text.begin(), text.end()}}; }

// By name only: a folder has pictures, notes and programs beside them.
bool game_file(std::string_view name) {
    static constexpr std::string_view kinds[]{".pac", ".mod", ".scm", ".ptx", ".mot", ".shw", ".hit", ".hits", ".efm", ".clt", ".tsc", ".evt", ".lig", ".dca", ".dds"};
    const auto low = lower(name);
    return std::ranges::any_of(kinds, [&](std::string_view kind) { return low.size() > kind.size() && low.ends_with(kind); });
}

bool read_loose(const fs::path& path, std::vector<std::uint8_t>* out, std::string* why) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    const auto size = in ? static_cast<std::streamoff>(in.tellg()) : -1;
    if (size < 0) return *why = "it could not be opened", false;
    if (static_cast<std::uint64_t>(size) > resource_limits::kMaxResourceBytes) return *why = "it is larger than the Reader takes", false;
    out->resize(static_cast<std::size_t>(size));
    in.seekg(0);
    if (size > 0 && !in.read(reinterpret_cast<char*>(out->data()), size)) return *why = "it could not be read to its end", false;
    return true;
}

// The files of one volume, under `at`.
std::string add_volume(const fs::path& path, const std::string& at, Set* out) {
    std::string why;
    const auto volume = volume::open(utf8(path), utf8(path.filename()), utf8(path.parent_path()), &why);
    if (volume == nullptr) return why.empty() ? "it could not be read" : why;
    for (const auto& member : volume->members) {
        if (out->files.size() >= kMost) return "more files than are looked at";
        if (!game_file(member.path)) {
            ++out->left_out;
            continue;
        }
        // The volume is held as long as a file of it may be asked for.
        out->files.push_back({at + member.path, member.size, [volume, inside = volume::path_of(*volume, member)](std::vector<std::uint8_t>* bytes, std::string* said) {
            return volume::read(inside, bytes, said);
        }});
    }
    return {};
}

std::string count(std::size_t n, const char* one, const char* many) { return std::to_string(n) + " " + (n == 1U ? one : many); }

Row look_at(const File& file) {
    Row row;
    row.name = file.name;
    const auto say = [&row](State state, std::string text) {
        row.state = std::max(row.state, state);
        row.said.push_back(std::move(text));
    };
    std::vector<std::uint8_t> bytes;
    std::string why;
    if (!file.read(&bytes, &why)) {
        say(State::broken, why);
        return row;
    }
    const auto receipt = preflight::receive("file", last_name(file.name), bytes);
    if (receipt == nullptr) {
        say(State::broken, "the check itself failed");
        return row;
    }
    for (const auto& finding : receipt->health.findings) {
        say(finding.level == file_health::Level::problem ? State::broken : State::look, finding.title + ". " + finding.detail);
    }
    for (const auto& slot : receipt->slots)
        if (slot.state == preflight::SlotRoute::State::broken) say(State::broken, slot.path + "  " + slot.reason);
    for (const auto& remark : receipt->remarks) say(remark.broken ? State::broken : State::look, remark.text);
    return row;
}

}  // namespace

Set gather(std::string_view text) {
    Set out;
    try {
        const fs::path path = native(text);
        std::error_code error;
        out.name = utf8(path.has_filename() ? path.filename() : path.parent_path().filename());
        if (fs::is_regular_file(path, error)) {
            if (!volume::is_volume(out.name)) out.error = "it is neither a folder nor an NBZ volume";
            else out.error = add_volume(path, {}, &out);
        } else if (fs::is_directory(path, error)) {
            fs::recursive_directory_iterator at{path, fs::directory_options::skip_permission_denied, error};
            for (const fs::recursive_directory_iterator end; !error && at != end && out.files.size() < kMost; at.increment(error)) {
                std::error_code ignored;
                if (at.depth() >= kDeepest) at.disable_recursion_pending();
                if (!at->is_regular_file(ignored)) continue;
                const auto name = utf8(at->path().lexically_relative(path));
                if (volume::is_volume(last_name(name))) {
                    if (const auto why = add_volume(at->path(), name + "/", &out); !why.empty()) {
                        // A volume that cannot be read is one broken file, not the end.
                        out.files.push_back({name, 0U, [why](std::vector<std::uint8_t>*, std::string* said) { return *said = why, false; }});
                    }
                } else if (game_file(name)) {
                    out.files.push_back({name, at->file_size(ignored), [file = at->path()](std::vector<std::uint8_t>* bytes, std::string* why) { return read_loose(file, bytes, why); }});
                } else {
                    ++out.left_out;
                }
            }
            if (out.files.empty()) out.error = "there is no game file in it";
        } else {
            out.error = "there is no such folder or file";
        }
        std::ranges::sort(out.files, {}, &File::name);
    } catch (const std::exception& error) {
        out.error = error.what();
    }
    return out;
}

Checked check(const Set& set, const tarantula::Control& control) {
    auto run = tarantula::run<Row>(
        set.files.size(), [&](std::size_t i) { return look_at(set.files[i]); },
        [&](std::size_t i, std::string why) { return Row{set.files[i].name, State::broken, {"the check itself failed: " + why}}; }, control);
    Checked out;
    out.stopped = run.stopped;
    out.total = set.files.size();
    out.left_out = set.left_out;
    for (auto& row : run.results) {
        if (!row) continue;
        ++(row->state == State::good ? out.good : row->state == State::look ? out.look : out.broken);
        out.rows.push_back(std::move(*row));
    }
    return out;
}

std::string text(const Set& set, const Checked& checked) {
    std::string out = "CHECK OF " + set.name + "\n\n";
    if (!set.error.empty()) return out + "Nothing was checked: " + set.error + ".\n";
    out += count(checked.rows.size(), "file", "files") + ": " + std::to_string(checked.good) + " good, " + std::to_string(checked.look) + " worth a look, " +
           std::to_string(checked.broken) + " broken.\n";
    if (checked.stopped) out += "Stopped: " + std::to_string(checked.total - checked.rows.size()) + " of " + std::to_string(checked.total) + " were not begun.\n";
    if (checked.left_out > 0U) out += count(checked.left_out, "other file", "other files") + " by name no game file, left out.\n";
    for (const auto state : {State::broken, State::look}) {
        bool first = true;
        for (const auto& row : checked.rows) {
            if (row.state != state) continue;
            if (first) out += state == State::broken ? "\nBROKEN\n" : "\nWORTH A LOOK\n";
            first = false;
            out += row.name + "\n";
            for (std::size_t i = 0; i < row.said.size() && i < 6U; ++i) out += "  \xE2\x80\xA2 " + row.said[i] + "\n";
            if (row.said.size() > 6U) out += "  and " + std::to_string(row.said.size() - 6U) + " more\n";
        }
    }
    return out;
}

std::string json(const Set& set, const Checked& checked) {
    std::string out = "{\"schema\":\"dmc.check-all/1\",\"rules\":" + preflight::json_text(preflight::kRules) + ",\"set\":" + preflight::json_text(set.name) + ",\"error\":" + preflight::json_text(set.error) +
                      ",\"stopped\":" + (checked.stopped ? "true" : "false") + ",\"total\":" + std::to_string(checked.total) + ",\"good\":" + std::to_string(checked.good) +
                      ",\"look\":" + std::to_string(checked.look) + ",\"broken\":" + std::to_string(checked.broken) + ",\"left_out\":" + std::to_string(checked.left_out) +
                      ",\"files\":[";
    for (std::size_t i = 0; i < checked.rows.size(); ++i) {
        const auto& row = checked.rows[i];
        out += std::string{i == 0U ? "" : ","} + "\n{\"name\":" + preflight::json_text(row.name) + ",\"state\":" +
               (row.state == State::good ? "\"good\"" : row.state == State::look ? "\"look\"" : "\"broken\"") + ",\"said\":[";
        for (std::size_t k = 0; k < row.said.size(); ++k) out += (k == 0U ? "" : ",") + preflight::json_text(row.said[k]);
        out += "]}";
    }
    return out + "\n]}\n";
}

Compared compare(const Set& first, const Set& second, const tarantula::Control& control) {
    Compared out;
    out.text = "COMPARISON\n" + first.name + " \xE2\x86\x92 " + second.name + "\n";
    for (const Set* set : {&first, &second}) {
        if (set->error.empty()) continue;
        out.text += "\nNothing was compared: " + set->name + ": " + set->error + ".\n";
        ++out.unread;
        return out;
    }
    using Keys = std::map<std::string, const File*, std::less<>>;
    std::unordered_map<std::string, std::size_t> most;  // how often a name is in the set that has it more
    for (const Set* set : {&first, &second}) {
        std::unordered_map<std::string, std::size_t> here;
        for (const auto& file : set->files) ++here[lower(last_name(file.name))];
        for (const auto& [name, n] : here) most[name] = std::max(most[name], n);
    }
    const auto keys = [&most](const Set& set) {
        Keys keys;
        for (const auto& file : set.files) {
            auto key = lower(last_name(file.name));
            if (most[key] > 1U) key = lower(file.name);
            keys.emplace(std::move(key), &file);
        }
        return keys;
    };
    const Keys was = keys(first), now = keys(second);
    std::vector<std::pair<const File*, const File*>> pairs;
    std::string gone, fresh;
    for (const auto& [key, file] : was) {
        if (const auto other = now.find(key); other != now.end()) pairs.emplace_back(file, other->second);
        else ++out.only_first, gone += file->name + "\n";
    }
    for (const auto& [key, file] : now)
        if (!was.contains(key)) ++out.only_second, fresh += file->name + "\n";

    struct Pair final { enum { same, changed, unread } state{same}; std::string said; };
    auto run = tarantula::run<Pair>(
        pairs.size(),
        [&](std::size_t i) -> Pair {
            std::vector<std::uint8_t> a, b;
            std::string why;
            if (!pairs[i].first->read(&a, &why)) return {Pair::unread, "the first: " + why};
            if (!pairs[i].second->read(&b, &why)) return {Pair::unread, "the second: " + why};
            if (a == b) return {};
            const auto one = preflight::receive("file", last_name(pairs[i].first->name), a), two = preflight::receive("file", last_name(pairs[i].second->name), b);
            if (one == nullptr || two == nullptr) return {Pair::unread, "the comparison itself failed"};
            return {Pair::changed, preflight::compare(*one, *two).brief};
        },
        [](std::size_t, std::string why) { return Pair{Pair::unread, "the comparison itself failed: " + why}; }, control);
    out.stopped = run.stopped;
    std::string changed, unread;
    for (std::size_t i = 0; i < pairs.size(); ++i) {
        const auto& pair = run.results[i];
        if (!pair) continue;
        if (pair->state == Pair::same) {
            ++out.same;
            continue;
        }
        const bool read = pair->state == Pair::changed;
        ++(read ? out.changed : out.unread);
        (read ? changed : unread) += pairs[i].second->name + "\n  " + pair->said + "\n";
    }
    out.text += "\n" + count(out.same, "file is", "files are") + " the same, " + count(out.changed, "differs", "differ") + ", " + std::to_string(out.only_first) + " only in the first, " +
                std::to_string(out.only_second) + " only in the second" + (out.unread > 0U ? ", " + std::to_string(out.unread) + " not read" : "") + ".\n";
    if (out.stopped) out.text += "Stopped before the end.\n";
    if (!unread.empty()) out.text += "\nNOT READ\n" + unread;
    if (!changed.empty()) out.text += "\nDIFFER\n" + changed;
    if (!gone.empty()) out.text += "\nONLY IN " + first.name + "\n" + gone;
    if (!fresh.empty()) out.text += "\nONLY IN " + second.name + "\n" + fresh;
    return out;
}

}  // namespace dmcresource::spider::many_files
