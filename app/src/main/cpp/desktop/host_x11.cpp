// Linux: an X11 window (native, or through XWayland), zenity or kdialog for
// files, pw-play / paplay / aplay for sound. All external programs are run
// by argument list, never through a shell: file names are not commands.
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/XKBlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#undef Bool
#undef Status
#undef None

#include <fcntl.h>
#include <poll.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <thread>

#include "app.h"
#if defined(DMC_NATIVE_READER_GPU)
#include "gpu.h"
#endif

extern char** environ;

namespace dmc_desktop {
namespace {

constexpr unsigned long kNoResource = 0L;  // X's None

std::string find_program(const char* name) {
    const char* path = std::getenv("PATH");
    std::string list = path != nullptr ? path : "/usr/local/bin:/usr/bin:/bin";
    for (std::size_t at = 0; at <= list.size();) {
        const std::size_t end = std::min(list.find(':', at), list.size());
        const std::string file = list.substr(at, end - at) + "/" + name;
        if (end > at && ::access(file.c_str(), X_OK) == 0) return file;
        at = end + 1;
    }
    return {};
}

struct Child {
    pid_t pid{-1};
    int fd{-1};
};

// Starts `arguments` with a pipe on its input (`write`) or its output.
Child start(const std::vector<std::string>& arguments, bool write) {
    int ends[2];
    if (::pipe2(ends, O_CLOEXEC) != 0) return {};
    std::vector<char*> argv;
    for (const auto& a : arguments) argv.push_back(const_cast<char*>(a.c_str()));
    argv.push_back(nullptr);
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_adddup2(&actions, write ? ends[0] : ends[1], write ? 0 : 1);
    posix_spawn_file_actions_addopen(&actions, 2, "/dev/null", O_WRONLY, 0);
    if (write) posix_spawn_file_actions_addopen(&actions, 1, "/dev/null", O_WRONLY, 0);
    Child child;
    const int failed = ::posix_spawn(&child.pid, argv[0], &actions, nullptr, argv.data(), environ);
    posix_spawn_file_actions_destroy(&actions);
    ::close(write ? ends[0] : ends[1]);
    child.fd = write ? ends[1] : ends[0];
    if (failed != 0) {
        ::close(child.fd);
        return {};
    }
    return child;
}

class X11Host final : public Host {
public:
    ~X11Host() override {
        stop_audio();
        if (display_ == nullptr) return;
        if (image_ != nullptr) { image_->data = nullptr; XDestroyImage(image_); }
        if (gc_ != nullptr) XFreeGC(display_, gc_);
        if (window_ != 0) XDestroyWindow(display_, window_);
        XCloseDisplay(display_);
    }

    bool create(int width, int height) {
        display_ = XOpenDisplay(nullptr);
        if (display_ == nullptr) return false;
        // The shell works in its own pixels; a dense screen shows each as a
        // whole block. DMC_SCALE overrides what the desktop says (Xft.dpi).
        const char* wanted = std::getenv("DMC_SCALE");
        const char* dpi = XGetDefault(display_, "Xft", "dpi");
        const double scale = wanted != nullptr ? std::strtod(wanted, nullptr) : dpi != nullptr ? std::strtod(dpi, nullptr) / 96.0 : 1.0;
        scale_ = std::clamp(static_cast<int>(scale + 0.5), 1, 4);
        width *= scale_;
        height *= scale_;
        const int screen = DefaultScreen(display_);
        depth_ = DefaultDepth(display_, screen);
        visual_ = DefaultVisual(display_, screen);
        if (depth_ < 24) {
            std::cerr << "A 24-bit display is needed (this one has " << depth_ << " bits).\n";
            return false;
        }
        XSetWindowAttributes attributes{};
        attributes.background_pixel = BlackPixel(display_, screen);
        attributes.event_mask = ExposureMask | KeyPressMask | KeyReleaseMask | ButtonPressMask | ButtonReleaseMask |
                                PointerMotionMask | StructureNotifyMask | FocusChangeMask;
        window_ = XCreateWindow(display_, RootWindow(display_, screen), 0, 0, static_cast<unsigned>(width), static_cast<unsigned>(height), 0, depth_,
                                InputOutput, visual_, CWBackPixel | CWEventMask, &attributes);
        char name[] = "dmc-native-reader", kind[] = "DMCNativeReader";
        XClassHint hint{name, kind};
        XSetClassHint(display_, window_, &hint);
        XSizeHints size{};
        size.flags = PMinSize;
        size.min_width = 640;
        size.min_height = 400;
        XSetWMNormalHints(display_, window_, &size);
        delete_ = atom("WM_DELETE_WINDOW");
        XSetWMProtocols(display_, window_, &delete_, 1);
        const Atom version = 5;
        XChangeProperty(display_, window_, atom("XdndAware"), XA_ATOM, 32, PropModeReplace, reinterpret_cast<const unsigned char*>(&version), 1);
        gc_ = XCreateGC(display_, window_, 0, nullptr);
        // Held keys arrive as one press and one release, for this window
        // only: the user's own key repeat setting is not touched.
        int supported = 0;
        XkbSetDetectableAutoRepeat(display_, 1, &supported);
        XMapWindow(display_, window_);
        return true;
    }

    void run(App& app) {
        auto last = std::chrono::steady_clock::now();
        while (!quit_) {
            while (XPending(display_) > 0 && !quit_) {
                XEvent event;
                XNextEvent(display_, &event);
                on_event(app, event);
            }
            const auto now = std::chrono::steady_clock::now();
            const float seconds = std::chrono::duration<float>(now - last).count();
            last = now;
            app.tick(seconds);
            // Sleeps until something arrives or the next 60 Hz step.
            const auto spent = std::chrono::steady_clock::now() - now;
            const int left = 16 - static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(spent).count());
            if (left > 0 && XPending(display_) == 0) {
                pollfd wait{ConnectionNumber(display_), POLLIN, 0};
                ::poll(&wait, 1, left);
            }
        }
    }

    void set_title(const std::string& text) override {
        XChangeProperty(display_, window_, atom("_NET_WM_NAME"), atom("UTF8_STRING"), 8, PropModeReplace,
                        reinterpret_cast<const unsigned char*>(text.data()), static_cast<int>(text.size()));
        XStoreName(display_, window_, text.c_str());
    }

    void present(const std::uint32_t* pixels, int width, int height) override {
        if (scale_ > 1) {
            const auto wide = static_cast<std::size_t>(width * scale_);
            scaled_.resize(wide * static_cast<std::size_t>(height * scale_));
            for (int y = 0; y < height * scale_; ++y) {
                std::uint32_t* to = scaled_.data() + static_cast<std::size_t>(y) * wide;
                if (y % scale_ != 0) { std::copy_n(to - wide, wide, to); continue; }
                const std::uint32_t* from = pixels + static_cast<std::size_t>(y / scale_) * static_cast<std::size_t>(width);
                for (std::size_t x = 0; x < wide; ++x) to[x] = from[x / static_cast<std::size_t>(scale_)];
            }
            pixels = scaled_.data();
            width *= scale_;
            height *= scale_;
        }
        if (image_ == nullptr || image_->width != width || image_->height != height) {
            if (image_ != nullptr) { image_->data = nullptr; XDestroyImage(image_); }
            image_ = XCreateImage(display_, visual_, static_cast<unsigned>(depth_), ZPixmap, 0, nullptr, static_cast<unsigned>(width), static_cast<unsigned>(height), 32, 0);
        }
        if (image_ == nullptr) return;
        const std::uint32_t* out = pixels;
        // Nearly every visual is 0x00RRGGBB; the rest are converted by its masks.
        if (visual_->red_mask != 0xFF0000UL || visual_->blue_mask != 0xFFUL) {
            const auto place = [](unsigned long mask, std::uint32_t value) { return static_cast<std::uint32_t>((value * (mask / 255UL)) & mask); };
            converted_.resize(static_cast<std::size_t>(width) * static_cast<std::size_t>(height));
            for (std::size_t i = 0; i < converted_.size(); ++i)
                converted_[i] = place(visual_->red_mask, pixels[i] >> 16U & 255U) | place(visual_->green_mask, pixels[i] >> 8U & 255U) | place(visual_->blue_mask, pixels[i] & 255U);
            out = converted_.data();
        }
        image_->data = reinterpret_cast<char*>(const_cast<std::uint32_t*>(out));
        XPutImage(display_, window_, gc_, image_, 0, 0, 0, 0, static_cast<unsigned>(width), static_cast<unsigned>(height));
        image_->data = nullptr;
        XFlush(display_);
    }

    void toggle_fullscreen() override {
        XEvent event{};
        event.xclient.type = ClientMessage;
        event.xclient.window = window_;
        event.xclient.message_type = atom("_NET_WM_STATE");
        event.xclient.format = 32;
        event.xclient.data.l[0] = 2;  // toggle
        event.xclient.data.l[1] = static_cast<long>(atom("_NET_WM_STATE_FULLSCREEN"));
        event.xclient.data.l[3] = 1;
        XSendEvent(display_, DefaultRootWindow(display_), 0, SubstructureRedirectMask | SubstructureNotifyMask, &event);
    }
    void quit() override { quit_ = true; }

    DialogResult open_files(const std::string& title, bool many, std::vector<fs::path>* out) override {
        return dialog({"--file-selection", "--title=" + title, many ? "--multiple" : "", many ? "--separator=\n" : ""},
                      {"--title", title, "--getopenfilename", ".", "", many ? "--multiple" : "", many ? "--separate-output" : ""}, out);
    }
    DialogResult save_file(const std::string& title, const std::string& name, fs::path* out) override {
        std::vector<fs::path> paths;
        const DialogResult result = dialog({"--file-selection", "--save", "--confirm-overwrite", "--title=" + title, "--filename=" + name},
                                           {"--title", title, "--getsavefilename", name}, &paths);
        if (result == DialogResult::Chosen) *out = paths.front();
        return result;
    }
    DialogResult pick_folder(const std::string& title, fs::path* out) override {
        std::vector<fs::path> paths;
        const DialogResult result = dialog({"--file-selection", "--directory", "--title=" + title}, {"--title", title, "--getexistingdirectory", "."}, &paths);
        if (result == DialogResult::Chosen) *out = paths.front();
        return result;
    }

    bool play(std::uint32_t rate, std::uint32_t channels, AudioSource source) override {
        stop_audio();
        const std::string r = std::to_string(rate), c = std::to_string(channels);
        std::vector<std::string> command;
        if (const auto pw = find_program("pw-play"); !pw.empty()) command = {pw, "--rate=" + r, "--channels=" + c, "--format=s16", "-"};
        else if (const auto pa = find_program("paplay"); !pa.empty()) command = {pa, "--raw", "--format=s16le", "--rate=" + r, "--channels=" + c};
        else if (const auto alsa = find_program("aplay"); !alsa.empty()) command = {alsa, "-q", "-t", "raw", "-f", "S16_LE", "-r", r, "-c", c};
        else return false;
        player_ = start(command, true);
        if (player_.pid < 0) return false;
        // A small pipe keeps the sound close to the picture.
        ::fcntl(player_.fd, F_SETPIPE_SZ, 16384);
        ::fcntl(player_.fd, F_SETFL, O_NONBLOCK);
        stopping_ = false;
        sound_ = std::thread([this, channels, source = std::move(source)] {
            std::vector<std::int16_t> block(2048U * channels);
            while (!stopping_) {
                const std::size_t frames = source(block.data(), 2048U);
                if (frames == 0) break;
                const char* at = reinterpret_cast<const char*>(block.data());
                std::size_t left = frames * channels * sizeof(std::int16_t);
                while (left > 0 && !stopping_) {
                    const ssize_t wrote = ::write(player_.fd, at, left);
                    if (wrote > 0) { at += wrote; left -= static_cast<std::size_t>(wrote); continue; }
                    if (wrote < 0 && errno != EAGAIN && errno != EINTR) return;  // the player went away
                    pollfd wait{player_.fd, POLLOUT, 0};
                    ::poll(&wait, 1, 50);
                }
            }
            // End of input: the player drains what it has and leaves by itself.
            if (!stopping_) { ::close(player_.fd); player_.fd = -1; }
        });
        return true;
    }

    void stop_audio() override {
        stopping_ = true;
        if (sound_.joinable()) sound_.join();
        if (player_.fd >= 0) ::close(player_.fd);
        if (player_.pid > 0) {
            ::kill(player_.pid, SIGTERM);
            ::waitpid(player_.pid, nullptr, 0);
        }
        player_ = {};
    }

    fs::path config_dir() override { return base("XDG_CONFIG_HOME", ".config"); }
    fs::path data_dir() override {
        const fs::path path = base("XDG_DATA_HOME", ".local/share");
        std::error_code error;
        fs::create_directories(path, error);
        return path;
    }
    fs::path pictures_dir() override {
        const char* home = std::getenv("HOME");
        return fs::path{home != nullptr ? home : "."} / "Pictures" / "DMC Native Reader";
    }
    const char* platform_name() const override { return "Linux (X11)"; }
    bool draws_aside() const override { return true; }

private:
    static fs::path base(const char* variable, const char* fallback) {
        const char* set = std::getenv(variable);
        const char* home = std::getenv("HOME");
        // The XDG rule: a relative value is ignored.
        const fs::path root = set != nullptr && set[0] == '/' ? fs::path{set} : fs::path{home != nullptr ? home : "/tmp"} / fallback;
        return root / "dmc-native-reader";
    }

    Atom atom(const char* name) { return XInternAtom(display_, name, 0); }

    DialogResult dialog(std::vector<std::string> zenity, std::vector<std::string> kdialog, std::vector<fs::path>* out) {
        std::vector<std::string> command;
        if (const auto z = find_program("zenity"); !z.empty()) {
            command = std::move(zenity);
            std::erase(command, "");
            command.insert(command.begin(), z);
        } else if (const auto k = find_program("kdialog"); !k.empty()) {
            command = std::move(kdialog);
            while (!command.empty() && command.back().empty()) command.pop_back();
            command.insert(command.begin(), k);
        } else {
            return DialogResult::Unavailable;
        }
        const Child child = start(command, false);
        if (child.pid < 0) return DialogResult::Unavailable;
        std::string text;
        char block[4096];
        // The window keeps showing its last picture while the dialog is open.
        while (true) {
            pollfd wait{child.fd, POLLIN, 0};
            if (::poll(&wait, 1, 100) > 0) {
                const ssize_t got = ::read(child.fd, block, sizeof block);
                if (got <= 0) break;
                text.append(block, static_cast<std::size_t>(got));
            }
            XEvent event;
            while (XCheckTypedWindowEvent(display_, window_, Expose, &event) != 0) repaint();
        }
        ::close(child.fd);
        int status = 0;
        ::waitpid(child.pid, &status, 0);
        for (std::size_t at = 0; at < text.size();) {
            const std::size_t end = std::min(text.find('\n', at), text.size());
            if (end > at) out->push_back(from_utf8(text.substr(at, end - at)));
            at = end + 1;
        }
        const int code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
        if (!out->empty() && code == 0) return DialogResult::Chosen;
        out->clear();
        return code == 1 ? DialogResult::Cancelled : DialogResult::Unavailable;
    }

    void repaint() {
        if (app_ != nullptr) present(app_->canvas().data(), app_->canvas().width(), app_->canvas().height());
    }

    static int key_of(KeySym symbol) {
        switch (symbol) {
            case XK_BackSpace: return kKeyBackspace;
            case XK_Tab: return kKeyTab;
            case XK_Return: case XK_KP_Enter: return kKeyEnter;
            case XK_Escape: return kKeyEscape;
            case XK_Left: return kKeyLeft;
            case XK_Right: return kKeyRight;
            case XK_Up: return kKeyUp;
            case XK_Down: return kKeyDown;
            case XK_Page_Up: return kKeyPageUp;
            case XK_Page_Down: return kKeyPageDown;
            case XK_F11: return kKeyF11;
            default: break;
        }
        if (symbol >= XK_A && symbol <= XK_Z) return static_cast<int>(symbol - XK_A) + 'a';
        return symbol >= 32 && symbol < 127 ? static_cast<int>(symbol) : kKeyNone;
    }

    // The key's Latin meaning, so that shortcuts work on a Cyrillic layout too.
    int key_of(XKeyEvent& event) {
        for (int group = 0; group < 4; ++group)
            if (const int key = key_of(XLookupKeysym(&event, group * 2)); key != kKeyNone) return key;
        // evdev and pc105 key codes of the letters, when no layout is Latin.
        static constexpr std::pair<unsigned, const char*> kRows[] = {{24, "qwertyuiop[]"}, {38, "asdfghjkl"}, {52, "zxcvbnm,."}};
        for (const auto& [first, letters] : kRows)
            if (event.keycode >= first && event.keycode < first + std::strlen(letters)) return letters[event.keycode - first];
        return kKeyNone;
    }

    void on_event(App& app, XEvent& event) {
        app_ = &app;
        switch (event.type) {
            case Expose: if (event.xexpose.count == 0) repaint(); break;
            case ConfigureNotify: app.resized(event.xconfigure.width / scale_, event.xconfigure.height / scale_); break;
            case KeyPress: if (const int key = key_of(event.xkey); key != kKeyNone) app.key_down(key, (event.xkey.state & ControlMask) != 0); break;
            case KeyRelease: if (const int key = key_of(event.xkey); key != kKeyNone) app.key_up(key); break;
            case FocusOut:  // no release will come for keys held now
                for (const int key : {int{'w'}, int{'a'}, int{'s'}, int{'d'}, int{kKeyLeft}, int{kKeyRight}, int{kKeyUp}, int{kKeyDown}}) app.key_up(key);
                break;
            case ButtonPress: {
                const auto& b = event.xbutton;
                if (b.button == Button4 || b.button == Button5) return app.wheel(b.x / scale_, b.y / scale_, b.button == Button4 ? 1.0F : -1.0F, (b.state & ControlMask) != 0);
                if (b.button <= Button3) app.mouse_down(button_of(b.button), b.x / scale_, b.y / scale_, (b.state & ShiftMask) != 0, (b.state & ControlMask) != 0);
                break;
            }
            case ButtonRelease: if (event.xbutton.button <= Button3) app.mouse_up(button_of(event.xbutton.button), event.xbutton.x / scale_, event.xbutton.y / scale_); break;
            case MotionNotify: {
                XEvent newer;  // only the newest position matters
                while (XCheckTypedWindowEvent(display_, window_, MotionNotify, &newer) != 0) event = newer;
                app.mouse_moved(event.xmotion.x / scale_, event.xmotion.y / scale_);
                break;
            }
            case ClientMessage: on_message(app, event.xclient); break;
            case SelectionNotify: on_drop(app, event.xselection); break;
            default: break;
        }
    }

    static MouseButton button_of(unsigned button) { return button == Button1 ? MouseButton::Left : button == Button2 ? MouseButton::Middle : MouseButton::Right; }

    void on_message(App& app, const XClientMessageEvent& message) {
        if (message.format == 32 && static_cast<Atom>(message.data.l[0]) == delete_) { quit_ = true; return; }
        if (message.message_type == atom("XdndPosition")) {
            int x = 0, y = 0;
            Window child = 0;
            XTranslateCoordinates(display_, DefaultRootWindow(display_), window_, static_cast<int>(message.data.l[2] >> 16 & 0xFFFF), static_cast<int>(message.data.l[2] & 0xFFFF), &x, &y, &child);
            app.mouse_moved(x / scale_, y / scale_);
            reply(static_cast<Window>(message.data.l[0]), "XdndStatus", 1, static_cast<long>(atom("XdndActionCopy")), 4);
        } else if (message.message_type == atom("XdndDrop")) {
            drop_source_ = static_cast<Window>(message.data.l[0]);
            XConvertSelection(display_, atom("XdndSelection"), atom("text/uri-list"), atom("DMC_DROP"), window_, static_cast<Time>(message.data.l[2]));
        }
    }

    void reply(Window to, const char* type, long flag, long wanted, int at) {
        XEvent event{};
        event.xclient.type = ClientMessage;
        event.xclient.window = to;
        event.xclient.message_type = atom(type);
        event.xclient.format = 32;
        event.xclient.data.l[0] = static_cast<long>(window_);
        event.xclient.data.l[1] = flag;
        event.xclient.data.l[at] = wanted;
        XSendEvent(display_, to, 0, NoEventMask, &event);
        XFlush(display_);
    }

    void on_drop(App& app, const XSelectionEvent& selection) {
        std::vector<fs::path> paths;
        if (selection.property != kNoResource) {
            Atom type = 0;
            int format = 0;
            unsigned long count = 0, after = 0;
            unsigned char* data = nullptr;
            XGetWindowProperty(display_, window_, selection.property, 0, 1 << 18, 1, AnyPropertyType, &type, &format, &count, &after, &data);
            const std::string text = data != nullptr && format == 8 ? std::string{reinterpret_cast<char*>(data), count} : std::string{};
            if (data != nullptr) XFree(data);
            for (std::size_t at = 0; at < text.size();) {
                const std::size_t end = std::min(text.find_first_of("\r\n", at), text.size());
                std::string line = text.substr(at, end - at);
                at = end + 1;
                if (!line.starts_with("file://")) continue;
                line.erase(0, 7);
                line.erase(0, line.find('/'));  // a host name before the path
                std::string path;
                for (std::size_t i = 0; i < line.size(); ++i) {
                    if (line[i] == '%' && i + 2 < line.size() && std::isxdigit(static_cast<unsigned char>(line[i + 1])) && std::isxdigit(static_cast<unsigned char>(line[i + 2]))) {
                        path += static_cast<char>(std::stoi(line.substr(i + 1, 2), nullptr, 16));
                        i += 2;
                    } else {
                        path += line[i];
                    }
                }
                if (!path.empty()) paths.push_back(from_utf8(path));
            }
        }
        if (drop_source_ != 0) reply(drop_source_, "XdndFinished", paths.empty() ? 0 : 1, static_cast<long>(atom("XdndActionCopy")), 2);
        drop_source_ = 0;
        app.dropped(paths);
    }

    Display* display_{};
    Window window_{}, drop_source_{};
    Visual* visual_{};
    GC gc_{};
    XImage* image_{};
    int depth_{};
    Atom delete_{};
    bool quit_{};
    App* app_{};
    int scale_{1};
    std::vector<std::uint32_t> converted_, scaled_;
    Child player_;
    std::thread sound_;
    std::atomic<bool> stopping_{false};
};

}  // namespace
}  // namespace dmc_desktop

int main(int argc, char** argv) {
    // A sound player that leaves early must not take the Reader with it.
    std::signal(SIGPIPE, SIG_IGN);
    dmc_desktop::X11Host host;
    constexpr int width = 1280, height = 800;
    if (!host.create(width, height)) {
        std::cerr << "dmc_native_reader_linux: no X11 display (is DISPLAY set?)\n";
        return 1;
    }
#if defined(DMC_NATIVE_READER_GPU)
    dmc_desktop::install_gpu();
#endif
    dmc_desktop::App app{host, width, height};
    if (argc > 1) app.open(dmc_desktop::fs::path{argv[1]});
    host.run(app);
    return 0;
}
