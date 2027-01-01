// Tarantula's engine (spider/tarantula.h) and its first jobs (many_files.h).
#undef NDEBUG
#include <cassert>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <vector>

#include "dmcresource/spider/many_files.h"
#include "dmcresource/spider/tarantula.h"

namespace fs = std::filesystem;
namespace many = dmcresource::spider::many_files;
namespace tarantula = dmcresource::spider::tarantula;
using Bytes = std::vector<std::uint8_t>;

namespace {

Bytes light(std::uint8_t mark = 0) {
    Bytes out(0x40);
    std::memcpy(out.data(), "LIG2", 4);
    out[0x30] = mark;
    return out;
}

Bytes pac(const std::vector<Bytes>& slots) {
    const auto put = [](Bytes& out, std::size_t at, std::size_t v) { for (int i = 0; i < 4; ++i) out[at + static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(v >> (8 * i)); };
    Bytes out(8U + slots.size() * 4U);
    std::memcpy(out.data(), "PAC", 4);
    put(out, 4, slots.size());
    for (std::size_t i = 0; i < slots.size(); ++i) {
        out.resize((out.size() + 15U) & ~std::size_t{15U});
        put(out, 8U + i * 4U, out.size());
        out.insert(out.end(), slots[i].begin(), slots[i].end());
    }
    return out;
}

void save(const fs::path& path, const Bytes& bytes) {
    fs::create_directories(path.parent_path());
    std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}

// One stored file in a ZIP with nothing in the way of extras.
Bytes volume(const std::string& name, const Bytes& file, bool damage) {
    std::uint32_t crc = 0xFFFFFFFFU;
    for (const auto b : file) {
        crc ^= b;
        for (int i = 0; i < 8; ++i) crc = crc >> 1U ^ (0xEDB88320U & (0U - (crc & 1U)));
    }
    crc = ~crc;
    Bytes out;
    const auto u16 = [&out](std::size_t v) { out.push_back(static_cast<std::uint8_t>(v)); out.push_back(static_cast<std::uint8_t>(v >> 8U)); };
    const auto u32 = [&](std::size_t v) { u16(v & 0xFFFFU); u16(v >> 16U); };
    const auto about = [&] { u16(0); u16(0); u16(0); u16(0x21); u32(crc); u32(file.size()); u32(file.size()); u16(name.size()); u16(0); };
    u32(0x04034B50U); u16(20); about();
    out.insert(out.end(), name.begin(), name.end());
    out.insert(out.end(), file.begin(), file.end());
    if (damage) out.back() ^= 1U;
    const auto directory = out.size();
    u32(0x02014B50U); u16(20); u16(20); about(); u16(0); u16(0); u16(0); u32(0); u32(0);
    out.insert(out.end(), name.begin(), name.end());
    const auto size = out.size() - directory;
    u32(0x06054B50U); u16(0); u16(0); u16(1); u16(1); u32(size); u32(directory); u16(0);
    return out;
}

const many::Row& row(const many::Checked& checked, const std::string& name) {
    for (const auto& one : checked.rows)
        if (one.name == name) return one;
    std::cerr << "no row " << name << "\n";
    std::abort();
}

}  // namespace

int main() {
    // ---- the engine: every thing once, in order, a failure is a result ----
    for (const unsigned workers : {1U, 2U, 7U, 0U}) {
        std::size_t told = 0U;
        const auto run = tarantula::run<int>(
            200U, [](std::size_t i) { if (i % 50U == 7U) throw std::runtime_error("seven"); return static_cast<int>(i); },
            [](std::size_t i, std::string why) { assert(why == "seven"); return -static_cast<int>(i); },
            {[&](const tarantula::Progress& at) { ++told; assert(at.done == told && at.total == 200U); return true; }, workers});
        assert(!run.stopped && told == 200U && run.results.size() == 200U);
        for (std::size_t i = 0; i < 200U; ++i) assert(run.results[i] && *run.results[i] == (i % 50U == 7U ? -static_cast<int>(i) : static_cast<int>(i)));
    }
    {
        const auto run = tarantula::run<int>(100U, [](std::size_t) { return 1; }, [](std::size_t, std::string) { return 0; },
                                             {[](const tarantula::Progress& at) { return at.done < 5U; }, 1U});
        std::size_t begun = 0U;
        for (const auto& one : run.results) begun += one ? 1U : 0U;
        assert(run.stopped && begun == 5U && run.results[4] && !run.results[5]);
        assert(!tarantula::run<int>(0U, [](std::size_t) { return 1; }, [](std::size_t, std::string) { return 0; }).stopped);
        // Told to stop after the last one: it was not stopped.
        assert(!tarantula::run<int>(3U, [](std::size_t) { return 1; }, [](std::size_t, std::string) { return 0; }, {[](const auto& at) { return at.done < 3U; }, 1U}).stopped);
    }

    // ---- a folder, with a volume in it ----
    const fs::path root = fs::temp_directory_path() / "dmc_tarantula_test";
    std::error_code ignored;
    fs::remove_all(root, ignored);
    const fs::path one = root / "one", two = root / "two";
    auto torn = pac({light(), light()});
    torn[12] = 0xFF, torn[13] = 0xFF;  // slot 1 starts past the end
    save(one / "a.pac", pac({light(), light(1)}));
    save(one / "deep/b.PAC", torn);
    save(one / "deep/empty.pac", {});
    save(one / "notes.txt", {1, 2, 3});
    save(one / "DMC3-0.nbz", volume("GData.afs/c.pac", pac({light()}), false));
    save(one / "DMC3-1.nbz", volume("GData.afs/d.pac", pac({light()}), true));
    save(one / "DMC3-2.nbz", {1, 2, 3});
    const auto set = many::gather(one.string());
    const auto checked = many::check(set);
    std::cout << many::text(set, checked);
    assert(set.name == "one" && set.error.empty() && set.left_out == 1U && checked.total == 6U && checked.rows.size() == 6U);
    assert(row(checked, "a.pac").state == many::State::good && row(checked, "DMC3-0.nbz/GData.afs/c.pac").state == many::State::good);
    assert(row(checked, "deep/b.PAC").state == many::State::broken && row(checked, "deep/empty.pac").state == many::State::broken);
    assert(row(checked, "DMC3-1.nbz/GData.afs/d.pac").said.at(0).find("checksum") != std::string::npos);
    assert(row(checked, "DMC3-2.nbz").state == many::State::broken);
    assert(checked.good == 2U && checked.broken == 4U && checked.look == 0U);
    const auto as_json = many::json(set, checked);
    assert(as_json.find("\"broken\":4") != std::string::npos && as_json.find("\"name\":\"deep/b.PAC\",\"state\":\"broken\"") != std::string::npos);
    const auto early = many::check(set, {[](const auto&) { return false; }, 1U});
    assert(early.stopped && early.rows.size() == 1U && many::text(set, early).find("Stopped: 5 of 6") != std::string::npos);

    // ---- one volume by itself, and what is none ----
    assert(many::gather((one / "DMC3-0.nbz").string()).files.at(0).name == "GData.afs/c.pac");
    assert(!many::gather((root / "nothing").string()).error.empty() && !many::gather((one / "notes.txt").string()).error.empty());
    fs::create_directories(root / "bare");
    const auto bare = many::gather((root / "bare").string());
    assert(!bare.error.empty() && many::text(bare, many::check(bare)).find("Nothing was checked") != std::string::npos);

    // ---- two sets: by name, wherever the file is ----
    save(two / "other/A.pac", pac({light(), light(2)}));
    save(two / "c.pac", pac({light()}));
    save(two / "new.pac", pac({light()}));
    const auto against = many::gather(two.string());
    const auto found = many::compare(set, against);
    std::cout << found.text;
    assert(found.same == 1U && found.changed == 1U && found.only_second == 1U && found.only_first == 4U && found.unread == 0U);
    assert(found.text.find("other/A.pac\n  1 file inside differs, 0 gone, 0 new (slots 1)") != std::string::npos);
    // The same name twice in a set: by path, so nothing is paired by chance.
    save(two / "more/c.pac", pac({light(9)}));
    assert(many::compare(many::gather(two.string()), many::gather(two.string())).same == 4U);
    assert(many::compare(set, bare).unread == 1U);
    fs::remove_all(root, ignored);
    std::cout << "tarantula: ok\n";
}
