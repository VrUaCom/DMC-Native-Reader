// The guide's pictures: the desktop shell itself, without a window, pressed
// through its own buttons over the files of make_samples.cpp.
//
//   dmc_make_pictures <samples folder> <pictures folder>
#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

#include "../../app/src/main/cpp/desktop/app.h"
#include "../../app/src/main/cpp/desktop/png_io.h"
#include "dmcresource/spider/phone_camera.h"

using namespace dmc_desktop;

namespace {

struct QuietHost final : Host {
    explicit QuietHost(fs::path folder) : root{std::move(folder)} { fs::create_directories(root); }
    void set_title(const std::string&) override {}
    void present(const std::uint32_t*, int, int) override {}
    void toggle_fullscreen() override {}
    void quit() override {}
    DialogResult open_files(const std::string&, bool, std::vector<fs::path>*) override { return DialogResult::Cancelled; }
    DialogResult save_file(const std::string&, const std::string&, fs::path*) override { return DialogResult::Cancelled; }
    DialogResult pick_folder(const std::string&, fs::path*) override { return DialogResult::Cancelled; }
    bool play(std::uint32_t, std::uint32_t, AudioSource) override { return true; }
    void stop_audio() override {}
    fs::path config_dir() override { return root / "config"; }
    fs::path data_dir() override { fs::create_directories(root / "data"); return root / "data"; }
    fs::path pictures_dir() override { return root; }
    const char* platform_name() const override { return "guide"; }
    fs::path root;
};

struct Studio final {
    App& app;
    fs::path samples, out;
    bool ok{true};

    void settle(float seconds = 1.0F) { for (float t = 0.0F; t < seconds; t += 0.05F) app.tick(0.05F); }
    void open(const char* name) {
        app.open(samples / name);
        settle();
        ok = ok && app.has_session();
        settle(16.0F);  // the messages of the opening go
    }
    void press(std::string_view label) {
        // The menus above the view, then the tools below it.
        if (!app.press(label)) {
            const auto tools = app.tool_buttons();
            const auto tool = std::ranges::find(tools, label, &std::pair<std::string, Rect>::first);
            if (tool == tools.end()) {
                std::cerr << "no button " << label << "\n", ok = false;
                return;
            }
            const auto& r = tool->second;
            app.mouse_moved(r.x + r.w / 2, r.y + r.h / 2);
            app.mouse_down(MouseButton::Left, r.x + r.w / 2, r.y + r.h / 2, false, false);
            app.mouse_up(MouseButton::Left, r.x + r.w / 2, r.y + r.h / 2);
            app.mouse_moved(640, 60);
        }
        settle();
    }
    void choose(std::string_view label) {
        if (!app.choose(label)) {
            std::cerr << "no row " << label << " in " << app.panel_title() << "\n", ok = false;
            for (const Row& row : app.panel_rows()) std::cerr << "    " << row.label << "\n";
        }
        settle();
    }
    void key(int k) { app.key_down(k, false), app.key_up(k), settle(); }
    void turn(int dx, int dy) {
        app.mouse_down(MouseButton::Left, 600, 380, false, false);
        for (int i = 1; i <= 10; ++i) app.mouse_moved(600 + dx * i / 10, 380 + dy * i / 10), app.tick(0.05F);
        app.tick(0.5F);
        app.mouse_moved(600 + dx, 380 + dy);
        app.tick(0.5F);
        app.mouse_up(MouseButton::Left, 600 + dx, 380 + dy);
        settle(3.0F);
    }
    void file(int index) {  // in the column on the left
        app.mouse_down(MouseButton::Left, 120, 64 + index * 46, false, false);
        app.mouse_up(MouseButton::Left, 120, 64 + index * 46);
        settle();
    }
    void near(float steps) { app.wheel(640, 380, steps), settle(3.0F); }
    void take(const char* name) {
        settle(0.2F);
        const Canvas& c = app.canvas();
        std::vector<std::uint8_t> rgba;
        rgba.reserve(static_cast<std::size_t>(c.width()) * static_cast<std::size_t>(c.height()) * 4U);
        for (int i = 0; i < c.width() * c.height(); ++i) {
            const std::uint32_t p = c.data()[i];
            rgba.insert(rgba.end(), {static_cast<std::uint8_t>(p >> 16U), static_cast<std::uint8_t>(p >> 8U), static_cast<std::uint8_t>(p), 255});
        }
        const auto path = out / (std::string{name} + ".png");
        ok = png::SaveRgbaToPng(path, c.width(), c.height(), rgba.data()) && ok;
        std::cout << path.string() << "\n";
    }
};

}  // namespace

int main(int argc, char** argv) {
    if (argc != 3) {
        std::cerr << "dmc_make_pictures <samples folder> <pictures folder>\n";
        return 2;
    }
    const fs::path work = fs::temp_directory_path() / "dmc_guide_pictures";
    fs::remove_all(work);
    fs::create_directories(argv[2]);
    QuietHost host{work};
    App app{host, 1200, 740};
    Studio s{app, argv[1], argv[2]};

    s.open("robot.pac");
    s.near(3.0F);
    s.take("model");
    app.key_down('i', false);
    s.settle();
    app.wheel(1080, 400, -14.0F);
    s.take("info");
    s.key(27);
    s.press("Bones");
    app.key_down('m', false);
    for (int i = 0; i < 8; ++i) app.tick(0.0417F);
    s.key(' ');
    s.settle(16.0F);
    s.take("motion");
    s.press("Bones");
    s.press("Wire");
    s.settle(16.0F);
    s.take("wireframe");
    s.press("Wire");
    s.key('0');
    s.press("UV");
    s.settle(4.0F);
    s.file(0);
    s.settle(16.0F);
    s.take("uv");
    s.press("Back");
    s.press("Back");
    s.press("Inspect");
    s.take("inspect-menu");
    s.press("Inspect");
    s.press("Settings");
    s.take("settings");
    s.press("Settings");
    s.near(3.0F);
    s.press("Photo");
    s.take("camera");
    s.press("Exit");

    s.open("robot.pac");
    s.file(1);
    s.settle(2.0F);
    s.take("file");
    s.press("Model");
    s.choose("Belongs with\xE2\x80\xA6");
    s.take("belongs-with");
    s.press("Back");
    s.press("Model");
    s.choose("File check\xE2\x80\xA6");
    s.take("file-check");

    // A phone as the camera: the code on this machine's own address, dead by now.
    s.open("robot.pac");
    s.near(3.0F);
    s.press("Model");
    s.choose("Phone as camera\xE2\x80\xA6");
    s.ok = dmcresource::spider::phone::shared().start(0, {}, "127.0.0.1") && s.ok;
    s.settle();
    s.take("phone-camera");
    s.choose("Cancel");

    s.open("st900.pac");
    s.take("stage");
    s.press("Stage");
    s.settle(16.0F);
    s.take("stage-collision");
    s.press("Stage");
    s.press("2D");
    s.settle(16.0F);
    s.take("stage-flat");
    s.press("3D");

    s.open("st900cfg.pac");
    s.near(5.0F);
    s.take("places");
    s.press("Places");
    s.settle(16.0F);
    s.take("places-one-kind");
    s.press("2D");
    s.settle(16.0F);
    s.take("places-flat");
    s.press("3D");
    s.near(5.0F);
    s.press("Lights");
    s.press("Lights");
    s.press("Lights");
    s.press("Light +");
    s.settle(16.0F);
    s.take("lights");
    fs::remove_all(work);
    return s.ok ? 0 : 1;
}
