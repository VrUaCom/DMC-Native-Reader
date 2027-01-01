// Windows: a Win32 window over the same shell as Linux (app.cpp), the system's
// file dialogs and waveOut for sound. Written against the wide API only.
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <windowsx.h>
#include <commdlg.h>
#include <mmsystem.h>
#include <objbase.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>

#include <atomic>
#include <chrono>
#include <thread>

#include "app.h"
#include "gpu.h"

namespace dmc_desktop {
namespace {

std::wstring wide(const std::string& text) { return from_utf8(text).wstring(); }

class Win32Host final : public Host {
public:
    ~Win32Host() override { stop_audio(); }

    bool create(HINSTANCE instance, int show, int width, int height) {
        WNDCLASSEXW kind{};
        kind.cbSize = sizeof kind;
        kind.style = CS_HREDRAW | CS_VREDRAW;
        kind.lpfnWndProc = &Win32Host::procedure;
        kind.hInstance = instance;
        kind.hCursor = LoadCursorW(nullptr, reinterpret_cast<LPCWSTR>(IDC_ARROW));
        kind.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(1));  // packaging/windows/reader.rc.in
        kind.lpszClassName = L"DMCNativeReaderDesktop";
        if (RegisterClassExW(&kind) == 0) return false;
        RECT area{0, 0, width, height};
        AdjustWindowRect(&area, WS_OVERLAPPEDWINDOW, FALSE);
        window_ = CreateWindowExW(WS_EX_ACCEPTFILES, kind.lpszClassName, L"DMC Native Reader", WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT,
                                  area.right - area.left, area.bottom - area.top, nullptr, nullptr, instance, this);
        if (window_ == nullptr) return false;
        // The shell works in its own pixels; a dense screen shows each as a whole block.
        scale_ = std::clamp(static_cast<int>((GetDpiForWindow(window_) + 48U) / 96U), 1, 4);
        if (scale_ > 1) SetWindowPos(window_, nullptr, 0, 0, (area.right - area.left) * scale_, (area.bottom - area.top) * scale_, SWP_NOMOVE | SWP_NOZORDER);
        ShowWindow(window_, show);
        return true;
    }

    void attach(App* app) {
        app_ = app;
        RECT area{};
        if (app != nullptr && GetClientRect(window_, &area) != 0) app->resized(area.right / scale_, area.bottom / scale_);
    }

    int run(App& app) {
        auto last = std::chrono::steady_clock::now();
        while (true) {
            MSG message{};
            while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE) != 0) {
                if (message.message == WM_QUIT) return static_cast<int>(message.wParam);
                TranslateMessage(&message);
                DispatchMessageW(&message);
            }
            const auto now = std::chrono::steady_clock::now();
            const float seconds = std::chrono::duration<float>(now - last).count();
            last = now;
            app.tick(seconds);
            const auto spent = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - now).count();
            if (spent < 16) MsgWaitForMultipleObjects(0, nullptr, FALSE, static_cast<DWORD>(16 - spent), QS_ALLINPUT);
        }
    }

    void set_title(const std::string& text) override { SetWindowTextW(window_, wide(text).c_str()); }

    void present(const std::uint32_t* pixels, int width, int height) override {
        if (HDC target = GetDC(window_)) {
            paint(target, pixels, width, height);
            ReleaseDC(window_, target);
        }
    }

    void toggle_fullscreen() override {
        const LONG_PTR style = GetWindowLongPtrW(window_, GWL_STYLE);
        if ((style & WS_OVERLAPPEDWINDOW) != 0) {
            placement_.length = sizeof placement_;
            MONITORINFO monitor{};
            monitor.cbSize = sizeof monitor;
            if (GetWindowPlacement(window_, &placement_) == 0 || GetMonitorInfoW(MonitorFromWindow(window_, MONITOR_DEFAULTTONEAREST), &monitor) == 0) return;
            const RECT& r = monitor.rcMonitor;
            SetWindowLongPtrW(window_, GWL_STYLE, style & ~static_cast<LONG_PTR>(WS_OVERLAPPEDWINDOW));
            SetWindowPos(window_, HWND_TOP, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
        } else {
            SetWindowLongPtrW(window_, GWL_STYLE, style | WS_OVERLAPPEDWINDOW);
            SetWindowPlacement(window_, &placement_);
            SetWindowPos(window_, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
        }
    }
    void quit() override { PostMessageW(window_, WM_CLOSE, 0, 0); }

    DialogResult open_files(const std::string& title, bool many, std::vector<fs::path>* out) override {
        return dialog(CLSID_FileOpenDialog, title, {}, FOS_FILEMUSTEXIST | (many ? static_cast<DWORD>(FOS_ALLOWMULTISELECT) : DWORD{0}), out);
    }
    DialogResult save_file(const std::string& title, const std::string& name, fs::path* out) override {
        std::vector<fs::path> paths;
        const DialogResult result = dialog(CLSID_FileSaveDialog, title, name, FOS_OVERWRITEPROMPT, &paths);
        if (result == DialogResult::Chosen) *out = paths.front();
        return result;
    }
    DialogResult pick_folder(const std::string& title, fs::path* out) override {
        std::vector<fs::path> paths;
        const DialogResult result = dialog(CLSID_FileOpenDialog, title, {}, FOS_PICKFOLDERS, &paths);
        if (result == DialogResult::Chosen) *out = paths.front();
        return result;
    }

    bool play(std::uint32_t rate, std::uint32_t channels, AudioSource source) override {
        stop_audio();
        WAVEFORMATEX format{};
        format.wFormatTag = WAVE_FORMAT_PCM;
        format.nChannels = static_cast<WORD>(channels);
        format.nSamplesPerSec = rate;
        format.wBitsPerSample = 16;
        format.nBlockAlign = static_cast<WORD>(channels * 2U);
        format.nAvgBytesPerSec = rate * format.nBlockAlign;
        done_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (done_ == nullptr) return false;
        if (waveOutOpen(&wave_, WAVE_MAPPER, &format, reinterpret_cast<DWORD_PTR>(done_), 0, CALLBACK_EVENT) != MMSYSERR_NOERROR) {
            CloseHandle(done_);
            done_ = nullptr;
            wave_ = nullptr;
            return false;
        }
        stopping_ = false;
        sound_ = std::thread([this, channels, source = std::move(source)] {
            constexpr std::size_t kFrames = 2048;
            std::array<std::vector<std::int16_t>, 4> data;
            std::array<WAVEHDR, 4> headers{};
            bool ended = false;
            for (std::size_t i = 0; i < data.size(); ++i) data[i].resize(kFrames * channels);
            while (!stopping_) {
                bool busy = false;
                for (std::size_t i = 0; i < headers.size(); ++i) {
                    WAVEHDR& header = headers[i];
                    if ((header.dwFlags & WHDR_PREPARED) != 0U) {
                        if ((header.dwFlags & WHDR_DONE) == 0U) { busy = true; continue; }
                        waveOutUnprepareHeader(wave_, &header, sizeof header);
                        header = {};
                    }
                    const std::size_t frames = ended ? 0U : source(data[i].data(), kFrames);
                    if (frames == 0U) { ended = true; continue; }
                    header.lpData = reinterpret_cast<LPSTR>(data[i].data());
                    header.dwBufferLength = static_cast<DWORD>(frames * channels * sizeof(std::int16_t));
                    if (waveOutPrepareHeader(wave_, &header, sizeof header) != MMSYSERR_NOERROR ||
                        waveOutWrite(wave_, &header, sizeof header) != MMSYSERR_NOERROR) { ended = true; break; }
                    busy = true;
                }
                if (!busy) break;
                WaitForSingleObject(done_, 50);
            }
            waveOutReset(wave_);  // returns every block, then they can go
            for (WAVEHDR& header : headers)
                if ((header.dwFlags & WHDR_PREPARED) != 0U) waveOutUnprepareHeader(wave_, &header, sizeof header);
        });
        return true;
    }

    void stop_audio() override {
        stopping_ = true;
        if (done_ != nullptr) SetEvent(done_);
        if (sound_.joinable()) sound_.join();
        if (wave_ != nullptr) waveOutClose(wave_);
        if (done_ != nullptr) CloseHandle(done_);
        wave_ = nullptr;
        done_ = nullptr;
    }

    fs::path config_dir() override { return known(FOLDERID_RoamingAppData) / "DMC Native Reader"; }
    fs::path data_dir() override {
        const fs::path path = known(FOLDERID_LocalAppData) / "DMC Native Reader";
        std::error_code error;
        fs::create_directories(path, error);
        return path;
    }
    fs::path pictures_dir() override { return known(FOLDERID_Pictures) / "DMC Native Reader"; }
    const char* platform_name() const override { return "Windows (Win32)"; }
    bool draws_aside() const override { return true; }

private:
    static fs::path known(REFKNOWNFOLDERID id) {
        PWSTR text = nullptr;
        fs::path path = L".";
        if (SUCCEEDED(SHGetKnownFolderPath(id, 0, nullptr, &text)) && text != nullptr) path = text;
        CoTaskMemFree(text);
        return path;
    }

    DialogResult dialog(REFCLSID kind, const std::string& title, const std::string& name, DWORD wanted, std::vector<fs::path>* out) {
        IFileDialog* box = nullptr;
        if (FAILED(CoCreateInstance(kind, nullptr, CLSCTX_INPROC_SERVER, IID_IFileDialog, reinterpret_cast<void**>(&box)))) return DialogResult::Unavailable;
        DWORD options = 0;
        box->GetOptions(&options);
        box->SetOptions(options | wanted | FOS_FORCEFILESYSTEM);
        box->SetTitle(wide(title).c_str());
        if (!name.empty()) box->SetFileName(wide(name).c_str());
        in_dialog_ = true;
        const HRESULT shown = box->Show(window_);
        in_dialog_ = false;
        if (SUCCEEDED(shown)) {
            const auto add = [&](IShellItem* item) {
                PWSTR path = nullptr;
                if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)) && path != nullptr) out->emplace_back(path);
                CoTaskMemFree(path);
            };
            IFileOpenDialog* open = nullptr;
            IShellItemArray* items = nullptr;
            IShellItem* item = nullptr;
            if ((wanted & FOS_ALLOWMULTISELECT) != 0U && SUCCEEDED(box->QueryInterface(IID_IFileOpenDialog, reinterpret_cast<void**>(&open))) && SUCCEEDED(open->GetResults(&items))) {
                DWORD count = 0;
                items->GetCount(&count);
                for (DWORD i = 0; i < count; ++i)
                    if (SUCCEEDED(items->GetItemAt(i, &item))) { add(item); item->Release(); }
            } else if (SUCCEEDED(box->GetResult(&item))) {
                add(item);
                item->Release();
            }
            if (items != nullptr) items->Release();
            if (open != nullptr) open->Release();
        }
        box->Release();
        return out->empty() ? DialogResult::Cancelled : DialogResult::Chosen;
    }

    void paint(HDC target, const std::uint32_t* pixels, int width, int height) const {
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof info.bmiHeader;
        info.bmiHeader.biWidth = width;
        info.bmiHeader.biHeight = -height;  // rows top down
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        info.bmiHeader.biCompression = BI_RGB;
        SetStretchBltMode(target, COLORONCOLOR);
        StretchDIBits(target, 0, 0, width * scale_, height * scale_, 0, 0, width, height, pixels, &info, DIB_RGB_COLORS, SRCCOPY);
    }

    // Letters by virtual key, so that shortcuts work on a Cyrillic layout too.
    static int key_of(WPARAM key) {
        if ((key >= 'A' && key <= 'Z')) return static_cast<int>(key) + 32;
        if (key >= '0' && key <= '9') return static_cast<int>(key);
        switch (key) {
            case VK_BACK: return kKeyBackspace;
            case VK_TAB: return kKeyTab;
            case VK_RETURN: return kKeyEnter;
            case VK_ESCAPE: return kKeyEscape;
            case VK_SPACE: return kKeySpace;
            case VK_LEFT: return kKeyLeft;
            case VK_RIGHT: return kKeyRight;
            case VK_UP: return kKeyUp;
            case VK_DOWN: return kKeyDown;
            case VK_PRIOR: return kKeyPageUp;
            case VK_NEXT: return kKeyPageDown;
            case VK_F11: return kKeyF11;
            case VK_OEM_4: return '[';
            case VK_OEM_6: return ']';
            case VK_OEM_COMMA: return ',';
            case VK_OEM_PERIOD: return '.';
            default: return kKeyNone;
        }
    }

    void mouse(MouseButton button, bool down, LPARAM at) {
        const int x = GET_X_LPARAM(at) / scale_, y = GET_Y_LPARAM(at) / scale_;
        if (down) {
            SetCapture(window_);
            app_->mouse_down(button, x, y, GetKeyState(VK_SHIFT) < 0, GetKeyState(VK_CONTROL) < 0);
        } else {
            app_->mouse_up(button, x, y);
            if (GetCapture() == window_) ReleaseCapture();
        }
    }

    static LRESULT CALLBACK procedure(HWND window, UINT message, WPARAM w, LPARAM l) {
        if (message == WM_NCCREATE) {
            const auto* created = reinterpret_cast<const CREATESTRUCTW*>(l);
            SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(created->lpCreateParams));
        }
        auto* self = reinterpret_cast<Win32Host*>(GetWindowLongPtrW(window, GWLP_USERDATA));
        if (message == WM_DESTROY) {
            PostQuitMessage(0);
            return 0;
        }
        if (message == WM_ERASEBKGND) return 1;
        if (self == nullptr || self->app_ == nullptr) return DefWindowProcW(window, message, w, l);
        App& app = *self->app_;
        switch (message) {
            case WM_PAINT: {
                PAINTSTRUCT area{};
                self->paint(BeginPaint(window, &area), app.canvas().data(), app.canvas().width(), app.canvas().height());
                EndPaint(window, &area);
                return 0;
            }
            case WM_GETMINMAXINFO:
                reinterpret_cast<MINMAXINFO*>(l)->ptMinTrackSize = POINT{640, 440};
                return 0;
            case WM_SIZE:
                if (w != SIZE_MINIMIZED) {
                    app.resized(LOWORD(l) / self->scale_, HIWORD(l) / self->scale_);
                    // Dragging the border runs the system's own loop: draw here,
                    // except under a dialog the shell itself is waiting for.
                    if (!self->in_dialog_) app.tick(0.0F);
                }
                return 0;
            case WM_KEYDOWN:
                if ((l & (1L << 30)) != 0) return 0;  // a repeat
                if (const int key = key_of(w); key != kKeyNone) app.key_down(key, GetKeyState(VK_CONTROL) < 0);
                return 0;
            case WM_KEYUP:
                if (const int key = key_of(w); key != kKeyNone) app.key_up(key);
                return 0;
            case WM_KILLFOCUS:
                for (const int key : {int{'w'}, int{'a'}, int{'s'}, int{'d'}, int{kKeyLeft}, int{kKeyRight}, int{kKeyUp}, int{kKeyDown}}) app.key_up(key);
                return 0;
            case WM_LBUTTONDOWN: self->mouse(MouseButton::Left, true, l); return 0;
            case WM_LBUTTONUP: self->mouse(MouseButton::Left, false, l); return 0;
            case WM_MBUTTONDOWN: self->mouse(MouseButton::Middle, true, l); return 0;
            case WM_MBUTTONUP: self->mouse(MouseButton::Middle, false, l); return 0;
            case WM_RBUTTONDOWN: self->mouse(MouseButton::Right, true, l); return 0;
            case WM_RBUTTONUP: self->mouse(MouseButton::Right, false, l); return 0;
            case WM_MOUSEMOVE: app.mouse_moved(GET_X_LPARAM(l) / self->scale_, GET_Y_LPARAM(l) / self->scale_); return 0;
            case WM_MOUSEWHEEL: {
                POINT at{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
                ScreenToClient(window, &at);
                app.wheel(at.x / self->scale_, at.y / self->scale_, static_cast<float>(GET_WHEEL_DELTA_WPARAM(w)) / static_cast<float>(WHEEL_DELTA), (GET_KEYSTATE_WPARAM(w) & MK_CONTROL) != 0);
                return 0;
            }
            case WM_DROPFILES: {
                auto* drop = reinterpret_cast<HDROP>(w);
                POINT at{};
                DragQueryPoint(drop, &at);
                std::vector<fs::path> paths;
                const UINT count = DragQueryFileW(drop, 0xFFFFFFFFU, nullptr, 0);
                for (UINT i = 0; i < count; ++i) {
                    std::wstring name(DragQueryFileW(drop, i, nullptr, 0) + 1U, L'\0');
                    name.resize(DragQueryFileW(drop, i, name.data(), static_cast<UINT>(name.size())));
                    paths.emplace_back(name);
                }
                DragFinish(drop);
                app.mouse_moved(at.x / self->scale_, at.y / self->scale_);
                app.dropped(paths);
                return 0;
            }
            default: return DefWindowProcW(window, message, w, l);
        }
    }

    HWND window_{};
    App* app_{};
    bool in_dialog_{};
    int scale_{1};
    WINDOWPLACEMENT placement_{};
    HWAVEOUT wave_{};
    HANDLE done_{};
    std::thread sound_;
    std::atomic<bool> stopping_{false};
};

}  // namespace
}  // namespace dmc_desktop

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int show) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    int result = 1;
    {
        dmc_desktop::Win32Host host;
        constexpr int width = 1280, height = 800;
        if (host.create(instance, show, width, height)) {
            dmc_desktop::install_gpu();
            dmc_desktop::App app{host, width, height};
            host.attach(&app);
            int count = 0;
            if (LPWSTR* arguments = CommandLineToArgvW(GetCommandLineW(), &count)) {
                if (count > 1) app.open(dmc_desktop::fs::path{arguments[1]});
                LocalFree(arguments);
            }
            result = host.run(app);
            host.attach(nullptr);
        }
    }
    if (SUCCEEDED(com)) CoUninitialize();
    return result;
}
