// The shared desktop shell (desktop/app*.cpp) without a window: a host that
// answers dialogs from a queue and records what is shown and played.
// With a folder of the user's own game files as argument it also walks a
// character and a stage; without one only files made here are used.
#undef NDEBUG
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <fstream>
#include <future>
#include <iostream>
#include <thread>

#if defined(DMC_NATIVE_READER_GPU)
#include "dmcresource/view_gpu.h"
#include "gpu.h"
#endif
#include "../../main/cpp/desktop/app.h"
#include "dmcresource/view_gpu.h"
#include "../../main/cpp/desktop/png_io.h"

using namespace dmc_desktop;

namespace {

struct TestHost final : Host {
    explicit TestHost(fs::path folder) : root{std::move(folder)} {}
    void set_title(const std::string& text) override { title = text; }
    void present(const std::uint32_t*, int, int) override { ++frames; }
    void toggle_fullscreen() override {}
    void quit() override { quitted = true; }
    DialogResult open_files(const std::string&, bool, std::vector<fs::path>* out) override {
        if (!dialogs) return DialogResult::Unavailable;
        if (answers.empty()) return DialogResult::Cancelled;
        *out = {answers.front()};
        answers.pop_front();
        return DialogResult::Chosen;
    }
    DialogResult save_file(const std::string&, const std::string& name, fs::path* out) override {
        saved = root / from_utf8(name);
        if (forced_save) saved = *forced_save;
        *out = saved;
        return DialogResult::Chosen;
    }
    DialogResult pick_folder(const std::string&, fs::path* out) override { *out = folder_answer; return DialogResult::Chosen; }
    bool play(std::uint32_t r, std::uint32_t c, AudioSource source) override {
        rate = r;
        channels = c;
        std::vector<std::int16_t> block(1024U * c);
        played = source(block.data(), 1024);
        kept = std::move(source);
        return true;
    }
    void stop_audio() override { kept = nullptr; }
    fs::path config_dir() override { return root / "config"; }
    fs::path data_dir() override { fs::create_directories(root / "data"); return root / "data"; }
    fs::path pictures_dir() override { return root / "pictures"; }
    const char* platform_name() const override { return "test"; }
    bool draws_aside() const override { return aside; }
    bool aside{};

    fs::path root, saved, folder_answer;
    std::optional<fs::path> forced_save;
    std::string title;
    int frames{};
    bool quitted{}, dialogs{true};
    std::deque<fs::path> answers;
    std::uint32_t rate{}, channels{};
    std::size_t played{};
    AudioSource kept;
};

void put(std::vector<std::uint8_t>& b, std::size_t at, std::uint64_t value, int size) {
    for (int i = 0; i < size; ++i) b[at + static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(value >> (8 * i));
}
void put_f(std::vector<std::uint8_t>& b, std::size_t at, float value) {
    std::uint32_t raw = 0;
    std::memcpy(&raw, &value, 4);
    put(b, at, raw, 4);
}

// c_api_test's fixtures: one textureless triangle, and an archive in an archive.
std::vector<std::uint8_t> make_mod() {
    std::vector<std::uint8_t> b(0x240);
    std::memcpy(b.data(), "MOD ", 4);
    put_f(b, 0x04, 1.01F);
    b[0x10] = b[0x11] = 1;
    put(b, 0x20, 0x200, 8);
    b[0x40] = 1;
    put(b, 0x42, 3, 2);
    put(b, 0x48, 0x80, 8);
    const int heads[] = {3, 5, 1, 2, 3, 4};
    for (std::size_t i = 0; i < 6; ++i) put(b, 0x80 + i * 2, static_cast<std::uint64_t>(heads[i]), 2);
    put(b, 0x90, 0xD0, 8);
    put(b, 0x98, 0x100, 8);
    put(b, 0xA0, 0x130, 8);
    put(b, 0xA8, 0x140, 8);
    put(b, 0xB0, 0x150, 8);
    put(b, 0xC0, 0xE0, 8);
    put_f(b, 0xDC, 1.0F);
    put_f(b, 0xEC, 1.0F);
    for (std::size_t i = 0; i < 3; ++i) put_f(b, 0x100 + i * 12 + 8, 1.0F);
    put(b, 0x134, 4096, 2);
    put(b, 0x13A, 4096, 2);
    for (std::size_t i = 0; i < 3; ++i) put(b, 0x150 + i * 2, 0x1F, 2);
    put(b, 0x200, 0x10, 4);
    put(b, 0x204, 0x20, 4);
    put(b, 0x208, 0x30, 4);
    b[0x210] = 0xFF;
    return b;
}
std::vector<std::uint8_t> make_archive() {
    std::vector<std::uint8_t> dds(136), inner(152), outer(176);
    std::memcpy(dds.data(), "DDS ", 4);
    put(dds, 4, 124, 4); put(dds, 8, 0x000A1007U, 4); put(dds, 12, 4, 4); put(dds, 16, 4, 4); put(dds, 20, 8, 4);
    put(dds, 28, 1, 4); put(dds, 76, 32, 4); put(dds, 80, 4, 4); put(dds, 108, 0x1000, 4);
    std::memcpy(dds.data() + 84, "DXT1", 4);
    put(dds, 128, 0xF800, 2); put(dds, 130, 0x07E0, 2);
    std::memcpy(inner.data(), "PAC\0", 4);
    put(inner, 4, 1, 4); put(inner, 8, 16, 4);
    std::memcpy(inner.data() + 16, dds.data(), dds.size());
    std::memcpy(outer.data(), "PAC\0", 4);
    put(outer, 4, 2, 4); put(outer, 8, 16, 4); put(outer, 12, 168, 4);
    std::memcpy(outer.data() + 16, inner.data(), inner.size());
    for (std::size_t i = 0; i < 8; ++i) outer[168 + i] = static_cast<std::uint8_t>(9 - i);
    return outer;
}
void write(const fs::path& path, const std::vector<std::uint8_t>& bytes) {
    std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}
std::vector<char> slurp(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}
void shot(const App& app, const fs::path& path) {
    const Canvas& c = app.canvas();
    std::vector<std::uint8_t> rgba;
    for (int i = 0; i < c.width() * c.height(); ++i) {
        const std::uint32_t p = c.data()[i];
        rgba.insert(rgba.end(), {static_cast<std::uint8_t>(p >> 16U), static_cast<std::uint8_t>(p >> 8U), static_cast<std::uint8_t>(p), 255});
    }
    assert(png::SaveRgbaToPng(path, c.width(), c.height(), rgba.data()));
}
bool has_row(const App& app, std::string_view label) {
    for (const Row& row : app.panel_rows()) if (row.label == label) return true;
    return false;
}
std::string detail(const App& app, std::string_view label) {
    for (const Row& row : app.panel_rows()) if (row.label == label) return row.detail;
    return "<no row>";
}

// The opened stage lists its archives under the same names above the base room's.
std::string last_detail(const App& app, std::string_view label) {
    std::string out = "<no row>";
    for (const Row& row : app.panel_rows()) if (row.label == label) out = row.detail;
    return out;
}

void made_files(const fs::path& root) {
    const auto mod = make_mod();
    // A Cyrillic name with a space, as a user's folder may hold.
    const fs::path file = root / from_utf8("\xD0\x9C\xD0\xBE\xD0\xB4\xD0\xB5\xD0\xBB\xD1\x8C 1.mod");
    write(file, mod);
    write(root / "outer.pac", make_archive());
    // Two point lights and no more (light_scene.h).
    std::vector<std::uint8_t> lights(0x920);
    std::memcpy(lights.data(), "LIG2", 4);
    for (int i = 0; i < 2; ++i) {
        auto* record = lights.data() + 0x20 + i * 0x30;
        record[0] = 1U;
        const float place[]{i * 900.0F, 300.0F, 0.0F, 0.0F, 4.0e-6F};
        std::memcpy(record + 0x10, place, sizeof place);
        const std::uint16_t rgb[]{static_cast<std::uint16_t>(i == 0 ? 90 : 20), 60U, static_cast<std::uint16_t>(i == 0 ? 20 : 90)};
        std::memcpy(record + 0x24, rgb, sizeof rgb);
    }
    write(root / "lights.lig", lights);
    write(root / "bad.bin", {});
    TestHost host{root};
    {
        App app{host, 1100, 700};
        assert(app.tick(0.016F) && host.frames == 1);
        assert(!app.tick(0.016F));  // nothing changed: nothing drawn
        app.open(root / "missing.pac");
        assert(!app.has_session() && app.message().starts_with("Could not read"));
        app.open(root / "bad.bin");
        assert(!app.has_session() && !app.message().empty());

        // A model grows by parts: the second MOD added joins the first two; what is no MOD changes nothing.
        app.open(file);
        const auto add_part = [&](const fs::path& part) {
            host.answers = {part};
            if (!has_row(app, "Add .MOD part(s)")) app.press("Model");
            if (!has_row(app, "Add .MOD part(s)")) app.press("Model");  // it was open and is closed now
            return app.choose("Add .MOD part(s)");
        };
        assert(add_part(file) && add_part(file));
        assert(std::ranges::count_if(app.panel_rows(), [](const Row& row) { return row.kind == Row::Kind::Heading; }) == 3);
        const std::string three = app.title();
        assert(add_part(root / "outer.pac") && app.title() == three && app.message().starts_with("Only MOD"));

        app.open(file);
        assert(app.has_session());
        app.tick(0.016F);
        const float yaw = app.view().yaw, zoom = app.view().zoom;
        // A drag turns, a click does not, the wheel zooms; reset brings it back.
        app.mouse_down(MouseButton::Left, 500, 400, false, false);
        app.mouse_moved(540, 410);
        app.tick(0.02F);
        app.mouse_moved(600, 420);
        app.mouse_up(MouseButton::Left, 600, 420);
        assert(app.view().yaw != yaw);
        app.wheel(500, 400, 2.0F);
        assert(app.view().zoom > zoom);
        app.key_down('0', false);
        assert(app.view().yaw == yaw && app.view().zoom == zoom);
        app.mouse_down(MouseButton::Left, 500, 400, false, false);
        app.mouse_up(MouseButton::Left, 500, 400);
        assert(app.view().yaw == yaw);
        // The middle button pans, and only while it is held.
        app.mouse_down(MouseButton::Middle, 500, 400, false, false);
        app.mouse_moved(560, 400);
        app.mouse_up(MouseButton::Middle, 560, 400);
        assert(app.view().pan_x != 0.0F);
        const float pan = app.view().pan_x;
        app.mouse_moved(700, 500);
        assert(app.view().pan_x == pan);

        // A flight leaves nothing behind: reset, or the next file, is seen as before.
        const auto pixels = [&] { const Canvas& c = app.canvas(); return std::vector<std::uint32_t>(c.data(), c.data() + c.width() * (c.height() - 120)); };
        const auto settle = [&] { for (int i = 0; i < 200; ++i) app.tick(0.1F); };
        app.key_down('0', false);
        settle();
        const auto still = pixels();
        for (const bool reopen : {false, true}) {
            app.key_down('f', false);
            app.key_down('w', false);
            for (int i = 0; i < 5; ++i) app.tick(0.05F);
            app.key_up('w');
            if (reopen) app.open(file); else app.key_down('0', false);
            settle();
            assert(pixels() == still);
        }
        app.wheel(500, 400, 2.0F, true);
        assert(app.view().dolly > 0.0F);
        app.key_down('0', false);
        assert(app.view().dolly == 0.0F);

        // Every panel opens on every kind of session, and closes again.
        for (const char* label : {"Model", "Scene", "Inspect", "Camera", "Textures", "Settings", "Info"}) {
            assert(app.press(label) && app.panel_title() == label && !app.panel_rows().empty());
            app.tick(0.016F);
            assert(app.press(label) && app.panel_title().empty());
        }
        // A setting is stored and still there in the next run (below).
        assert(app.press("Settings"));
        std::string first;
        for (const Row& row : app.panel_rows()) if (row.kind == Row::Kind::Action) { first = row.label; break; }
        assert(app.choose(first) && app.panel_title() == first);
        std::string last;
        for (const Row& row : app.panel_rows()) if (row.kind == Row::Kind::Action) last = row.label;
        assert(app.choose(last) && detail(app, first) == last);
        std::ofstream(root / "chosen.txt") << first << '\n' << last;

        // The picture goes where the dialog said, and is a PNG the core reads back.
        app.press("Camera");
        assert(app.choose("Take a picture..."));
        const auto png_bytes = slurp(host.saved);
        int width = 0, height = 0;
        std::vector<std::uint8_t> rgba;
        assert(png::DecodePngToRgba(reinterpret_cast<const std::uint8_t*>(png_bytes.data()), png_bytes.size(), width, height, rgba) && width > 0);
        // Video: header, whole frames.
        assert(app.choose("Record a video (AVI)..."));
        for (int i = 0; i < 3; ++i) app.tick(0.016F);
        assert(app.choose("Stop recording"));
        const auto film = slurp(host.saved);
        std::uint32_t riff = 0, count = 0;
        std::memcpy(&riff, film.data() + 4, 4);
        std::memcpy(&count, film.data() + 48, 4);
        assert(std::memcmp(film.data(), "RIFF", 4) == 0 && riff + 8U == film.size() && count == 3U);
        // RAW.
        assert(app.choose("Take a RAW picture (DNG)..."));
        const auto raw = slurp(host.saved);
        assert(raw.size() > 1000 && (std::memcmp(raw.data(), "II*\0", 4) == 0 || std::memcmp(raw.data(), "MM\0*", 4) == 0));

        // The photo camera from its buttons alone.
        app.key_down(kKeyEscape, false);
        app.key_down(kKeyEscape, false);
        app.tick(0.016F);
        const auto tool = [&](std::string_view name) {
            app.tick(0.016F);
            for (const auto& [label, rect] : app.tool_buttons())
                if (label == name) {
                    app.mouse_down(MouseButton::Left, rect.x + 3, rect.y + 3, false, false);
                    app.mouse_up(MouseButton::Left, rect.x + 3, rect.y + 3);
                    return true;
                }
            return false;
        };
        assert(!tool("Picture") && tool("Photo") && dmc_camera_mode());
        for (const char* button : {"Near", "Far", "AF lock", "Level"}) assert(tool(button) && !app.message().empty());
        assert(tool("Setup") && app.panel_title() == "Photo camera" && tool("Setup") && app.panel_title().empty());
        host.saved.clear();
        assert(tool("Picture") && host.saved.extension() == ".png" && fs::file_size(host.saved) > 0U);
        assert(tool("RAW") && host.saved.extension() == ".dng" && fs::file_size(host.saved) > 1000U);
        assert(tool("Video") && host.saved.extension() == ".avi" && tool("Stop") && !tool("Stop"));
        for (const char* button : {"Tilt -", "Tilt +"}) assert(tool(button) && app.message().starts_with("Roll"));
        // The settings count: a JPEG, in a burst of three, after two seconds.
        const auto set = [&](const char* setting, const char* option) {
            assert(tool("Setup") && app.choose(setting) && app.choose(option));
            app.key_down(kKeyEscape, false);
            app.key_down(kKeyEscape, false);
        };
        set("File", "JPEG");
        set("Shots per press", "3");
        set("Self-timer", "2 s");
        assert(tool("Picture") && host.saved.extension() == ".jpg" && !fs::exists(host.saved));
        for (int i = 0; i < 19; ++i) app.tick(0.1F);
        assert(!fs::exists(host.saved));
        for (int i = 0; i < 12; ++i) app.tick(0.1F);
        const auto jpeg = slurp(host.saved);
        assert(jpeg.size() > 100U && static_cast<unsigned char>(jpeg[0]) == 0xFFU && static_cast<unsigned char>(jpeg[1]) == 0xD8U);
        for (const char* shot : {"-2", "-3"}) assert(fs::exists(host.saved.parent_path() / from_utf8(utf8(host.saved.stem()) + shot + ".jpg")));
        assert(!fs::exists(host.saved.parent_path() / from_utf8(utf8(host.saved.stem()) + "-4.jpg")));
        set("Shots per press", "1");
        set("Self-timer", "Off");
        set("File", "WebP");
        assert(tool("Picture") && host.saved.extension() == ".webp" && fs::exists(host.saved));
        const auto webp = slurp(host.saved);
        assert(std::string(webp.begin() + 8, webp.begin() + 16) == "WEBPVP8L");
        set("File", "PNG");
        assert(tool("Exit") && !dmc_camera_mode() && !tool("Picture"));

        // Bounds and normals change the picture; Info goes to a text file.
        assert(!tool("Bounds") && tool("Wire"));  // they come with the wireframe
        for (const char* button : {"Bounds", "Normals"}) assert(tool(button) && app.message().ends_with("shown") && tool(button) && app.message().ends_with("hidden"));
        assert(tool("Wire") && !tool("Normals"));
        assert(tool("Info") && app.choose("Save as text...") && host.saved.extension() == ".txt" && fs::file_size(host.saved) > 20U && tool("Info"));

        // A flat picture: the wheel enlarges, a drag moves, two clicks show it whole; no button of a scene.
        {
            const fs::path page = root / "page.txt";
            {
                std::ofstream text(page);
                for (int i = 0; i < 200; ++i) text << "ROOM " << i << " made here for the page to be full of words\n";
            }
            app.open(page);
            app.tick(0.016F);
            const auto shown = [&] {
                app.tick(0.016F);
                const Canvas& c = app.canvas();
                return std::vector<std::uint32_t>(c.data(), c.data() + c.width() * (c.height() - 140));
            };
            const auto whole = shown();
            assert(!tool("Fly") && !tool("Break") && !tool("Photo") && !tool("Lights"));
            app.wheel(500, 400, 5.0F);
            const auto close = shown();
            assert(close != whole);
            app.mouse_down(MouseButton::Left, 500, 400, false, false);
            app.mouse_moved(560, 340);
            app.mouse_up(MouseButton::Left, 560, 340);
            assert(shown() != close);
            for (int i = 0; i < 2; ++i) {
                app.mouse_down(MouseButton::Left, 500, 400, false, false);
                app.mouse_up(MouseButton::Left, 500, 400);
            }
            assert(shown() == whole);
        }

        // A light file: its buttons, and the list of its lights.
        assert(!tool("Light +"));
        app.open(root / "lights.lig");
        assert(app.has_session() && tool("Light +") && app.message().starts_with("Light 0 (1 of 2): point at 0, 300, 0, reach 500"));
        assert(tool("Light +") && app.message().starts_with("Light 1 (2 of 2)") && tool("Light +") && app.message().starts_with("All lights"));
        assert(tool("Light -") && app.message().starts_with("Light 1"));
        app.tick(0.016F);
        for (const auto& [label, rect] : std::vector(app.tool_buttons()))
            if (label == "Lights") {
                app.mouse_down(MouseButton::Right, rect.x + 3, rect.y + 3, false, false);
                app.mouse_up(MouseButton::Right, rect.x + 3, rect.y + 3);
            }
        assert(app.panel_title() == "Lights");
        app.key_down(kKeyEscape, false);
        assert(tool("Lights") && app.message() == "Lights" && tool("Lights") && app.message() == "Lights hidden" && tool("Lights"));

        // Without dialogs the shell lists the folder itself.
        host.dialogs = false;
        app.key_down('o', false);
        assert(has_row(app, "outer.pac") && has_row(app, ".."));
        assert(app.choose("outer.pac"));
        assert(app.title() == "outer.pac" || !app.title().empty());
        host.dialogs = true;
        app.tick(0.016F);
        // The file column opens the archive's files; Back returns to it.
        const std::string outer = app.title();
        app.mouse_down(MouseButton::Left, 100, 60, false, false);
        app.mouse_up(MouseButton::Left, 100, 60);
        assert(app.title() != outer);
        app.tick(0.016F);
        app.key_down(kKeyBackspace, false);
        assert(app.title() == outer);
        // Small and odd window sizes.
        for (const auto& [x, y] : {std::pair{640, 400}, {200, 120}, {1, 1}, {1919, 1079}}) {
            app.resized(x, y);
            app.press("Info");
            app.tick(0.016F);
            if (x >= 640) for (const auto& [label, rect] : app.tool_buttons()) assert(rect.x >= 0 && rect.x + rect.w <= x && rect.y + rect.h <= y);
        }
        app.key_down('q', true);
        assert(host.quitted);
    }
    {
        // The next run: the setting is kept; a file it "closed on" opens as text.
        std::ifstream chosen(root / "chosen.txt");
        std::string first, last;
        std::getline(chosen, first);
        std::getline(chosen, last);
        std::ofstream(root / "config/settings.txt", std::ios::app) << "crash.opening=outer.pac\n";
        App app{host, 900, 600};
        assert(app.panel_title() == "The last run closed");
        app.key_down(kKeyEscape, false);
        app.press("Settings");
        assert(detail(app, first) == last);
        app.open(root / "outer.pac");
        assert(app.message().find("description") != std::string::npos);
        app.open(root / "outer.pac");
        assert(app.message().find("description") == std::string::npos);
        app.press("Settings");
        assert(app.choose("Reset saved data...") && app.choose("Reset"));
        app.press("Settings");
        assert(detail(app, first) != last);
    }
    assert(slurp(file).size() == mod.size() && std::memcmp(slurp(file).data(), mod.data(), mod.size()) == 0);
}

// An NBZ volume of stored files, as small as they come.
std::vector<std::uint8_t> make_volume(const std::vector<std::pair<std::string, std::vector<std::uint8_t>>>& files) {
    std::vector<std::uint8_t> out, directory;
    const auto head = [](std::vector<std::uint8_t>& to, const std::string& name, const std::vector<std::uint8_t>& bytes) {
        std::uint32_t crc = ~0U;
        for (const std::uint8_t b : bytes) {
            crc ^= b;
            for (int i = 0; i < 8; ++i) crc = (crc >> 1U) ^ ((crc & 1U) != 0U ? 0xEDB88320U : 0U);
        }
        std::vector<std::uint8_t> at(24);
        put(at, 10, ~crc, 4);
        put(at, 14, bytes.size(), 4);
        put(at, 18, bytes.size(), 4);
        put(at, 22, name.size(), 2);
        to.insert(to.end(), at.begin(), at.end());
    };
    for (const auto& [name, bytes] : files) {
        const std::size_t start = out.size(), entry = directory.size();
        out.insert(out.end(), {'P', 'K', 3, 4});
        head(out, name, bytes);
        out.insert(out.end(), 2, std::uint8_t{0});
        out.insert(out.end(), name.begin(), name.end());
        out.insert(out.end(), bytes.begin(), bytes.end());
        directory.insert(directory.end(), {'P', 'K', 1, 2, 20, 0});
        head(directory, name, bytes);
        directory.resize(entry + 46);
        put(directory, entry + 42, start, 4);
        directory.insert(directory.end(), name.begin(), name.end());
    }
    out.insert(out.end(), directory.begin(), directory.end());
    std::vector<std::uint8_t> end(22);
    std::memcpy(end.data(), "PK\5\6", 4);
    put(end, 8, files.size(), 2);
    put(end, 10, files.size(), 2);
    put(end, 12, directory.size(), 4);
    out.insert(out.end(), end.begin(), end.end());
    return out;
}

// Files inside an NBZ volume: listed, found by typing, opened with what comes with them; the volume stays as it was.
// A frame that takes long: the window goes on, and the picture comes with a later tick.
void slow_frame(const fs::path& root) {
    write(root / "one.mod", make_mod());
    TestHost host{root};
    host.aside = true;
    App app(host, 1000, 700);
    app.open(root / "one.mod");
    const auto until_drawn = [&] {
        for (int i = 0; i < 300; ++i) {
            app.tick(0.016F);
            std::this_thread::sleep_for(std::chrono::milliseconds{3});  // a tick does not wait for the frame
        }
    };
    until_drawn();
    const auto picture = [&] {
        std::uint64_t sum = 0;
        for (int y = 200; y < 500; ++y)
            for (int x = 300; x < 700; ++x) sum = sum * 31U + app.canvas().data()[y * app.canvas().width() + x];
        return sum;
    };
    const auto before = picture();
    // A graphics chip that thinks for as long as it is told to, then draws as the one there is.
    struct Slow final : dmcresource::GpuViewBackend {
        bool draw(const dmcresource::GpuViewFrame& frame, dmcresource::RgbaImage& image) override {
            if (slow.exchange(false)) {
                held.set_value();
                let_go.get_future().wait();
            }
            return own != nullptr && own->draw(frame, image);
        }
        std::string describe() override { return "slow"; }
        dmcresource::GpuViewBackend* own = dmcresource::gpu_view_backend();
        std::atomic<bool> slow{true};
        std::promise<void> held, let_go;
    } chip;
    dmcresource::set_gpu_view_backend(&chip);
    app.wheel(500, 350, 3.0F);
    app.tick(0.016F);
    chip.held.get_future().wait();
    const int shown = host.frames;
    for (int i = 0; i < 5; ++i) {
        app.mouse_moved(200 + i * 60, 10);  // over the buttons: they answer
        app.tick(0.016F);
    }
    assert(host.frames >= shown + 5 && picture() == before);
    chip.let_go.set_value();
    until_drawn();
    dmcresource::set_gpu_view_backend(chip.own);
    until_drawn();
    assert(picture() != before);
    // Another file while a frame is on its way: nothing of the old one comes after it.
    app.wheel(500, 350, -3.0F);
    app.tick(0.016F);
    app.open(root / "one.mod");
    until_drawn();
    assert(app.has_session() && picture() == before);
}

void volumes(const fs::path& root) {
    const auto model = make_mod();
    const fs::path volume = root / "nbz" / "DMC3-0.nbz";
    fs::create_directories(volume.parent_path());
    write(volume, make_volume({{"GData.afs/one.mod", model}, {"GData.afs/two.mod", model}, {"GData.afs/st001.pac", make_archive()}}));
    const auto before = slurp(volume);
    TestHost host{root};
    App app{host, 1100, 700};
    app.open(volume);
    assert(!app.has_session() && app.message().starts_with("DMC3-0.nbz: 3 files") && app.panel_title() == "Find a file");
    for (const char key : {'t', 'w', 'o'}) app.key_down(key, false);  // letters are words here, not shortcuts
    app.tick(0.016F);
    std::size_t found = 0;
    for (const Row& row : app.panel_rows()) found += row.kind == Row::Kind::Action ? 1U : 0U;
    assert(found == 1U && app.choose("two.mod") && app.has_session());
    // Back leads to the same list, the words still there; then another file, and back again.
    app.key_down(kKeyBackspace, false);
    assert(app.has_session() && app.panel_title() == "Find a file");
    found = 0;
    for (const Row& row : app.panel_rows()) found += row.kind == Row::Kind::Action ? 1U : 0U;
    assert(found == 1U);
    for (int i = 0; i < 3; ++i) app.key_down(kKeyBackspace, false);  // the words, not the way back
    assert(app.choose("one.mod") && app.press("Back") && app.panel_title() == "Find a file");
    // The library stays the volume's, though the file opened is in the cache.
    app.key_down(kKeyEscape, false);
    assert(app.press("Library") && app.choose("Stages") && app.choose("st001") && app.has_session());
    app.tick(0.016F);
    assert(app.press("Back") && app.panel_title() == "Stages" && app.choose("st001") && app.has_session());
    assert(slurp(volume) == before);
}

void game_files(const fs::path& game, const fs::path& root) {
    TestHost host{root};
    App app{host, 1280, 800};
    std::map<std::string, std::vector<char>> before;
    for (const auto& entry : fs::directory_iterator(game)) before[utf8(entry.path())] = slurp(entry.path());
    const auto draw = [&](const char* name) { app.tick(0.016F); shot(app, root / (std::string{name} + ".png")); };
    const auto dump = [&](const char* panel) {
        app.press(panel);
        std::cout << "== " << app.title() << " / " << panel << " / " << app.message() << '\n';
        for (const Row& row : app.panel_rows())
            if (row.kind != Row::Kind::Note) std::cout << (row.checked ? "* " : "  ") << row.label << "  [" << row.detail << "]\n";
        app.press(panel);
    };
    app.open(game / "pl000.pac");
    assert(app.has_session());
    draw("pl000");
    dump("Library");
    dump("Model");
    dump("Scene");
    dump("Inspect");
    app.press("Model");
    draw("pl000-model");
    assert(app.choose("Motions"));
    app.tick(0.016F);
    app.key_down(kKeyEscape, false);
    app.key_down(kKeyEscape, false);
    app.key_down('m', false);
    assert(app.playing());
    const float at = app.view().motion_frame;
    for (int i = 0; i < 6; ++i) app.tick(0.05F);
    assert(app.view().motion_frame != at);
    draw("pl000-motion");
    {   // A step of the motion draws the view and its line only; the window is as if drawn whole.
        const auto all = [&] { const Canvas& c = app.canvas(); return std::vector<std::uint32_t>(c.data(), c.data() + c.width() * c.height()); };
        for (const char* panel : {"Info", "Textures", "Model"}) {
            app.press(panel);
            app.tick(0.05F);
            app.tick(0.05F);
            const auto stepped = all();
            app.mouse_moved(-1, -1);
            app.tick(0.0F);
            app.mouse_moved(-1, -1);  // everything is asked for, at the same moment
            app.tick(0.0F);
            assert(all() == stepped);
            app.press(panel);
        }
        app.tick(0.0F);
    }
    app.key_down(kKeySpace, false);
    assert(!app.playing());
    {   // The bytes of the archive: into a file's place, back up, and a search typed.
        app.press("Inspect");
        assert(app.choose("Bytes and file map"));
        app.tick(0.016F);
        draw("pl000-bytes");
        assert(app.panel_rows().size() > 20U && app.choose("Head \xE2\x80\xBA") && app.choose("Up"));
        for (const char c : std::string{"shw"}) app.key_down(c, false);
        app.key_down(kKeyEnter, false);
        bool found = false;
        for (const Row& row : app.panel_rows()) found = found || row.label.starts_with("Found the text shw");
        assert(found);
        draw("pl000-bytes-found");
        app.key_down(kKeyEscape, false);
        app.key_down(kKeyEscape, false);
    }
    app.key_down('h', false);
    app.key_down('b', false);
    draw("pl000-body");
    app.key_down('b', false);
    app.press("Textures");
    draw("pl000-textures");
    {   // A picture of one's own over texture 0, and the original back.
        const auto pixels = [&] { const Canvas& c = app.canvas(); return std::vector<std::uint32_t>(c.data(), c.data() + c.width() * (c.height() - 140)); };
        const auto settle = [&] { for (int i = 0; i < 200; ++i) app.tick(0.1F); };
        settle();
        const auto original = pixels();
        const std::vector<std::uint8_t> green = [] { std::vector<std::uint8_t> v; for (int i = 0; i < 64 * 64; ++i) v.insert(v.end(), {0, 255, 0, 255}); return v; }();
        assert(png::SaveRgbaToPng(root / "green.png", 64, 64, green.data()));
        host.answers = {root / "green.png"};
        std::string first;
        for (const Row& row : app.panel_rows()) if (row.kind == Row::Kind::Picture) { first = row.label; break; }
        assert(app.choose(first));
        draw("pl000-green");
        settle();
        assert(pixels() != original);
        for (const Row& row : app.panel_rows()) if (row.remove) { row.remove(); break; }
        settle();
        assert(pixels() == original);
    }
    app.press("Textures");
    // The room behind the character, with its three companions beside it.
    host.answers = {game / "st001.pac"};
    app.press("Scene");
    assert(app.choose("Room"));
    std::cout << "room: " << app.message() << '\n';
    assert(app.message().find("st001_effect.pac") != std::string::npos && app.message().find("snd_r001.pac") != std::string::npos);
    draw("pl000-room");
    assert(app.choose("Next spot"));
    app.press("Scene");
    draw("pl000-room-spot");
    dump("Scene");
    app.press("Scene");
    assert(app.choose("Room sounds"));
    for (const Row& row : app.panel_rows())
        if (row.label != "Stop the sound" && row.run) { row.run(); break; }
    std::cout << "sound: " << host.played << " frames at " << host.rate << " Hz\n";
    assert(host.played > 0);
    app.press("Settings");
    draw("settings");
    app.press("Settings");
    app.key_down('v', false);
    draw("viewfinder");
    app.key_down('v', false);
    app.key_down('f', false);
    for (int i = 0; i < 5; ++i) { app.key_down('w', false); app.tick(0.05F); }
    draw("fly");
    app.key_down('f', false);

    app.open(game / "em000.pac");
    assert(app.has_session());
    draw("em000");
    dump("Model");
    app.key_down('c', false);
    draw("em000-look");
    app.key_down('h', false);
    draw("em000-hitboxes");
    // Effects and the class's own event change the picture.
    app.press("Model");
    assert(app.choose("Effects"));
    int played = 0, shown = 0;
    for (const Row& row : app.panel_rows()) {
        if (!row.run || played == 12) continue;
        row.run();
        ++played;
        if (app.message().empty() || app.message().find("not") == std::string::npos) ++shown;
        for (int i = 0; i < 3; ++i) app.tick(0.05F);
    }
    std::cout << "effects asked for: " << played << ", accepted: " << shown << ", last: " << app.message() << '\n';
    assert(played > 0 && shown > 0);
    app.press("Model");
    app.press("Model");
    assert(app.choose("Death") && app.message().starts_with("This event fires only"));
    assert(app.choose("Motions"));
    for (const Row& row : app.panel_rows()) if (row.label.starts_with("    ")) { row.run(); break; }
    assert(app.playing());
    for (int i = 0; i < 3; ++i) app.tick(0.05F);
    app.key_down(kKeyEscape, false);
    assert(app.choose("Death") && app.message() == "Event: Death");

    app.open(game / "st001.pac");
    assert(app.has_session());
    std::cout << "stage: " << app.message() << '\n';
    draw("st001");
    dump("Model");
    dump("Scene");
    app.press("Scene");
    const auto pixel_sum = [&] { std::uint64_t sum = 0; const Canvas& c = app.canvas(); for (int i = 0; i < c.width() * c.height(); ++i) sum += c.data()[i]; return sum; };
    app.tick(0.016F);
    const auto plain = pixel_sum();
    assert(app.choose("Show the stage collision"));
    draw("st001-collision");
    assert(pixel_sum() != plain && detail(app, "Show the stage collision") == "on");
    assert(app.choose("Stage collision report") && !app.panel_rows().empty());
    app.press("Scene");
    app.press("Scene");
    // Another base room is empty; back to the first, its room is found again.
    assert(app.choose("Base room 2") && detail(app, "Base room 2") == "empty");
    assert(last_detail(app, "Room").find("missing") != std::string::npos);
    assert(app.choose("Base room 1") && last_detail(app, "Room").find("loaded") != std::string::npos);
    host.folder_answer = game;
    assert(app.choose("Choose the game folder..."));
    assert(detail(app, "Room from the game's files") == "1");
    app.press("Info");
    draw("st001-info");
    {   // The next run: the room is back, and what its x removed stays away.
        TestHost later{root};
        const auto part_row = [](const App& shell, std::string_view label) {
            const Row* out = nullptr;
            for (const Row& row : shell.panel_rows()) if (row.label == label) out = &row;
            assert(out != nullptr);
            return *out;
        };
        {
            App next{later, 1280, 800};
            next.open(game / "pl000.pac");
            next.press("Scene");
            for (const char* part : {"Room", "Effects", "Config", "Sounds"}) assert(last_detail(next, part).find("loaded") != std::string::npos);
            part_row(next, "Effects").remove();
            assert(last_detail(next, "Effects").find("loaded") == std::string::npos && last_detail(next, "Sounds").find("loaded") != std::string::npos);
        }
        App next{later, 1280, 800};
        next.open(game / "pl000.pac");
        next.press("Scene");
        assert(last_detail(next, "Room").find("loaded") != std::string::npos && last_detail(next, "Config").find("loaded") != std::string::npos);
        assert(last_detail(next, "Effects").find("loaded") == std::string::npos);
        // The room picked again starts over; removed whole, nothing is left of it.
        later.answers = {game / "st001.pac"};
        assert(next.choose("Room") && last_detail(next, "Effects").find("loaded") != std::string::npos);
        assert(next.choose("Remove the room and its archives") && detail(next, "Base room 1") == "empty");
        for (const char* part : {"Room", "Effects", "Config", "Sounds"}) assert(last_detail(next, part).find("loaded") == std::string::npos);
        // The kit: a PAC on and off again, the devil-trigger body and back.
        next.press("Scene");
        next.press("Model");
        const std::string plain_title = next.title();
        for (const Row& row : next.panel_rows()) if (row.checked && row.detail == "plwp_sword.pac") { row.run(); break; }
        assert(next.title() != plain_title && next.title().find("plwp_sword") == std::string::npos);
        assert(next.choose("Add the whole kit (no DT)") && next.title().find("plwp_sword") != std::string::npos);
        // A PAC that cannot be read changes nothing: not the scene, not what can be done next.
        const std::string full_title = next.title();
        write(root / "broken.pac", {'n', 'o'});
        later.answers = {root / "broken.pac"};
        assert(next.choose("Add a PAC by hand: weapon (plwp_*), motions (pl000_00_*), other\xE2\x80\xA6") && next.title() == full_title);
        for (const Row& row : next.panel_rows()) if (row.checked && row.detail == "plwp_sword.pac") { row.run(); break; }
        assert(next.title() != full_title && next.title().find("broken") == std::string::npos);
    }
    // Nothing of the user's was written to.
    for (const auto& [name, bytes] : before) assert(slurp(from_utf8(name)) == bytes);
}

}  // namespace

int main(int argc, char** argv) {
#if defined(DMC_NATIVE_READER_GPU)
    if (!dmc_desktop::install_gpu()) {
        std::cout << "desktop shell: no graphics chip here, skipped\n";
        return 77;
    }
    const fs::path folder = "dmc_desktop_shell_gpu_test";
#else
    const fs::path folder = "dmc_desktop_shell_test";
#endif
    const fs::path root = argc > 2 ? fs::path{argv[2]} : fs::temp_directory_path() / folder;
    fs::remove_all(root / "made");
    fs::create_directories(root / "made");
    made_files(root / "made");
    volumes(root / "made");
    slow_frame(root / "made");
    if (argc > 1) {
        fs::remove_all(root / "game");
        fs::create_directories(root / "game");
        game_files(fs::path{argv[1]}, root / "game");
    }
#if defined(DMC_NATIVE_READER_GPU)
    const auto stats = dmcresource::gpu_view_stats();
    std::cout << dmcresource::view_renderer_description() << ": " << stats.gpu_frames << " frames, " << stats.gpu_failures << " refused\n"
              << dmcresource::nr_shader_report() << '\n';
    if (stats.gpu_frames == 0U || stats.gpu_failures != 0U || dmcresource::gpu_shader_stats().failed != 0) return 1;
#endif
    std::cout << "desktop shell: ok\n";
    return 0;
}
