#include "dmcresource/spider/game_volume.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <optional>
#include <span>
#include <unordered_map>
#include <unordered_set>

#include "dmcresource/slot_inflate.h"

#ifndef _WIN32
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace dmcresource::spider::volume {
namespace {

namespace fs = std::filesystem;

constexpr std::uint64_t kLargestMember = 512ULL << 20U;
constexpr std::size_t kMostMembers = 65'535;
constexpr std::string_view kPrefix = "nbz-";
constexpr std::size_t kIdSize = 20;  // "nbz-" and 16 digits
constexpr std::string_view kNote = "volume.txt";

char low(char c) noexcept { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }
std::string lowered(std::string_view text) {
    std::string out(text);
    std::ranges::transform(out, out.begin(), low);
    return out;
}

fs::path path_from(std::string_view utf8) { return fs::path{std::u8string(utf8.begin(), utf8.end())}; }
std::string text_of(const fs::path& path) {
    const auto text = path.generic_u8string();
    return {text.begin(), text.end()};
}

// ---- Reading at a place, whatever the shell has: a path or a descriptor.

class Source final {
public:
    Source() = default;
    Source(const Source&) = delete;
    Source& operator=(const Source&) = delete;
    ~Source() {
#ifndef _WIN32
        if (descriptor_ >= 0) ::close(descriptor_);
#endif
    }

    bool open(std::string_view path) {
#ifdef _WIN32
        // Held only while it is read: the game and the user's tools stay free to change it.
        path_ = path_from(path);
        std::error_code error;
        const auto size = fs::file_size(path_, error);
        if (error) return false;
        const auto time = fs::last_write_time(path_, error);
        size_ = size;
        time_ = error ? 0 : static_cast<std::int64_t>(time.time_since_epoch().count());
        return true;
#else
        return take(::open(std::string(path).c_str(), O_RDONLY | O_CLOEXEC));
#endif
    }

    bool open(int descriptor) {
#ifdef _WIN32
        (void)descriptor;
        return false;
#else
        return take(::fcntl(descriptor, F_DUPFD_CLOEXEC, 0));
#endif
    }

    [[nodiscard]] std::uint64_t size() const noexcept { return size_; }
    [[nodiscard]] std::int64_t time() const noexcept { return time_; }

    bool read(std::uint64_t at, std::span<std::uint8_t> out) const {
        if (at > size_ || out.size() > size_ - at) return false;
        if (out.empty()) return true;
#ifdef _WIN32
        std::ifstream in(path_, std::ios::binary);
        return in && in.seekg(static_cast<std::streamoff>(at)) &&
               in.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(out.size()));
#else
        while (!out.empty()) {
            const auto got = ::pread(descriptor_, out.data(), out.size(), static_cast<off_t>(at));
            if (got <= 0) return false;
            out = out.subspan(static_cast<std::size_t>(got));
            at += static_cast<std::uint64_t>(got);
        }
        return true;
#endif
    }

private:
#ifdef _WIN32
    fs::path path_;
#else
    bool take(int descriptor) {
        if (descriptor < 0) return false;
        descriptor_ = descriptor;
        struct stat about {};
        if (::fstat(descriptor, &about) != 0 || !S_ISREG(about.st_mode)) return false;
        size_ = static_cast<std::uint64_t>(about.st_size);
        time_ = static_cast<std::int64_t>(about.st_mtime);
        return true;
    }
    int descriptor_{-1};
#endif
    std::uint64_t size_{};
    std::int64_t time_{};
};

// ---- What is open. One lock for the table, one for bringing files.

struct Held final {
    std::shared_ptr<const Volume> volume;
    std::unique_ptr<Source> source;
    std::unordered_map<std::string, std::size_t> by_safe;  // small letters
};

std::mutex table_lock, fetch_lock;
std::map<std::string, std::shared_ptr<const Held>, std::less<>> table;  // by id
std::string cache;
std::uint64_t budget = 768ULL << 20U;

std::uint16_t u16(std::span<const std::uint8_t> b, std::size_t at) noexcept {
    return static_cast<std::uint16_t>(b[at] | (b[at + 1U] << 8U));
}
std::uint32_t u32(std::span<const std::uint8_t> b, std::size_t at) noexcept {
    return u16(b, at) | (static_cast<std::uint32_t>(u16(b, at + 2U)) << 16U);
}

std::uint32_t crc32(std::span<const std::uint8_t> bytes) noexcept {
    static const auto tables = [] {
        std::array<std::array<std::uint32_t, 256>, 8> t{};
        for (std::uint32_t i = 0; i < 256U; ++i) {
            std::uint32_t c = i;
            for (int bit = 0; bit < 8; ++bit) c = (c >> 1U) ^ (0xEDB88320U & (0U - (c & 1U)));
            t[0][i] = c;
        }
        for (std::size_t n = 1; n < 8U; ++n)
            for (std::size_t i = 0; i < 256U; ++i) t[n][i] = (t[n - 1U][i] >> 8U) ^ t[0][t[n - 1U][i] & 0xFFU];
        return t;
    }();
    std::uint32_t c = ~0U;
    std::size_t at = 0;
    for (; at + 8U <= bytes.size(); at += 8U) {
        const std::uint32_t a = c ^ u32(bytes, at), b = u32(bytes, at + 4U);
        c = tables[7][a & 0xFFU] ^ tables[6][(a >> 8U) & 0xFFU] ^ tables[5][(a >> 16U) & 0xFFU] ^ tables[4][a >> 24U] ^
            tables[3][b & 0xFFU] ^ tables[2][(b >> 8U) & 0xFFU] ^ tables[1][(b >> 16U) & 0xFFU] ^ tables[0][b >> 24U];
    }
    for (; at < bytes.size(); ++at) c = (c >> 8U) ^ tables[0][(c ^ bytes[at]) & 0xFFU];
    return ~c;
}

struct Fnv final {
    std::uint64_t value{14695981039346656037ULL};
    void add(std::span<const std::uint8_t> bytes) noexcept {
        for (const auto b : bytes) value = (value ^ b) * 1099511628211ULL;
    }
    void add(std::uint64_t number) noexcept {
        for (int i = 0; i < 8; ++i) value = (value ^ ((number >> (8 * i)) & 0xFFU)) * 1099511628211ULL;
    }
    [[nodiscard]] std::string hex() const {
        std::array<char, 17> text{};
        std::snprintf(text.data(), text.size(), "%016llx", static_cast<unsigned long long>(value));
        return text.data();
    }
};

// "a/b.pac" as a path no system refuses and that stays inside its folder.
std::string safe_path(std::string_view path) {
    std::string out;
    while (!path.empty()) {
        const std::size_t end = std::min(path.find('/'), path.size());
        std::string part(path.substr(0, end));
        path.remove_prefix(std::min(path.size(), end + 1U));
        if (part.empty() || part == ".") continue;
        for (char& c : part)
            if (static_cast<unsigned char>(c) < 32U || std::string_view{"<>:\"|?*\\"}.find(c) != std::string_view::npos) c = '_';
        if (part.find_first_not_of('.') == std::string::npos) part.assign(part.size(), '_');
        if (part.back() == '.' || part.back() == ' ') part.back() = '_';
        out += (out.empty() ? "" : "/") + part;
    }
    return out.empty() ? "_" : out;
}

constexpr std::string_view kBroken = "its directory is damaged";

// The end record, then every entry of the directory before it.
std::string read_directory(const Source& source, Volume& volume, Fnv& print) {
    constexpr std::size_t end_size = 22, entry_size = 46;
    volume.bytes = source.size();
    if (source.size() < end_size) return "it is empty or cut short";
    std::vector<std::uint8_t> tail(static_cast<std::size_t>(std::min<std::uint64_t>(source.size(), end_size + 65535U)));
    if (!source.read(source.size() - tail.size(), tail)) return "it could not be read";
    std::size_t end = tail.size() - end_size + 1U;
    while (end-- > 0U)
        if (u32(tail, end) == 0x06054B50U && end + end_size + u16(tail, end + 20U) == tail.size()) break;
    if (end >= tail.size()) return "it is not an NBZ volume (no ZIP directory at its end), or its download was cut short";
    const std::uint32_t size = u32(tail, end + 12U);
    const std::uint64_t end_at = source.size() - tail.size() + end;
    if (u16(tail, end + 4U) != 0U || u16(tail, end + 6U) != 0U) return "it is one part of a split archive";
    if (size == 0xFFFFFFFFU || u32(tail, end + 16U) == 0xFFFFFFFFU || u16(tail, end + 10U) == 0xFFFFU) return "it is a ZIP64 archive, which the game does not use";
    if (size > end_at) return std::string{kBroken};
    // Counted back from the end record, as the game does; the offset written there is not used.
    std::vector<std::uint8_t> directory(size);
    if (!source.read(end_at - size, directory)) return "its directory could not be read";
    print.add(directory);

    std::unordered_set<std::string> taken;
    const std::span<const std::uint8_t> all{directory};
    for (std::size_t at = 0; at < all.size();) {
        if (all.size() - at < entry_size || u32(all, at) != 0x02014B50U) return std::string{kBroken};
        const auto entry = all.subspan(at);
        const std::size_t name = u16(entry, 28U), whole = entry_size + name + u16(entry, 30U) + u16(entry, 32U);
        if (whole > entry.size()) return std::string{kBroken};
        at += whole;
        Member member;
        member.path.assign(entry.begin() + entry_size, entry.begin() + static_cast<std::ptrdiff_t>(entry_size + name));
        std::ranges::replace(member.path, '\\', '/');
        if (member.path.empty() || member.path.back() == '/') continue;
        member.flags = u16(entry, 8U);
        member.method = u16(entry, 10U);
        member.crc = u32(entry, 16U);
        member.stored = u32(entry, 20U);
        member.size = u32(entry, 24U);
        member.header = u32(entry, 42U);
        member.safe = safe_path(member.path);
        // The same name twice (or in other case): each keeps a place of its own.
        for (int n = 2; !taken.insert(lowered(member.safe)).second; ++n) member.safe = "copy " + std::to_string(n) + "/" + safe_path(member.path);
        volume.members.push_back(std::move(member));
        if (volume.members.size() > kMostMembers) return "it has more files than the Reader takes";
    }
    return {};
}

std::shared_ptr<const Volume> take(std::unique_ptr<Source> source, std::string_view place, std::string_view name, std::string_view folder,
                                   std::string* why) {
    Fnv print;
    print.add({reinterpret_cast<const std::uint8_t*>(place.data()), place.size()});
    print.add({reinterpret_cast<const std::uint8_t*>(name.data()), name.size()});
    print.add(source->size());
    print.add(static_cast<std::uint64_t>(source->time()));
    // By what is seen from outside, the volume is known without reading its directory again.
    static std::map<std::uint64_t, std::string> known;
    {
        const std::lock_guard lock{table_lock};
        if (const auto seen = known.find(print.value); seen != known.end())
            if (const auto held = table.find(seen->second); held != table.end()) return held->second->volume;
    }
    const std::uint64_t outside = print.value;
    auto volume = std::make_shared<Volume>();
    volume->name = name;
    volume->folder = folder;
    if (const std::string error = read_directory(*source, *volume, print); !error.empty()) {
        if (why != nullptr) *why = volume->name + ": " + error + ".";
        return nullptr;
    }
    volume->id = std::string{kPrefix} + print.hex();
    auto held = std::make_shared<Held>();
    held->by_safe.reserve(volume->members.size());
    for (std::size_t i = 0; i < volume->members.size(); ++i) held->by_safe.emplace(lowered(volume->members[i].safe), i);
    held->source = std::move(source);
    held->volume = volume;
    const std::lock_guard lock{table_lock};
    known[outside] = volume->id;
    table[volume->id] = std::move(held);
    return volume;
}

// "…/nbz-0123456789abcdef/GData.afs/st001.pac": the id and what follows it.
std::optional<std::pair<std::string, std::string>> split(std::string_view path) {
    std::string text(path);
    std::ranges::replace(text, '\\', '/');
    for (std::size_t at = text.find("/nbz-"); at != std::string::npos; at = text.find("/nbz-", at + 1U)) {
        const std::string_view rest = std::string_view{text}.substr(at + 1U);
        if (rest.size() > kIdSize + 1U && rest[kIdSize] == '/' &&
            rest.substr(kPrefix.size(), kIdSize - kPrefix.size()).find_first_not_of("0123456789abcdef") == std::string_view::npos)
            return std::pair{std::string{rest.substr(0, kIdSize)}, std::string{rest.substr(kIdSize + 1U)}};
    }
    return std::nullopt;
}

std::shared_ptr<const Held> held_by(const std::string& id) {
    const std::lock_guard lock{table_lock};
    const auto found = table.find(id);
    return found != table.end() ? found->second : nullptr;
}

// A path kept from another run (a base room): the volume is opened again from the note beside its files.
std::shared_ptr<const Held> held_for(const std::string& id, std::string_view path) {
    if (auto held = held_by(id)) return held;
    const std::string text = text_of(path_from(path));
    const std::size_t at = text.find("/" + id + "/");
    if (at == std::string::npos) return nullptr;
    std::ifstream in(path_from(text.substr(0, at + 1U + id.size())) / kNote, std::ios::binary);
    std::string place, name, folder;
    if (!in || !std::getline(in, place) || !std::getline(in, name) || !std::getline(in, folder)) return nullptr;
    (void)open(place, name, folder, nullptr);
    return held_by(id);
}

// The files used longest ago leave until `need` more bytes fit.
void make_room(const fs::path& root, std::uint64_t need) {
    struct File final {
        fs::file_time_type used;
        std::uint64_t size;
        fs::path path;
    };
    std::vector<File> files;
    std::uint64_t total = need;
    std::error_code error;
    for (fs::recursive_directory_iterator at{root, fs::directory_options::skip_permission_denied, error}, end; !error && at != end; at.increment(error)) {
        std::error_code ignored;
        if (!at->is_regular_file(ignored) || at->path().filename() == kNote) continue;
        const auto size = at->file_size(ignored);
        if (ignored) continue;
        files.push_back({at->last_write_time(ignored), size, at->path()});
        total += size;
    }
    if (total <= budget) return;
    std::ranges::sort(files, {}, &File::used);
    for (const File& file : files) {
        if (total <= budget) break;
        std::error_code ignored;
        if (fs::remove(file.path, ignored)) total -= file.size;
    }
}

// The bytes of one member; empty with the reason in `why`.
std::vector<std::uint8_t> member_bytes(const Source& source, const Member& member, std::string* why) {
    const auto fail = [&](std::string_view text) {
        *why = text;
        return std::vector<std::uint8_t>{};
    };
    if ((member.flags & 1U) != 0U) return fail("it is encrypted");
    if (member.method != 0U && member.method != 8U) return fail("it is packed in a way the game does not use");
    if (member.size > kLargestMember || member.stored > kLargestMember) return fail("it is larger than the Reader takes");
    std::array<std::uint8_t, 30> header{};
    if (!source.read(member.header, header) || u32(header, 0U) != 0x04034B50U || u16(header, 8U) != member.method)
        return fail("the volume changed or is damaged there");
    std::vector<std::uint8_t> stored(member.stored);
    if (!source.read(member.header + 30ULL + u16(header, 26U) + u16(header, 28U), stored)) return fail("the volume is cut short");
    if (member.method == 8U) {
        auto out = slot_inflate::inflate_deflate(stored, member.size);
        if (!out) return fail("its packed bytes are damaged");
        stored = std::move(*out);
    }
    if (stored.size() != member.size || crc32(stored) != member.crc) return fail("its bytes do not match the volume's checksum");
    return stored;
}

}  // namespace

bool is_volume(std::string_view name) noexcept {
    return name.size() > 4U && low(name[name.size() - 3U]) == 'n' && low(name[name.size() - 2U]) == 'b' && low(name.back()) == 'z' &&
           name[name.size() - 4U] == '.';
}

int game_number(std::string_view name) noexcept {
    constexpr std::string_view prefix = "dmc3-";
    if (!is_volume(name) || name.size() <= prefix.size() + 4U || name.size() > prefix.size() + 8U) return -1;
    if (!std::ranges::equal(name.substr(0, prefix.size()), prefix, {}, low)) return -1;
    const std::string_view digits = name.substr(prefix.size(), name.size() - prefix.size() - 4U);
    int number = -1;
    const auto read = std::from_chars(digits.data(), digits.data() + digits.size(), number);
    if (read.ec != std::errc{} || read.ptr != digits.data() + digits.size() || number < 0 || (digits.size() > 1U && digits.front() == '0')) return -1;
    return number;
}

void set_cache(std::string_view folder) {
    const std::lock_guard lock{table_lock};
    cache = text_of(path_from(folder));
    while (cache.size() > 1U && cache.back() == '/') cache.pop_back();
}

void set_budget(std::uint64_t bytes) noexcept { budget = bytes; }

std::shared_ptr<const Volume> open(std::string_view path, std::string_view name, std::string_view folder, std::string* why) {
    static std::map<std::string, std::string, std::less<>> opened;  // the id by path, under table_lock
    auto source = std::make_unique<Source>();
    if (!source->open(path)) {
#ifndef _WIN32
        // iOS lends a picked file for a moment; the volume opened then still reads.
        const std::lock_guard lock{table_lock};
        if (const auto id = opened.find(path); id != opened.end())
            if (const auto held = table.find(id->second); held != table.end()) return held->second->volume;
#endif
        if (why != nullptr) *why = std::string(name) + " could not be opened.";
        return nullptr;
    }
    auto volume = take(std::move(source), path, name, folder, why);
    if (!volume) return nullptr;
    std::string root;
    {
        const std::lock_guard lock{table_lock};
        root = cache;
        opened.insert_or_assign(std::string(path), volume->id);
    }
    if (!root.empty()) {
        const fs::path here = path_from(root) / volume->id;
        std::error_code error;
        fs::create_directories(here, error);
        if (!fs::exists(here / kNote, error)) std::ofstream(here / kNote, std::ios::binary) << path << '\n' << name << '\n' << folder << '\n';
    }
    return volume;
}

std::shared_ptr<const Volume> open_descriptor(int descriptor, std::string_view name, std::string_view folder, std::string* why) {
    auto source = std::make_unique<Source>();
    if (!source->open(descriptor)) {
        if (why != nullptr) *why = std::string(name) + " cannot be read in place: copy it to the device's own storage.";
        return nullptr;
    }
    return take(std::move(source), folder, name, folder, why);
}

std::string path_of(const Volume& volume, const Member& member) {
    const std::lock_guard lock{table_lock};
    return cache + "/" + volume.id + "/" + member.safe;
}

bool is_inside(std::string_view path) noexcept {
    try { return split(path).has_value(); } catch (...) { return false; }
}

std::string home(std::string_view path) {
    const std::string whole = std::string(path) + "/";
    const auto parts = split(whole);
    const auto held = parts ? held_for(parts->first, whole) : nullptr;
    return held != nullptr ? held->volume->folder : std::string{};
}

Origin origin(std::string_view path) {
    const auto parts = split(path);
    const auto held = parts ? held_for(parts->first, path) : nullptr;
    if (held == nullptr) return {};
    const auto found = held->by_safe.find(lowered(parts->second));
    if (found == held->by_safe.end()) return {};
    return {held->volume->name, held->volume->folder, held->volume->members[found->second].path};
}

bool read(std::string_view path, std::vector<std::uint8_t>* out, std::string* why) {
    const auto parts = split(path);
    const auto held = parts ? held_for(parts->first, path) : nullptr;
    const auto found = held != nullptr ? held->by_safe.find(lowered(parts->second)) : decltype(held->by_safe)::const_iterator{};
    std::string reason = "it is no volume's file";
    if (held != nullptr && found != held->by_safe.end()) {
        reason.clear();
        auto bytes = member_bytes(*held->source, held->volume->members[found->second], &reason);
        if (reason.empty() && out != nullptr) *out = std::move(bytes);
    }
    if (why != nullptr) *why = reason;
    return reason.empty();
}

bool verify(std::string_view path, std::string* why) { return read(path, nullptr, why); }

bool fetch(std::string_view path, std::string* why) {
    std::string reason;
    const auto fail = [&](std::string text) {
        if (why != nullptr) *why = std::move(text);
        return false;
    };
    const auto parts = split(path);
    if (!parts) return true;
    const std::lock_guard one{fetch_lock};
    const fs::path target = path_from(path);
    std::error_code error;
    const auto held = held_for(parts->first, path);
    if (held == nullptr) return fs::exists(target, error) || fail("The volume of " + parts->second + " is not open: open it, or its folder, again.");
    const auto found = held->by_safe.find(lowered(parts->second));
    if (found == held->by_safe.end()) return fail(held->volume->name + " has no " + parts->second + ".");
    const Member& member = held->volume->members[found->second];
    if (fs::is_regular_file(target, error) && fs::file_size(target, error) == member.size && !error) {
        fs::last_write_time(target, fs::file_time_type::clock::now(), error);  // used now
        return true;
    }
    const std::string title = member.path + " in " + held->volume->name + ": ";
    const auto bytes = member_bytes(*held->source, member, &reason);
    if (!reason.empty()) return fail(title + reason + ".");
    const std::string text = text_of(target);
    make_room(path_from(text.substr(0, text.find("/" + parts->first + "/"))), bytes.size());
    fs::create_directories(target.parent_path(), error);
    fs::path part = target;
    part += ".part";
    {
        std::ofstream out(part, std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        out.close();
        if (!out) {
            fs::remove(part, error);
            return fail(title + "there is no room to read it into.");
        }
    }
    fs::rename(part, target, error);
    if (error) {
        std::error_code ignored;
        fs::remove(part, ignored);
        return fail(title + "it could not be written to the cache.");
    }
    return true;
}

}  // namespace dmcresource::spider::volume
