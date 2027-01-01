#include "dmcresource/spider/phone_camera.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <optional>
#include <random>
#include <string_view>
#include <thread>
#include <utility>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#include <cerrno>
#endif

#include "dmcresource/camera_control.h"
#include "dmcresource/session_lock.h"
#include "dmcresource/view_renderer.h"
#include "dmcresource/spider/camera.h"
#include "dmcresource/spider/camera_files.h"
#include "dmcresource/spider/qr_code.h"
#include "dmcresource/spider/shared_scene.h"
#include "phone_page.h"

namespace dmcresource::spider::phone {
namespace {

using Clock = std::chrono::steady_clock;

#if defined(_WIN32)
using Socket = SOCKET;
constexpr Socket kNone = INVALID_SOCKET;
using Poll = WSAPOLLFD;
void close_socket(Socket s) noexcept { ::closesocket(s); }
bool would_block() noexcept { return ::WSAGetLastError() == WSAEWOULDBLOCK; }
int wait_for(std::vector<Poll>& on, int ms) noexcept { return ::WSAPoll(on.data(), static_cast<ULONG>(on.size()), ms); }
void unblock(Socket s) noexcept { u_long on = 1; (void)::ioctlsocket(s, FIONBIO, &on); }
struct Network final {
    Network() { WSADATA data; ready = ::WSAStartup(MAKEWORD(2, 2), &data) == 0; }
    ~Network() { if (ready) ::WSACleanup(); }
    bool ready{};
};
bool network() { static const Network one; return one.ready; }
constexpr int kSendFlags = 0;
#else
using Socket = int;
constexpr Socket kNone = -1;
using Poll = pollfd;
void close_socket(Socket s) noexcept { ::close(s); }
bool would_block() noexcept { return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR; }
int wait_for(std::vector<Poll>& on, int ms) noexcept { return ::poll(on.data(), static_cast<nfds_t>(on.size()), ms); }
void unblock(Socket s) noexcept { (void)::fcntl(s, F_SETFL, ::fcntl(s, F_GETFL, 0) | O_NONBLOCK); }
bool network() { return true; }
#if defined(MSG_NOSIGNAL)
constexpr int kSendFlags = MSG_NOSIGNAL;
#else
constexpr int kSendFlags = 0;
#endif
#endif

// 192.168, then 10, then 172.16..31; anything else is not a home network.
int private_rank(std::uint32_t host) noexcept {
    if ((host >> 16U) == 0xC0A8U) return 0;
    if ((host >> 24U) == 10U) return 1;
    if ((host >> 20U) == 0xAC1U) return 2;
    return -1;
}

std::string dotted(std::uint32_t host) {
    return std::to_string(host >> 24U) + "." + std::to_string((host >> 16U) & 255U) + "." + std::to_string((host >> 8U) & 255U) + "." +
           std::to_string(host & 255U);
}

// A key nobody can guess: 128 bits.
std::string new_key() {
    std::random_device chance;
    std::string out;
    for (int i = 0; i < 4; ++i) {
        const auto word = static_cast<std::uint32_t>(chance());
        for (int shift = 28; shift >= 0; shift -= 4) out += "0123456789abcdef"[(word >> static_cast<unsigned>(shift)) & 15U];
    }
    return out;
}

// Takes as long whatever is wrong with it.
bool same_key(std::string_view a, std::string_view b) noexcept {
    if (a.size() != b.size() || a.empty()) return false;
    unsigned differs = 0;
    for (std::size_t i = 0; i < a.size(); ++i) differs |= static_cast<unsigned>(a[i] ^ b[i]);
    return differs == 0U;
}

struct Message final {
    touch::Phase phase{};
    std::int64_t changed{};
    std::vector<touch::Finger> fingers;
    std::int64_t at{};       // the phone's milliseconds
    double lag{};            // our clock less the phone's, as it arrived
    int width{1}, height{1};
    bool reset{};
};

constexpr std::size_t kMostBody = 16U * 1024U, kMostHead = 8U * 1024U, kMostClients = 8U, kMostWaiting = 1024U;
constexpr int kMostFingers = 10;
// What the phone's Reader begins its messages with; a browser never does.
constexpr std::string_view kReader = "R1\n";
// A line of the phone's Reader with one of its buttons; and what asks for a
// picture, from the browser or the Reader: "P1\n<the last one's number> <longest
// side>" or "P1\nphoto <the last one's number>". The answer is a line, "<number>
// <flags> <photo's number>", and the JPEG when there is a newer one.
constexpr std::string_view kButton = "B ", kPicture = "P1\n", kPhotoWord = "photo";
constexpr std::string_view kButtons = "pnbfv";
constexpr int kPictureQuality = 78, kPhotoQuality = 95, kLeastSide = 320, kMostSide = 1920;
constexpr std::chrono::milliseconds kPictureEvery{30};
constexpr std::size_t kMostPicture = 128U * 1024U * 1024U;

// The next whole number of a line, within what a screen can give.
std::optional<std::int64_t> number(std::string_view* text) noexcept {
    while (!text->empty() && text->front() == ' ') text->remove_prefix(1);
    std::int64_t value = 0;
    const auto [end, error] = std::from_chars(text->data(), text->data() + text->size(), value);
    if (error != std::errc{} || value < -1'000'000'000'000'000LL || value > 1'000'000'000'000'000LL) return std::nullopt;
    text->remove_prefix(static_cast<std::size_t>(end - text->data()));
    return value;
}

}  // namespace

struct Camera::Impl final {
    struct Client final {
        Socket socket{kNone};
        std::string peer, in, out;
        bool last{};             // close once `out` is gone
        Clock::time_point heard{};
    };
    struct Reply final { int code{200}; std::string_view type{"text/plain; charset=utf-8"}; std::string body; };

    std::mutex lock;
    std::thread worker;
    std::atomic<bool> leave{};
    Socket listener{kNone};
    // Under `lock`:
    State state{State::off};
    std::string line, address, phone, code_key, session_key;
    Limits limits;
    Clock::time_point until{}, heard{};
    std::vector<Message> waiting;
    std::string presses;
    bool reader{};               // the phone's Reader, not its browser
    // The view for the phone's screen, drawn only as fast as it is taken.
    struct Image final { std::vector<std::uint8_t> rgba; int width{}, height{}; };
    std::shared_ptr<const Image> image;
    std::shared_ptr<const std::vector<std::uint8_t>> photo;
    std::int64_t image_number{}, taken_number{}, photo_number{};
    Clock::time_point asked{}, shown{};   // for a picture; the last one
    int side{};
    bool plays{}, records{};
    // The server's thread only:
    std::vector<std::uint8_t> jpeg;
    std::int64_t jpeg_number{};
    std::shared_ptr<shared_scene::Sync> scene;  // the drawing thread keeps its own hold of it
    int addresses{};
    // The caller's thread only:
    touch::Recogniser fingers;
    touch::Surface surface;
    bool holding{};              // fingers may be down in the recogniser
    double latest{};
    std::optional<double> lag;
    // Fingers on another program's camera: its orbit, and the camera they last put there.
    struct Turning final { touch::View view; Vec3 pivot{}; float distance{}; shared_scene::Pose put; };
    std::optional<Turning> turning;

    ~Impl() { halt(); }

    void halt() {
        leave = true;
        if (worker.joinable()) worker.join();
        if (listener != kNone) close_socket(std::exchange(listener, kNone));
        leave = false;
    }

    void end(std::string why) {  // under lock
        state = State::ended;
        line = std::move(why);
        address.clear();
        code_key.clear();
        session_key.clear();
        waiting.clear();
        presses.clear();
        scene.reset();
        image.reset();
        photo.reset();
    }

    [[nodiscard]] std::string moves() const {
        return reader ? "The Reader on the phone at " + phone + " is the camera of this scene and sees its picture."
                      : "The phone at " + phone + " moves the camera.";
    }

    void look_at_the_clock() {  // under lock
        const auto now = Clock::now();
        if (state == State::waiting && now >= until) end("No phone came in time. Make a new code to try again.");
        else if (state == State::asking && (now >= until || now - heard > limits.silence * 4)) end("The phone left before it was allowed.");
        else if (state == State::connected && now - heard > limits.silence) {
            state = State::silent;
            line = "The phone is silent: its screen is off, or the network is gone. The view is yours until it is back.";
        }
        if (state == State::silent && now - heard > limits.lost) end("The phone was gone for too long. The session has ended.");
        if ((state == State::connected || state == State::silent) && now >= until) end("The session's time is over.");
    }

    // ---- The server's thread ----------------------------------------------

    [[nodiscard]] std::string_view word() const noexcept {
        switch (state) {
            case State::asking: return "asking";
            case State::connected: case State::silent: return "on";
            default: return "ended";
        }
    }

    bool read_touches(std::string_view body) {  // under lock
        // "w h", then a line per message: "r" reset, "e" end, or
        // "phase changed ms (id x y)...", x and y in tenths of a pixel.
        const auto line_of = [&body] {
            const auto end = body.find('\n');
            const auto out = body.substr(0, end);
            body.remove_prefix(end == std::string_view::npos ? body.size() : end + 1U);
            return out;
        };
        auto first = line_of();
        const auto width = number(&first), height = number(&first);
        if (!width || !height || *width < 1 || *height < 1 || *width > 20'000 || *height > 20'000) return false;
        const double now = std::chrono::duration<double>(Clock::now().time_since_epoch()).count();
        std::vector<Message> fresh;
        while (!body.empty()) {
            auto text = line_of();
            if (text.empty()) continue;
            Message m;
            m.width = static_cast<int>(*width);
            m.height = static_cast<int>(*height);
            if (text == "e") {
                end("The phone ended the session.");
                return true;
            }
            if (text.size() == 1U && kButtons.find(text.front()) != std::string_view::npos) {
                if (state == State::connected && presses.size() < 16U) presses += text;
                continue;
            }
            if (text == "r") {
                m.reset = true;
                fresh.push_back(std::move(m));
                continue;
            }
            const auto phase = number(&text), changed = number(&text), at = number(&text);
            if (!phase || !changed || !at || *phase < 0 || *phase > 3) return false;
            m.phase = static_cast<touch::Phase>(*phase);
            m.changed = *changed;
            m.at = *at;
            m.lag = now - static_cast<double>(*at) / 1000.0;
            while (!text.empty()) {
                const auto id = number(&text), x = number(&text), y = number(&text);
                if (!id || !x || !y || static_cast<int>(m.fingers.size()) == kMostFingers || std::abs(*x) > 400'000 || std::abs(*y) > 400'000)
                    return false;
                m.fingers.push_back({*id, static_cast<float>(*x) / 10.0F, static_cast<float>(*y) / 10.0F});
            }
            fresh.push_back(std::move(m));
        }
        if (state != State::connected) return true;
        // Nobody drew for a while: what is too old to follow is dropped whole.
        if (waiting.size() + fresh.size() > kMostWaiting) {
            waiting.clear();
            Message let_go;
            let_go.phase = touch::Phase::cancel;
            waiting.push_back(std::move(let_go));
            return true;
        }
        for (auto& m : fresh) waiting.push_back(std::move(m));
        return true;
    }

    Reply picture_for(std::string_view path, std::string_view body) {
        std::shared_ptr<const Image> fresh;
        std::shared_ptr<const std::vector<std::uint8_t>> taken;
        std::int64_t number_now = 0, last = 0;
        std::string line_now;
        {
            const std::scoped_lock guard(lock);
            look_at_the_clock();
            if (!same_key(path.substr(3), session_key)) return {403, "text/plain; charset=utf-8", "ended"};
            // Who looks is there, whether or not the camera moves.
            heard = Clock::now();
            if (state == State::silent) {
                state = State::connected;
                line = moves();
            }
            const bool wants_photo = body.starts_with(kPhotoWord);
            if (wants_photo) body.remove_prefix(kPhotoWord.size());
            const auto seen = number(&body);
            const auto longest = wants_photo ? std::optional<std::int64_t>{0} : number(&body);
            if (!seen || !longest) return {400, "text/plain; charset=utf-8", "not understood"};
            last = *seen;
            const bool on = state == State::connected;
            line_now = std::to_string(on ? image_number : 0) + " " + std::to_string((records ? 1 : 0) | (plays ? 2 : 0)) + " " + std::to_string(photo_number) + "\n";
            if (on && wants_photo) {
                if (photo_number > last) taken = photo;
            } else if (on) {
                asked = Clock::now();
                side = static_cast<int>(std::clamp<std::int64_t>(*longest, kLeastSide, kMostSide));
                number_now = taken_number = image_number;
                if (number_now != last) fresh = image;
            }
        }
        // Encoding keeps nobody else waiting.
        if (taken) line_now.append(taken->begin(), taken->end());
        if (fresh) {
            if (jpeg_number != number_now) {
                jpeg = encode_jpeg(fresh->rgba, fresh->width, fresh->height, kPictureQuality);
                jpeg_number = number_now;
            }
            line_now.append(jpeg.begin(), jpeg.end());
        }
        return {200, "application/octet-stream", std::move(line_now)};
    }

    Reply answer_to(std::string_view method, std::string_view path, std::string_view body, const std::string& peer) {
        if (path.starts_with("/s/") && method == "POST" && body.starts_with(kPicture)) return picture_for(path, body.substr(kPicture.size()));
        const std::scoped_lock guard(lock);
        look_at_the_clock();
        if (path.starts_with("/k/")) {
            const auto rest = path.substr(3);
            const bool join = rest.ends_with("/join");
            const auto key = join ? rest.substr(0, rest.size() - 5U) : rest;
            if (!same_key(key, code_key)) return {404, "text/html; charset=utf-8", std::string{kPhoneGone}};
            if (!join) return method == "GET" ? Reply{200, "text/html; charset=utf-8", std::string{kPhonePage}} : Reply{405, {}, {}};
            if (method != "POST") return {405, {}, {}};
            if (state != State::waiting) return {410, "text/plain; charset=utf-8", "used"};
            session_key = new_key();
            state = State::asking;
            phone = peer;
            heard = Clock::now();
            until = heard + limits.waiting;
            address.clear();
            reader = body == kReader;
            line = reader ? "The Reader on a phone at " + peer + " asks to be the camera here and to see the picture." : "A phone at " + peer + " asks to move the camera and to see the picture.";
            return {200, "text/plain; charset=utf-8", session_key};
        }
        if (path.starts_with("/s/")) {
            if (method != "POST") return {405, {}, {}};
            if (!same_key(path.substr(3), session_key)) return {403, "text/plain; charset=utf-8", "ended"};
            heard = Clock::now();
            if (state == State::silent) {
                state = State::connected;
                line = moves();
            }
            if (body.starts_with(kReader)) {
                body.remove_prefix(kReader.size());
                if (body == "end") {
                    end("The phone ended the session.");
                    return {200, "text/plain; charset=utf-8", "ended"};
                }
                if (!reader && state != State::ended) {
                    // The browser's session handed on to the Reader, which can do more: asked anew.
                    reader = true;
                    waiting.clear();
                    state = State::asking;
                    until = heard + limits.waiting;
                    line = "The Reader on the phone at " + phone + " asks to be the camera here and to see the picture.";
                }
                if (state != State::connected || !scene) return {200, "text/plain; charset=utf-8", std::string{word()} + "\n"};
                while (body.starts_with(kButton) && body.size() >= 4U && body[3] == '\n') {
                    if (kButtons.find(body[2]) != std::string_view::npos && presses.size() < 16U) presses += body[2];
                    body.remove_prefix(4);
                }
                if (!body.empty() && !scene->hear(body)) return {400, "text/plain; charset=utf-8", "not understood"};
                return {200, "text/plain; charset=utf-8", "on\n" + scene->say()};
            }
            if (reader) return {200, "text/plain; charset=utf-8", state == State::ended ? "ended" : "moved"};
            if (!read_touches(body)) return {400, "text/plain; charset=utf-8", "not understood"};
            return {200, "text/plain; charset=utf-8", std::string{word()}};
        }
        return {404, "text/html; charset=utf-8", std::string{kPhoneGone}};
    }

    static std::string head_value(std::string_view head, std::string_view name) {
        while (!head.empty()) {
            const auto end = head.find("\r\n");
            const auto row = head.substr(0, end);
            head.remove_prefix(end == std::string_view::npos ? head.size() : end + 2U);
            if (row.size() <= name.size() || row[name.size()] != ':') continue;
            bool same = true;
            for (std::size_t i = 0; i < name.size() && same; ++i) same = (static_cast<unsigned char>(row[i]) | 0x20U) == static_cast<unsigned char>(name[i]);
            if (!same) continue;
            auto value = row.substr(name.size() + 1U);
            while (!value.empty() && value.front() == ' ') value.remove_prefix(1);
            return std::string{value};
        }
        return {};
    }

    // False: this client is done with.
    bool serve(Client& c) {
        while (!c.last) {
            const auto end = c.in.find("\r\n\r\n");
            if (end == std::string::npos) return c.in.size() <= kMostHead;
            if (end > kMostHead) return false;
            const std::string_view head{c.in.data(), end};
            std::size_t size = 0;
            const std::string length = head_value(head, "content-length");
            if (!length.empty()) {
                const auto [at, error] = std::from_chars(length.data(), length.data() + length.size(), size);
                if (error != std::errc{} || at != length.data() + length.size() || size > kMostBody) return false;
            }
            if (!head_value(head, "transfer-encoding").empty()) return false;
            if (c.in.size() < end + 4U + size) return true;
            const auto first = head.substr(0, head.find("\r\n"));
            const auto a = first.find(' '), b = first.rfind(' ');
            if (a == std::string_view::npos || a == b || !first.substr(b + 1U).starts_with("HTTP/1.")) return false;
            Reply r = answer_to(first.substr(0, a), first.substr(a + 1U, b - a - 1U), std::string_view{c.in}.substr(end + 4U, size), c.peer);
            c.last = head_value(head, "connection") == "close";
            const char* said = r.code == 200 ? "OK" : r.code == 403 ? "Forbidden" : r.code == 404 ? "Not Found" : r.code == 405 ? "Method Not Allowed"
                               : r.code == 410 ? "Gone" : "Bad Request";
            c.out += "HTTP/1.1 " + std::to_string(r.code) + " " + said + "\r\nContent-Type: " +
                     std::string{r.type.empty() ? std::string_view{"text/plain"} : r.type} + "\r\nContent-Length: " + std::to_string(r.body.size()) +
                     "\r\nCache-Control: no-store\r\nReferrer-Policy: no-referrer\r\nX-Content-Type-Options: nosniff\r\nX-Frame-Options: DENY\r\n"
                     "Content-Security-Policy: default-src 'none'; style-src 'unsafe-inline'; script-src 'unsafe-inline'; connect-src 'self'; img-src blob:\r\n"
                     "Connection: " + (c.last ? "close" : "keep-alive") + "\r\n\r\n" + r.body;
            c.in.erase(0, end + 4U + size);
        }
        return true;
    }

    void run() {
        std::vector<Client> clients;
        std::vector<Poll> on;
        std::optional<Clock::time_point> over;
        while (!leave) {
            on.clear();
            on.push_back({listener, POLLIN, 0});
            for (const Client& c : clients) on.push_back({c.socket, static_cast<short>(c.out.empty() ? POLLIN : POLLIN | POLLOUT), 0});
            const std::size_t known = clients.size();
            if (wait_for(on, 50) < 0 && !would_block()) std::this_thread::sleep_for(std::chrono::milliseconds{50});
            const auto now = Clock::now();
            {
                const std::scoped_lock guard(lock);
                look_at_the_clock();
                // The phone is told once more, then nothing listens.
                if (state == State::ended && !over) over = now + std::chrono::seconds{3};
                if (over && now >= *over) break;
            }
            for (std::size_t i = 0; i < known; ++i) {
                Client& c = clients[i];
                const auto what = on[i + 1U].revents;
                bool keep = (what & (POLLERR | POLLNVAL)) == 0;
                if (keep && (what & (POLLIN | POLLHUP)) != 0) {
                    char block[4096];
                    const auto got = ::recv(c.socket, block, sizeof block, 0);
                    if (got > 0) {
                        c.in.append(block, static_cast<std::size_t>(got));
                        c.heard = now;
                        keep = serve(c);
                    } else {
                        keep = got < 0 && would_block();
                    }
                }
                if (keep && !c.out.empty()) {
                    const auto sent = ::send(c.socket, c.out.data(), static_cast<int>(c.out.size()), kSendFlags);
                    if (sent > 0) c.out.erase(0, static_cast<std::size_t>(sent));
                    else if (sent < 0 && !would_block()) keep = false;
                }
                if (c.last && c.out.empty()) keep = false;
                if (now - c.heard > std::chrono::seconds{20}) keep = false;
                if (!keep) close_socket(std::exchange(c.socket, kNone));
            }
            std::erase_if(clients, [](const Client& c) { return c.socket == kNone; });
            if ((on.front().revents & POLLIN) == 0) continue;
            sockaddr_in from{};
            socklen_t size = sizeof from;
            const Socket fresh = ::accept(listener, reinterpret_cast<sockaddr*>(&from), &size);
            if (fresh == kNone) continue;
            if (clients.size() >= kMostClients) {
                close_socket(fresh);
                continue;
            }
            unblock(fresh);
            const int yes = 1;
            (void)::setsockopt(fresh, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&yes), sizeof yes);
#if defined(SO_NOSIGPIPE)
            (void)::setsockopt(fresh, SOL_SOCKET, SO_NOSIGPIPE, &yes, sizeof yes);
#endif
            Client c;
            c.socket = fresh;
            c.peer = dotted(ntohl(from.sin_addr.s_addr));
            c.heard = now;
            clients.push_back(std::move(c));
        }
        for (const Client& c : clients) close_socket(c.socket);
        close_socket(std::exchange(listener, kNone));
    }
};

std::vector<std::string> local_addresses() {
    struct Found final { int rank; std::string text; };
    std::vector<Found> found;
#if defined(_WIN32)
    if (!network()) return {};
    ULONG size = 32U * 1024U;
    std::vector<std::uint64_t> room;
    ULONG result = ERROR_BUFFER_OVERFLOW;
    for (int tries = 0; tries < 4 && result == ERROR_BUFFER_OVERFLOW; ++tries) {
        room.resize(size / sizeof(std::uint64_t) + 1U);
        result = ::GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER | GAA_FLAG_INCLUDE_GATEWAYS,
                                        nullptr, reinterpret_cast<IP_ADAPTER_ADDRESSES*>(room.data()), &size);
    }
    if (result != NO_ERROR) return {};
    for (const auto* a = reinterpret_cast<const IP_ADAPTER_ADDRESSES*>(room.data()); a != nullptr; a = a->Next) {
        if (a->OperStatus != IfOperStatusUp || a->IfType == IF_TYPE_SOFTWARE_LOOPBACK) continue;
        // A machine's virtual networks have no way out of them.
        const int away = a->FirstGatewayAddress != nullptr ? 0 : 10;
        for (const auto* u = a->FirstUnicastAddress; u != nullptr; u = u->Next) {
            if (u->Address.lpSockaddr == nullptr || u->Address.lpSockaddr->sa_family != AF_INET) continue;
            const auto host = static_cast<std::uint32_t>(ntohl(reinterpret_cast<const sockaddr_in*>(u->Address.lpSockaddr)->sin_addr.s_addr));
            if (const int rank = private_rank(host); rank >= 0) found.push_back({away + rank, dotted(host)});
        }
    }
#else
    ifaddrs* all = nullptr;
    if (::getifaddrs(&all) != 0) return {};
    for (const ifaddrs* a = all; a != nullptr; a = a->ifa_next) {
        if (a->ifa_addr == nullptr || a->ifa_addr->sa_family != AF_INET || (a->ifa_flags & IFF_UP) == 0U || (a->ifa_flags & IFF_LOOPBACK) != 0U) continue;
        const std::string_view name{a->ifa_name};
        // Wi-Fi and cable first; a phone's hotspot; then what containers, virtual machines and tunnels make.
        int away = 5;
        if (name.starts_with("wl") || name.starts_with("en") || name.starts_with("eth")) away = 0;
        else if (name.starts_with("ap") || name.starts_with("swlan") || name.starts_with("bridge")) away = 3;
        else for (const std::string_view made : {"docker", "br-", "veth", "virbr", "vmnet", "utun", "tun", "rmnet", "pdp"}) if (name.starts_with(made)) away = 10;
        const auto host = static_cast<std::uint32_t>(ntohl(reinterpret_cast<const sockaddr_in*>(a->ifa_addr)->sin_addr.s_addr));
        if (const int rank = private_rank(host); rank >= 0) found.push_back({away + rank, dotted(host)});
    }
    ::freeifaddrs(all);
#endif
    std::ranges::stable_sort(found, {}, &Found::rank);
    std::vector<std::string> out;
    for (auto& f : found) if (std::ranges::find(out, f.text) == out.end()) out.push_back(std::move(f.text));
    return out;
}

Camera::Camera() : impl_(std::make_unique<Impl>()) {}
Camera::~Camera() = default;

bool Camera::start(int which, const Limits& limits, const std::string& only) {
    Impl& me = *impl_;
    me.halt();
    const auto all = only.empty() ? local_addresses() : std::vector<std::string>{only};
    const std::scoped_lock guard(me.lock);
    me.addresses = static_cast<int>(all.size());
    me.phone.clear();
    me.limits = limits;
    if (!network() || all.empty()) {
        me.end("This device is in no local network. Join the same Wi-Fi as the phone and try again.");
        return false;
    }
    const std::string& host = all[static_cast<std::size_t>(std::max(which, 0)) % all.size()];
    sockaddr_in at{};
    at.sin_family = AF_INET;
    socklen_t size = sizeof at;
    me.listener = ::socket(AF_INET, SOCK_STREAM, 0);
    if (me.listener == kNone || ::inet_pton(AF_INET, host.c_str(), &at.sin_addr) != 1 ||
        ::bind(me.listener, reinterpret_cast<const sockaddr*>(&at), sizeof at) != 0 || ::listen(me.listener, 8) != 0 ||
        ::getsockname(me.listener, reinterpret_cast<sockaddr*>(&at), &size) != 0) {
        if (me.listener != kNone) close_socket(std::exchange(me.listener, kNone));
        me.end("The system did not let the Reader listen on " + host + ".");
        return false;
    }
    unblock(me.listener);
    me.waiting.clear();
    me.presses.clear();
    me.reader = false;
    me.scene.reset();
    me.image.reset();
    me.photo.reset();
    me.image_number = me.taken_number = me.photo_number = me.jpeg_number = 0;
    me.shown = {};  // the one before showed its last picture a moment ago
    me.turning.reset();
    me.asked = {};
    me.session_key.clear();
    me.code_key = new_key();
    me.address = "http://" + host + ":" + std::to_string(ntohs(at.sin_port)) + "/k/" + me.code_key;
    me.state = State::waiting;
    me.line = "Scan the code with the phone's camera. The phone has to be in the same Wi-Fi.";
    me.until = Clock::now() + limits.waiting;
    me.worker = std::thread([&me] { try { me.run(); } catch (...) { const std::scoped_lock held(me.lock); me.end("The connection failed."); } });
    return true;
}

void Camera::answer(bool allow) {
    Impl& me = *impl_;
    const std::scoped_lock guard(me.lock);
    me.look_at_the_clock();
    if (me.state != State::asking) return;
    if (!allow) return me.end("The phone was refused.");
    me.state = State::connected;
    if (me.reader) me.scene = std::make_shared<shared_scene::Sync>(true);
    me.line = me.moves();
    me.heard = Clock::now();
    me.until = me.heard + me.limits.session;
}

void Camera::stop() {
    // The server stays for the moment it takes to tell the phone.
    const std::scoped_lock guard(impl_->lock);
    if (impl_->state != State::off && impl_->state != State::ended) impl_->end("The session was ended here.");
}

Status Camera::status() {
    Impl& me = *impl_;
    const std::scoped_lock guard(me.lock);
    me.look_at_the_clock();
    Status out{me.state, me.line, me.address, me.phone, 0, me.addresses};
    if (me.state != State::off && me.state != State::ended)
        out.seconds_left = static_cast<int>(std::max<long long>(0, std::chrono::duration_cast<std::chrono::seconds>(me.until - Clock::now()).count()));
    return out;
}

actions::Menu Camera::menu() {
    const Status now = status();
    actions::Menu out{.title = "Phone as camera", .message = now.line, .items = {}};
    const auto add = [&out](Button id, const char* label) { out.items.push_back({static_cast<int>(id), label, {}}); };
    const auto left = [&](const char* what) {
        // By the minute: a window that changes every second only distracts.
        const int minutes = (now.seconds_left + 59) / 60;
        out.message += std::string{"\n"} + what + std::to_string(minutes) + (minutes == 1 ? " minute." : " minutes.");
    };
    switch (now.state) {
        case State::waiting:
            left("The code works once, for up to ");
            out.message += "\nThe page on the phone offers two ways: your fingers, or the Reader on the phone as a camera in your hand."
                           "\nThe phone sees this view's picture, over your own Wi-Fi and without encryption, and the open file's name. No file is sent, and the phone needs none.";
            if (now.addresses > 1) add(Button::next_address, "The phone cannot open it: another address");
            add(Button::end, "Cancel");
            break;
        case State::asking:
            out.message += "\nAllow it only if this is your phone.";
            add(Button::allow, "Allow");
            add(Button::refuse, "Refuse");
            break;
        case State::connected: case State::silent:
            left("Time left: up to ");
            add(Button::end, "End the session");
            break;
        default:
            if (out.message.empty())
                out.message = "A phone or a tablet is the camera here: with your fingers in its browser, or, with the Reader on it, in your hand as you walk and turn. It shows this view's picture and needs no file.";
            add(Button::new_code, "Show a code");
            break;
    }
    return out;
}

void Camera::press(int id) {
    switch (static_cast<Button>(id)) {
        case Button::new_code: (void)start(address_); break;
        case Button::next_address: (void)start(++address_); break;
        case Button::allow: answer(true); break;
        case Button::refuse: answer(false); break;
        case Button::end: stop(); break;
        default: break;
    }
}

std::vector<std::uint8_t> Camera::code(int scale, int* pixels) {
    if (pixels != nullptr) *pixels = 0;
    const std::string text = status().address;
    return text.empty() ? std::vector<std::uint8_t>{} : qr::picture(qr::encode(text), scale, pixels);
}

bool Camera::tick(double seconds, bool room_shown, const touch::Host& host, touch::View* view) {
    Impl& me = *impl_;
    if (view == nullptr) return false;
    std::vector<Message> now;
    bool on = false;
    {
        const std::scoped_lock guard(me.lock);
        me.look_at_the_clock();
        on = me.state == State::connected;
        now.swap(me.waiting);
    }
    if (!on) {
        if (me.holding) me.fingers.clear();
        me.holding = false;
        me.lag.reset();
        return false;
    }
    bool moved = false;
    const auto take = [&moved](const std::vector<touch::Event>& events) {
        for (const auto& e : events) moved = moved || e.act == touch::Act::moved;
    };
    // The phone's clock against ours: the quickest message seen says best.
    const double drift = seconds - std::chrono::duration<double>(Clock::now().time_since_epoch()).count();
    me.surface.allowed = touch::kPan | touch::kFling | touch::kTwist | touch::kDolly | touch::kClosePan | touch::kTurn;
    me.surface.room_shown = room_shown;
    for (const Message& m : now) {
        if (m.reset) {
            me.fingers.clear();
            view->orbit = view_gesture::default_orbit();
            view->dolly = 0.0F;
            moved = true;
            continue;
        }
        me.surface.width = m.width;
        me.surface.height = m.height;
        if (m.at != 0) me.lag = me.lag ? std::min(*me.lag, m.lag) : m.lag;
        const double at = m.at != 0 ? static_cast<double>(m.at) / 1000.0 + *me.lag + drift : seconds;
        me.latest = std::clamp(at, std::min(me.latest, seconds), seconds);
        take(me.fingers.touch(m.phase, m.changed, m.fingers, me.latest, me.surface, host, view));
        me.holding = true;
    }
    if (me.fingers.busy()) take(me.fingers.tick(seconds, me.surface, view));
    return moved;
}

std::string Camera::presses() {
    const std::scoped_lock guard(impl_->lock);
    return std::exchange(impl_->presses, {});
}

int Camera::wants_picture() {
    Impl& me = *impl_;
    const std::scoped_lock guard(me.lock);
    if (me.state != State::connected || me.side == 0 || Clock::now() - me.asked > std::chrono::seconds{1}) return 0;
    if (me.taken_number != me.image_number || Clock::now() - me.shown < kPictureEvery) return 0;
    return me.side;
}

void Camera::show(std::vector<std::uint8_t> rgba, int width, int height) {
    if (width <= 0 || height <= 0 || rgba.size() < static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4U) return;
    auto image = std::make_shared<const Impl::Image>(Impl::Image{std::move(rgba), width, height});
    const std::scoped_lock guard(impl_->lock);
    if (impl_->state != State::connected) return;
    impl_->image = std::move(image);
    impl_->shown = Clock::now();
    ++impl_->image_number;
}

void Camera::show_photo(std::span<const std::uint8_t> rgba, int width, int height) {
    auto photo = std::make_shared<const std::vector<std::uint8_t>>(encode_jpeg(rgba, width, height, kPhotoQuality));
    const std::scoped_lock guard(impl_->lock);
    if (impl_->state != State::connected || photo->empty()) return;
    impl_->photo = std::move(photo);
    ++impl_->photo_number;
}

void Camera::tell(bool playing, bool recording) {
    const std::scoped_lock guard(impl_->lock);
    impl_->plays = playing;
    impl_->records = recording;
}

Camera& shared() {
    static Camera one;
    return one;
}

// ---- The Reader on the phone -------------------------------------------------

bool read_invitation(std::string_view link, Invitation* out, bool anywhere) {
    for (const std::string_view before : {"dmcreader://join/", "http://"}) {
        if (!link.starts_with(before)) continue;
        link.remove_prefix(before.size());
        const auto colon = link.find(':'), slash = link.find('/');
        if (colon == std::string_view::npos || slash == std::string_view::npos || colon > slash) return false;
        Invitation in;
        in.host = std::string{link.substr(0, colon)};
        in.path = std::string{link.substr(slash)};
        const auto port = link.substr(colon + 1U, slash - colon - 1U);
        const auto [end, error] = std::from_chars(port.data(), port.data() + port.size(), in.port);
        if (error != std::errc{} || end != port.data() + port.size() || in.port < 1 || in.port > 65535) return false;
        if (in.path.size() != 3U + 32U || (!in.path.starts_with("/k/") && !in.path.starts_with("/s/"))) return false;
        for (const char c : std::string_view{in.path}.substr(3)) if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
        in_addr at{};
        if (!network() || ::inet_pton(AF_INET, in.host.c_str(), &at) != 1) return false;
        if (!anywhere && private_rank(ntohl(at.s_addr)) < 0) return false;
        if (out != nullptr) *out = std::move(in);
        return true;
    }
    return false;
}

namespace {

// A connection to the other device, kept from one request to the next.
class Wire final {
public:
    explicit Wire(const std::atomic<bool>& leave) : leave_(leave) {}
    ~Wire() { shut(); }
    Wire(const Wire&) = delete;
    Wire& operator=(const Wire&) = delete;

    void shut() { if (socket_ != kNone) close_socket(std::exchange(socket_, kNone)); }

    // One request: its code, 0 without an answer (one of at most `most` bytes).
    int ask(const Invitation& to, const std::string& path, std::string_view body, std::string* answer, std::size_t most = kMostBody) {
        for (int tries = 0; tries < 2; ++tries) {
            const auto until = Clock::now() + std::chrono::seconds{most > kMostBody ? 8 : 2};
            const bool fresh = socket_ == kNone;
            if (fresh && !reach(to, Clock::now() + std::chrono::seconds{2})) {
                shut();
                return 0;
            }
            const std::string request = "POST " + path + " HTTP/1.1\r\nHost: " + to.host + "\r\nContent-Length: " + std::to_string(body.size()) + "\r\n\r\n" + std::string{body};
            const int code = exchange(request, until, answer, most);
            if (code != 0) return code;
            shut();
            if (fresh) return 0;     // a kept connection may have been closed: once more on a new one
        }
        return 0;
    }

private:
    [[nodiscard]] bool ready(short what, Clock::time_point until) const {
        while (!leave_ || what == POLLOUT) {
            const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(until - Clock::now()).count();
            if (left <= 0) return false;
            std::vector<Poll> on{{socket_, what, 0}};
            if (wait_for(on, static_cast<int>(std::min<long long>(left, 50))) > 0) return true;
        }
        return false;
    }

    bool reach(const Invitation& to, Clock::time_point until) {
        sockaddr_in at{};
        at.sin_family = AF_INET;
        at.sin_port = htons(static_cast<unsigned short>(to.port));
        (void)::inet_pton(AF_INET, to.host.c_str(), &at.sin_addr);
        socket_ = ::socket(AF_INET, SOCK_STREAM, 0);
        if (socket_ == kNone) return false;
        unblock(socket_);
        const int yes = 1;
        (void)::setsockopt(socket_, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&yes), sizeof yes);
#if defined(SO_NOSIGPIPE)
        (void)::setsockopt(socket_, SOL_SOCKET, SO_NOSIGPIPE, &yes, sizeof yes);
#endif
        (void)::connect(socket_, reinterpret_cast<const sockaddr*>(&at), sizeof at);
        int wrong = 0;
        socklen_t size = sizeof wrong;
        return ready(POLLOUT, until) && ::getsockopt(socket_, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&wrong), &size) == 0 && wrong == 0;
    }

    int exchange(const std::string& request, Clock::time_point until, std::string* answer, std::size_t most) {
        for (std::size_t sent = 0; sent < request.size();) {
            const auto now = ::send(socket_, request.data() + sent, static_cast<int>(request.size() - sent), kSendFlags);
            if (now > 0) sent += static_cast<std::size_t>(now);
            else if (!would_block() || !ready(POLLOUT, until)) return 0;
        }
        std::string in;
        std::vector<char> block(most > kMostBody ? 256U * 1024U : 4096U);
        std::size_t head = std::string::npos, size = 0;
        int code = 0;
        for (;;) {
            if (head == std::string::npos && (head = in.find("\r\n\r\n")) != std::string::npos) {
                const std::string length = Camera::Impl::head_value(std::string_view{in}.substr(0, head), "content-length");
                if (std::from_chars(length.data(), length.data() + length.size(), size).ec != std::errc{} || size > most) return 0;
                if (!in.starts_with("HTTP/1.1 ") || std::from_chars(in.data() + 9, in.data() + 12, code).ec != std::errc{}) return 0;
            }
            if (head != std::string::npos) {
                if (in.size() >= head + 4U + size) {
                    *answer = in.substr(head + 4U, size);
                    return code;
                }
            } else if (in.size() > kMostHead) {
                return 0;
            }
            if (!ready(POLLIN, until)) return 0;
            const auto got = ::recv(socket_, block.data(), static_cast<int>(block.size()), 0);
            if (got > 0) in.append(block.data(), static_cast<std::size_t>(got));
            else if (got == 0 || !would_block()) return 0;
        }
    }

    const std::atomic<bool>& leave_;
    Socket socket_{kNone};
};

constexpr float kMetre = 100.0F;  // of the scene's units
constexpr std::array<float, 6> kScales{0.5F, 1.0F, 2.0F, 5.0F, 10.0F, 25.0F};
constexpr float kLens = 1.15F;    // one press of a lens button
constexpr int kLensWider = 200, kLensLonger = 201, kScale = 202;  // this side's own tools; the other side's are letters

float turned(float from, float to) noexcept { return std::remainder(to - from, 2.0F * 3.14159265F); }

}  // namespace

struct Guest::Impl final {
    std::mutex lock;
    std::thread worker, painter;
    std::atomic<bool> leave{};
    State state{State::off};
    std::string line;
    Invitation to;
    std::string path;            // of the session, once there is one
    Limits limits;
    bool hand{}, in_hand{}, own{};
    std::shared_ptr<shared_scene::Sync> scene;  // the drawing thread keeps its own hold of it
    Clock::time_point heard{};
    // Looking through the other side's camera:
    std::optional<shared_scene::Pose> pose;
    std::string buttons;
    std::vector<std::uint8_t> picture, photo;
    std::int64_t number{}, photo_wanted{};
    bool old_host{}, plays{}, records{};
    std::size_t scale{1};
    struct Reading final { float heading{}, elevation{}; };
    std::optional<Reading> reading;
    std::vector<touch::Finger> fingers;

    ~Impl() { halt(); }
    void halt() {
        leave = true;
        if (worker.joinable()) worker.join();
        if (painter.joinable()) painter.join();
        leave = false;
    }
    void end(std::string why) {  // under lock
        state = State::ended;
        line = std::move(why);
        scene.reset();
        pose.reset();
        picture.clear();
    }

    // Under lock: the camera as it stands, to be moved; null while there is none.
    shared_scene::Pose* held() {
        if (state != State::connected || !scene || own) return nullptr;
        if (const auto theirs = scene->take_camera()) pose = theirs;
        return pose ? &*pose : nullptr;
    }
    void put() { if (scene && pose) scene->put_camera(*pose); }

    // The pictures, on a connection of their own: a slow one holds up no move.
    void paint() {
        Wire wire{leave};
        std::string answer;
        std::int64_t last = 0, photo_last = 0;
        while (!leave) {
            std::string at;
            {
                const std::scoped_lock guard(lock);
                if (state == State::connected && !own && !old_host) at = path;
            }
            const auto begun = Clock::now();
            bool fresh = false;
            if (!at.empty()) {
                const int code = wire.ask(to, at, std::string{kPicture} + std::to_string(last) + " 1280", &answer, kMostPicture);
                std::string_view text{answer};
                const auto row = text.find('\n');
                auto head = text.substr(0, row);
                const auto now = number_of(&head), flags = number_of(&head), photos = number_of(&head);
                if (code == 400) {
                    const std::scoped_lock guard(lock);
                    old_host = true;
                } else if (code == 200 && row != std::string_view::npos && now && flags && photos) {
                    const auto bytes = text.substr(row + 1U);
                    fresh = !bytes.empty();
                    bool wants_photo = false;
                    {
                        const std::scoped_lock guard(lock);
                        records = (*flags & 1) != 0;
                        plays = (*flags & 2) != 0;
                        if (fresh) {
                            picture.assign(bytes.begin(), bytes.end());
                            number = last = *now;
                        }
                        wants_photo = photo_wanted > 0;
                    }
                    if (*photos > photo_last && wire.ask(to, at, std::string{kPicture} + std::string{kPhotoWord} + " " + std::to_string(photo_last), &answer, kMostPicture) == 200) {
                        photo_last = *photos;
                        const auto cut = answer.find('\n');
                        const std::scoped_lock guard(lock);
                        if (wants_photo && cut != std::string::npos && cut + 1U < answer.size()) {
                            --photo_wanted;
                            photo.assign(answer.begin() + static_cast<std::ptrdiff_t>(cut) + 1, answer.end());
                        }
                    }
                }
            }
            const auto next = begun + (at.empty() ? std::chrono::milliseconds{100} : fresh ? std::chrono::milliseconds{4} : std::chrono::milliseconds{12});
            while (!leave && Clock::now() < next)
                std::this_thread::sleep_for(std::min<Clock::duration>(next - Clock::now(), std::chrono::milliseconds{20}));
        }
    }
    static std::optional<std::int64_t> number_of(std::string_view* text) noexcept { return phone::number(text); }

    void run() {
        Wire wire{leave};
        std::string answer, way = to.path;
        if (way.starts_with("/k/")) {
            const int code = wire.ask(to, way + "/join", kReader, &answer);
            const std::scoped_lock guard(lock);
            if (code != 200 || answer.size() != 32U) {
                return end(code == 0 ? "The other device cannot be reached. Both have to be in the same Wi-Fi, without a VPN."
                                     : "This code is no longer valid. Show a new one there and scan it.");
            }
            way = "/s/" + answer;
        }
        {
            const std::scoped_lock guard(lock);
            path = way;
        }
        while (!leave) {
            const auto begun = Clock::now();
            std::string body{kReader}, pressed;
            {
                const std::scoped_lock guard(lock);
                if (scene) {
                    pressed = std::exchange(buttons, {});
                    for (const char c : pressed) (body += kButton) += {c, '\n'};
                    if (!own) (void)held();
                    body += own ? scene->say() : scene->say_camera();
                }
            }
            const int code = wire.ask(to, way, body, &answer);
            bool on = false;
            {
                const std::scoped_lock guard(lock);
                const auto now = Clock::now();
                const std::string_view word = std::string_view{answer}.substr(0, answer.find('\n'));
                if (code == 0) {
                    if (now - heard > limits.lost) { end("The other device was gone for too long. The session has ended."); break; }
                    if (now - heard > limits.silence && state != State::silent) {
                        state = State::silent;
                        line = "The other device is silent. Trying again\xE2\x80\xA6";
                    }
                } else if (code != 200 || word == "ended") {
                    end(state == State::waiting || state == State::asking ? "It was not allowed there, or the code is no longer valid." : "The session has ended.");
                    break;
                } else {
                    heard = now;
                    if (word == "on") {
                        if (!scene) scene = std::make_shared<shared_scene::Sync>(false);
                        state = State::connected;
                        line = (own ? "One scene with the device at " : "You look through the camera of the device at ") + to.host + ".";
                        (void)scene->hear(std::string_view{answer}.substr(std::min(answer.size(), word.size() + 1U)));
                        on = true;
                    } else {
                        state = State::asking;
                        line = "Press Allow on the other screen.";
                    }
                }
            }
            const auto next = begun + (on ? std::chrono::milliseconds{12} : std::chrono::milliseconds{300});
            while (!leave && Clock::now() < next)
                std::this_thread::sleep_for(std::min<Clock::duration>(next - Clock::now(), std::chrono::milliseconds{20}));
        }
        if (leave) (void)wire.ask(to, way, std::string{kReader} + "end", &answer);
    }
};

Guest::Guest() : impl_(std::make_unique<Impl>()) {}
Guest::~Guest() = default;

bool Guest::join(std::string_view link, bool hand, const Limits& limits, bool anywhere) {
    Impl& me = *impl_;
    me.halt();
    const std::scoped_lock guard(me.lock);
    me.limits = limits;
    me.hand = hand;
    me.in_hand = me.own = me.old_host = me.plays = me.records = false;
    me.scene.reset();
    me.pose.reset();
    me.reading.reset();
    me.fingers.clear();
    me.buttons.clear();
    me.path.clear();
    me.picture.clear();
    me.photo.clear();
    me.number = me.photo_wanted = 0;
    if (!read_invitation(link, &me.to, anywhere)) {
        me.end("This is no code of a Reader in a local network.");
        return false;
    }
    me.state = State::waiting;
    me.line = "Connecting to " + me.to.host + "\xE2\x80\xA6";
    me.heard = Clock::now();
    me.worker = std::thread([&me] { try { me.run(); } catch (...) { const std::scoped_lock held(me.lock); me.end("The connection failed."); } });
    me.painter = std::thread([&me] { try { me.paint(); } catch (...) { const std::scoped_lock held(me.lock); me.end("The connection failed."); } });
    return true;
}

void Guest::leave() {
    Impl& me = *impl_;
    {
        const std::scoped_lock guard(me.lock);
        if (me.state == State::off || me.state == State::ended) return;
        me.end("The session was ended here.");
    }
    me.leave = true;  // the thread says so there and stops; joined by the next one
}

void Guest::press(int id) {
    if (id == static_cast<int>(Button::end)) return leave();
    const std::scoped_lock guard(impl_->lock);
    if (id == static_cast<int>(Button::hand)) impl_->in_hand = true;
    if (id == static_cast<int>(Button::fingers)) impl_->in_hand = false;
    if (id == static_cast<int>(Button::own)) impl_->own = true;
    if (id == static_cast<int>(Button::through)) impl_->own = false;
}

Status Guest::status() {
    Impl& me = *impl_;
    const std::scoped_lock guard(me.lock);
    return {me.state, me.line, {}, me.to.host, 0, 0};
}

actions::Menu Guest::menu() {
    const Status now = status();
    actions::Menu out{.title = "Phone as camera", .message = now.line, .items = {}};
    const auto add = [&out](Button id, const char* label) { out.items.push_back({static_cast<int>(id), label, {}}); };
    if (now.state == State::connected || now.state == State::silent) {
        const std::scoped_lock guard(impl_->lock);
        if (impl_->own) {
            if (impl_->scene && !impl_->scene->waits_for().empty())
                out.message += "\nThe other device shows " + impl_->scene->waits_for() + ". Open it here, too, or look at its picture: files are not sent.";
            out.message += "\nWhat you pick, play or stop here happens there, too, and the other way round.";
        } else {
            out.message += impl_->old_host ? "\nThe Reader there is too old to send its picture: 2.0.4 or newer does."
                                           : "\nNo file is needed here: this screen shows the picture drawn there.";
        }
        if (impl_->hand) {
            if (impl_->in_hand) add(Button::fingers, "Fingers: move the camera on the glass");
            else add(Button::hand, "In my hand: walk and turn the phone");
        }
        if (impl_->own) add(Button::through, "Show the other device's picture (no file needed)");
        else add(Button::own, "Draw the scene here, from my own copy of the file");
        add(Button::end, "End the session");
    } else if (now.state != State::ended && now.state != State::off) {
        add(Button::end, "Cancel");
    }
    return out;
}

bool Guest::looks_through() {
    const std::scoped_lock guard(impl_->lock);
    return (impl_->state == State::connected || impl_->state == State::silent) && !impl_->own;
}

std::vector<std::uint8_t> Guest::picture(std::int64_t* number) {
    const std::scoped_lock guard(impl_->lock);
    if (number == nullptr || *number == impl_->number) return {};
    *number = impl_->number;
    return impl_->picture;
}

std::vector<std::uint8_t> Guest::photo() {
    const std::scoped_lock guard(impl_->lock);
    return std::exchange(impl_->photo, {});
}

void Guest::turn(float heading, float elevation, float roll) {
    if (!std::isfinite(heading) || !std::isfinite(elevation) || !std::isfinite(roll)) return;
    Impl& me = *impl_;
    const std::scoped_lock guard(me.lock);
    const auto was = std::exchange(me.reading, Impl::Reading{heading, elevation});
    auto* pose = me.held();
    if (pose == nullptr || !was) return;
    // Turning right lowers the yaw. Straight up or down a heading means nothing.
    if (std::abs(elevation) < 1.3F) pose->yaw = turned(0.0F, pose->yaw - turned(was->heading, heading));
    pose->pitch = std::clamp(pose->pitch + elevation - was->elevation, -1.55F, 1.55F);
    pose->roll = turned(0.0F, roll);
    me.put();
}

void Guest::rest() {
    const std::scoped_lock guard(impl_->lock);
    impl_->reading.reset();
}

void Guest::step(float forward, float right, float up) {
    if (!std::isfinite(forward) || !std::isfinite(right) || !std::isfinite(up)) return;
    Impl& me = *impl_;
    const std::scoped_lock guard(me.lock);
    auto* pose = me.held();
    if (pose == nullptr) return;
    const float units = kMetre * kScales[me.scale];
    pose->eye = fly_move(pose->eye, pose->yaw, 0.0F, forward * units, right * units, up * units);
    me.put();
}

void Guest::touch(std::span<const touch::Finger> fingers, float width, float height) {
    Impl& me = *impl_;
    const std::scoped_lock guard(me.lock);
    const auto was = std::exchange(me.fingers, {fingers.begin(), fingers.end()});
    const float side = std::min(width, height);
    auto* pose = me.held();
    if (pose == nullptr || !(side > 0.0F) || was.empty() || !std::ranges::equal(was, fingers, {}, &touch::Finger::id, &touch::Finger::id)) return;
    const auto middle = [](std::span<const touch::Finger> all) {
        std::pair<float, float> out{};
        for (const auto& f : all) { out.first += f.x / static_cast<float>(all.size()); out.second += f.y / static_cast<float>(all.size()); }
        return out;
    };
    const auto from = middle(was), now = middle(fingers);
    const float dx = (now.first - from.first) / side, dy = (now.second - from.second) / side;
    if (fingers.size() == 1U) {
        // What is under the finger stays under it, as far as the lens sees.
        const float angle = 2.0F * std::atan(lens_of(pose->zoom));
        pose->yaw = turned(0.0F, pose->yaw + dx * angle);
        pose->pitch = std::clamp(pose->pitch + dy * angle, -1.55F, 1.55F);
    } else {
        const auto spread = [&](std::span<const touch::Finger> all) { return std::hypot(all[0].x - all[1].x, all[0].y - all[1].y) / side; };
        const float units = 3.0F * kMetre * kScales[me.scale];
        const float ahead = (spread(fingers) - spread(was)) * units;
        pose->eye = fly_move(pose->eye, pose->yaw, pose->pitch, ahead, -dx * units, dy * units);
    }
    me.put();
}

actions::Menu Guest::tools() {
    actions::Menu out;
    const std::scoped_lock guard(impl_->lock);
    const auto add = [&out](int id, std::string label, const char* icon) { out.items.push_back({id, std::move(label), icon}); };
    add('b', "The motion before", "\xE2\x8F\xAE");
    add('p', impl_->plays ? "Stop" : "Play", impl_->plays ? "\xE2\x8F\xB8" : "\xE2\x96\xB6");
    add('n', "The next motion", "\xE2\x8F\xAD");
    add('f', "Take a photo, saved on this device", "\xF0\x9F\x93\xB7");
    add('v', impl_->records ? "Stop the recording" : "Record a film on the other device", impl_->records ? "\xE2\x8F\xB9" : "\xE2\x8F\xBA");
    add(kLensWider, "A wider lens", "\xE2\x88\x92");
    add(kLensLonger, "A longer lens", "+");
    char scale[24];
    std::snprintf(scale, sizeof scale, "%g\xC3\x97", static_cast<double>(kScales[impl_->scale]));
    add(kScale, "How far a metre walked moves the camera", scale);
    return out;
}

void Guest::tool(int id) {
    Impl& me = *impl_;
    const std::scoped_lock guard(me.lock);
    if (id == kScale) me.scale = (me.scale + 1U) % kScales.size();
    if (id == kLensWider || id == kLensLonger) {
        if (auto* pose = me.held()) {
            pose->zoom = std::clamp(pose->zoom * (id == kLensLonger ? kLens : 1.0F / kLens), 0.15F, 32.0F);
            me.put();
        }
    }
    if (me.state != State::connected || id <= 0 || id > 127 || kButtons.find(static_cast<char>(id)) == std::string_view::npos || me.buttons.size() >= 16U) return;
    if (id == 'f') ++me.photo_wanted;
    me.buttons += static_cast<char>(id);
}

Guest& guest() {
    static Guest one;
    return one;
}

// ---- For the shells ----------------------------------------------------------

namespace {

bool is_on(State s) noexcept { return s != State::off && s != State::ended; }

// The guest's window stays with it until a code is made here.
bool g_guest_last = false;
bool guests_turn() {
    if (is_on(guest().status().state)) g_guest_last = true;
    else if (is_on(shared().status().state)) g_guest_last = false;
    return g_guest_last;
}

struct Shown final { const Session* session{}; float input[9]{}; std::optional<Vec3> eye; };
Shown g_seen;
bool g_rolled = false;

void input_of(const Here& here, float roll, float (&to)[9]) {
    const auto& v = *here.view;
    const auto camera = dmcresource::camera::current();
    const bool fly = camera.fly;
    const float all[9]{v.orbit.yaw, v.orbit.pitch, spider::camera::zoom_now(v.orbit.zoom), v.orbit.room_yaw,
                       fly ? camera.eye.x : v.orbit.pan_x, fly ? camera.eye.y : v.orbit.pan_y, fly ? camera.eye.z : v.dolly, fly ? 1.0F : 0.0F, roll};
    std::copy(std::begin(all), std::end(all), std::begin(to));
}

std::optional<Vec3> eye_of(const Here& here, const float (&input)[9]) {
    const auto camera = dmcresource::camera::current();
    if (camera.fly) return camera.eye;
    // Working it out poses the model: only when the camera was moved.
    if (g_seen.session == here.session && std::equal(std::begin(input), std::end(input), std::begin(g_seen.input)) && g_seen.eye) return g_seen.eye;
    ViewControls controls{here.view->orbit.pan_x, here.view->orbit.pan_y, here.view->orbit.room_yaw, here.view->follow, here.view->dolly};
    controls.has_pivot = camera.has_pivot;
    controls.pivot = camera.pivot;
    g_seen.session = here.session;
    std::copy(std::begin(input), std::end(input), std::begin(g_seen.input));
    g_seen.eye = session_camera_eye(here.session, std::max(here.width, 1), std::max(here.height, 1), here.view->orbit.yaw, here.view->orbit.pitch,
                                    here.view->orbit.zoom, here.render_flags, controls);
    return g_seen.eye;
}

void start_new(const Here& here, bool playing) {
    *here.clock = playback::bind(here.session);
    if (playing) (void)playback::start(here.clock);
}

void step_motion(const Here& here, int by, Changed* out) {
    auto* s = here.session;
    if (s->chosen_motion.kind == 1) {
        const auto list = motion::script_action_list(s);
        const int count = static_cast<int>(list.size());
        for (int i = 1; i <= count; ++i) {
            const int at = ((s->chosen_motion.a + by * i) % count + count) % count;
            if (!list[static_cast<std::size_t>(at)].motion_index) continue;
            (void)actions::play_action(s, at);
            break;
        }
    } else {
        const int count = static_cast<int>(s->motion_library.size());
        if (count == 0) return;
        const int now = s->chosen_motion.kind == 2 ? s->chosen_motion.a : s->chosen_motion.kind == 3 ? s->chosen_motion.b : by > 0 ? -1 : 0;
        (void)load_motion(s, static_cast<std::size_t>(((now + by) % count + count) % count));
    }
    start_new(here, true);
    out->motion = out->clock = out->view = true;
}

void share(shared_scene::Sync& scene, std::mutex& lock, bool host, double seconds, Here& here, Changed* out) {
    // The hand's side rolls the camera, the other follows.
    const auto roll = [host] { return host ? 0.0F : spider::camera::camera_roll(); };
    shared_scene::Here now;
    if (here.session != nullptr) {
        now.shown.file = here.file;
        now.shown.look = here.look;
        const auto& chosen = here.session->chosen_motion;
        now.shown.playing = static_cast<shared_scene::Playing>(chosen.kind);
        now.shown.a = chosen.a;
        now.shown.b = chosen.b;
        if (playback::bound(*here.clock)) {
            now.moment = shared_scene::Moment{here.clock->frame, here.clock->playing};
            now.end = here.clock->end;
            now.loop_start = here.clock->loop_start;
        }
        input_of(here, roll(), now.input);
        if (!spider::camera::follows_cuts(here.session))
            if (const auto eye = eye_of(here, now.input))
                now.camera = shared_scene::Pose{*eye, here.view->orbit.yaw, here.view->orbit.pitch, spider::camera::zoom_now(here.view->orbit.zoom), here.view->orbit.room_yaw, roll()};
    }
    shared_scene::Change change;
    {
        const std::scoped_lock guard(lock);
        change = scene.step(seconds, now);
    }
    out->open = change.open;
    if (!change.open.empty()) out->say = "The other device shows " + change.open;
    if (change.look) out->look = *change.look;
    if (here.session == nullptr) return;
    if (change.play) {
        const auto& p = *change.play;
        if (p.playing == shared_scene::Playing::action) (void)actions::play_action(here.session, p.a);
        else if (p.playing == shared_scene::Playing::motion && p.a >= 0) (void)load_motion(here.session, static_cast<std::size_t>(p.a));
        else if (p.playing == shared_scene::Playing::scripted && p.a >= 0 && p.b >= 0)
            (void)load_scripted(here.session, static_cast<std::size_t>(p.a), static_cast<std::size_t>(p.b));
        start_new(here, false);
        out->motion = out->view = true;
    }
    if (change.moment && playback::bound(*here.clock)) {
        playback::seek(here.clock, change.moment->frame);
        here.clock->playing = change.moment->playing;
        out->clock = out->view = true;
    }
    if (change.camera) {
        dmcresource::camera::enter_fly(change.camera->eye);
        auto& v = *here.view;
        v.orbit = {change.camera->yaw, change.camera->pitch, change.camera->zoom, 0.0F, 0.0F, change.camera->room_yaw};
        v.dolly = 0.0F;
        v.follow = false;
        out->view = out->flying = true;
        if (host) {
            spider::camera::share_roll(change.camera->roll);
            g_rolled = true;
        }
        float input[9];
        input_of(here, roll(), input);
        const std::scoped_lock guard(lock);
        scene.settled(input);
    }
}

}  // namespace

Status state_now() { return guests_turn() ? guest().status() : shared().status(); }
actions::Menu menu_now() {
    if (!guests_turn()) return shared().menu();
    auto menu = guest().menu();
    if (!is_on(guest().status().state)) menu.items.push_back({static_cast<int>(Button::new_code), "Show a code of this device", {}});
    return menu;
}
void press_now(int id) {
    if (id == static_cast<int>(Button::new_code)) g_guest_last = false;
    if (g_guest_last) guest().press(id);
    else shared().press(id);
}

namespace {

struct Drawn final {
    const Session* session{};
    float input[9]{}, frame{};
    int width{}, height{}, look{};
    std::uint32_t flags{};
    friend bool operator==(const Drawn&, const Drawn&) = default;
};
Drawn g_drawn;
double g_drawn_at = -1.0e9;

ViewControls controls_now(const Here& here) {
    const auto camera = dmcresource::camera::current();
    ViewControls out{here.view->orbit.pan_x, here.view->orbit.pan_y, here.view->orbit.room_yaw, here.view->follow, here.view->dolly};
    out.fly = camera.fly;
    out.eye = camera.eye;
    out.has_pivot = camera.has_pivot;
    out.pivot = camera.pivot;
    return out;
}

void pose_now(const Here& here) {
    if (playback::bound(*here.clock)) (void)motion::apply_motion_frame(here.session, here.clock->frame);
}

// The view as it is now, for the phone's screen.
void draw_for(const Here& here, double seconds, Camera& host) {
    const int side = host.wants_picture();
    if (side == 0 || here.width <= 0 || here.height <= 0) return;
    Drawn now{here.session, {}, playback::bound(*here.clock) ? here.clock->frame : 0.0F, here.width, here.height, here.look, here.render_flags};
    input_of(here, spider::camera::camera_roll(), now.input);
    // Nothing moved: now and then all the same, for what changes by itself.
    if (now == g_drawn && seconds >= g_drawn_at && seconds - g_drawn_at < (room_animated(here.session) ? 0.0 : 0.5)) return;
    g_drawn = now;
    g_drawn_at = seconds;
    const float scale = std::min(1.0F, static_cast<float>(side) / static_cast<float>(std::max(here.width, here.height)));
    const auto part = [scale](int whole) { return std::max(64, static_cast<int>(static_cast<float>(whole) * scale) & ~1); };
    auto controls = controls_now(here);
    controls.roll = spider::camera::camera_roll();
    pose_now(here);
    auto image = render_session(here.session, part(here.width), part(here.height), here.view->orbit.yaw, here.view->orbit.pitch,
                                spider::camera::zoom_now(here.view->orbit.zoom), here.render_flags, controls);
    host.show(std::move(image.pixels), image.width, image.height);
}

void photo_for(const Here& here, Camera& host, Changed* out) {
    pose_now(here);
    const auto image = spider::camera::render_capture(here.session, spider::camera::Kind::Photo, here.width, here.height, here.view->orbit.yaw,
                                                      here.view->orbit.pitch, here.view->orbit.zoom, here.render_flags, controls_now(here));
    host.show_photo(image.pixels, image.width, image.height);
    out->say = "The phone took a photo.";
}

}  // namespace

Changed sync(double seconds, Here& here, Camera& host, Guest& guest) {
    Changed out;
    if (here.view == nullptr || here.clock == nullptr) return out;
    // Looking through the other device's camera: nothing here takes part.
    if (guest.looks_through()) return out;
    const SessionLock session_lock{session_mutex()};
    bool shares = false;
    for (const bool mine : {false, true}) {
        std::mutex& lock = mine ? host.impl_->lock : guest.impl_->lock;
        std::shared_ptr<shared_scene::Sync> scene;
        {
            const std::scoped_lock held(lock);
            if ((mine ? host.impl_->state : guest.impl_->state) == State::connected) scene = mine ? host.impl_->scene : guest.impl_->scene;
        }
        if (!scene) continue;
        share(*scene, lock, mine, seconds, here, &out);
        if (!mine) return out;
        shares = true;
        break;
    }
    // The hand let go: the horizon is level again.
    if (!shares && std::exchange(g_rolled, false)) spider::camera::share_roll(0.0F);
    if (here.session == nullptr) return out;
    if (!shares) out.view = host.tick(seconds, here.room_shown, here.host, here.view);
    for (const char c : host.presses()) {
        if (c == 'f') {
            photo_for(here, host, &out);
        } else if (c == 'v') {
            out.record = true;
        } else if (c == 'p' && playback::bound(*here.clock)) {
            if (here.clock->playing) playback::stop(here.clock);
            else (void)playback::start(here.clock);
            out.clock = true;
        } else if (c != 'p') {
            step_motion(here, c == 'n' ? 1 : -1, &out);
        }
    }
    host.tell(here.clock->playing, here.recording);
    draw_for(here, seconds, host);
    return out;
}

// ---- A program with a scene of its own ---------------------------------------

float lens_of(float zoom) noexcept { return std::tan(0.5F) / std::clamp(zoom, 0.05F, 64.0F); }
float zoom_of(float half_tangent) noexcept { return std::clamp(std::tan(0.5F) / std::max(half_tangent, 1.0e-4F), 0.05F, 64.0F); }

unsigned sync_scene(double seconds, Scene& scene, Camera& host) {
    unsigned out = 0U;
    auto& me = *host.impl_;
    std::shared_ptr<shared_scene::Sync> shared;
    bool on = false;
    {
        const std::scoped_lock guard(me.lock);
        me.look_at_the_clock();
        on = me.state == State::connected;
        shared = me.scene;
    }
    if (!on) {
        me.turning.reset();
        return out;
    }
    if (shared) {
        shared_scene::Here here;
        here.shown.file = scene.name.empty() ? "scene" : scene.name;
        here.camera = shared_scene::Pose{scene.eye, scene.yaw, scene.pitch, scene.zoom, 0.0F, scene.roll};
        const auto input = [&scene](float (&to)[9]) {
            const float all[9]{scene.eye.x, scene.eye.y, scene.eye.z, scene.yaw, scene.pitch, scene.roll, scene.zoom, 0.0F, 0.0F};
            std::copy(std::begin(all), std::end(all), std::begin(to));
        };
        input(here.input);
        const std::scoped_lock guard(me.lock);
        if (const auto change = shared->step(seconds, here); change.camera) {
            scene.eye = change.camera->eye;
            scene.yaw = change.camera->yaw;
            scene.pitch = change.camera->pitch;
            scene.zoom = change.camera->zoom;
            scene.roll = change.camera->roll;
            input(here.input);
            shared->settled(here.input);
            out |= kCamera;
        }
    } else {
        const auto apart = [](float a, float b) { return std::abs(a - b) > 1.0e-3F * std::max(1.0F, std::abs(b)); };
        const auto moved = [&](const shared_scene::Pose& p) {
            return apart(scene.eye.x, p.eye.x) || apart(scene.eye.y, p.eye.y) || apart(scene.eye.z, p.eye.z) || apart(scene.yaw, p.yaw) ||
                   apart(scene.pitch, p.pitch) || apart(scene.zoom, p.zoom);
        };
        if (!me.turning || moved(me.turning->put)) {
            // The program's own user moved it: the fingers turn about what it looks at now.
            Camera::Impl::Turning fresh;
            fresh.distance = std::max(scene.reach, 1.0F);
            const auto basis = camera_basis(scene.yaw, scene.pitch);
            fresh.pivot = {scene.eye.x + basis.forward.x * fresh.distance, scene.eye.y + basis.forward.y * fresh.distance,
                           scene.eye.z + basis.forward.z * fresh.distance};
            fresh.view.orbit = {scene.yaw, scene.pitch, scene.zoom, 0.0F, 0.0F, 0.0F};
            fresh.view.dolly = 0.0F;
            fresh.put = {scene.eye, scene.yaw, scene.pitch, scene.zoom, 0.0F, scene.roll};
            me.turning = fresh;
        }
        auto& t = *me.turning;
        if (host.tick(seconds, false, {}, &t.view)) {
            const auto& o = t.view.orbit;
            const auto basis = camera_basis(o.yaw, o.pitch);
            // The framing the view's own fingers work in (view_renderer.cpp).
            const float radius = t.distance * std::sin(0.5F) / 1.3F, back = -t.distance * (1.0F - t.view.dolly);
            const float across = o.pan_x * radius, rise = o.pan_y * radius;
            scene.eye = {t.pivot.x + basis.forward.x * back + basis.right.x * across + basis.up.x * rise,
                         t.pivot.y + basis.forward.y * back + basis.right.y * across + basis.up.y * rise,
                         t.pivot.z + basis.forward.z * back + basis.right.z * across + basis.up.z * rise};
            scene.yaw = o.yaw;
            scene.pitch = o.pitch;
            scene.zoom = o.zoom;
            t.put = {scene.eye, scene.yaw, scene.pitch, scene.zoom, 0.0F, scene.roll};
            out |= kCamera;
        }
    }
    for (const char c : host.presses())
        out |= c == 'p' ? kPlay : c == 'n' ? kNext : c == 'b' ? kBefore : c == 'f' ? kPhoto : c == 'v' ? kRecord : 0U;
    host.tell(scene.playing, scene.recording);
    return out;
}

void matrix_of(const Scene& scene, float scale, std::span<float, 16> out) noexcept {
    const auto basis = camera_basis(scene.yaw, scene.pitch);
    const float c = std::cos(scene.roll), s = std::sin(scene.roll), metres = scale / kMetre;
    const auto& r = basis.right;
    const auto& u = basis.up;
    // As the renderer rolls the picture (roll_camera).
    const Vec3 right{r.x * c - u.x * s, r.y * c - u.y * s, r.z * c - u.z * s}, up{r.x * s + u.x * c, r.y * s + u.y * c, r.z * s + u.z * c};
    const Vec3 back{-basis.forward.x, -basis.forward.y, -basis.forward.z}, eye{scene.eye.x * metres, scene.eye.y * metres, scene.eye.z * metres};
    std::size_t at = 0;
    for (const Vec3& v : {right, up, back, eye})
        for (const float value : {v.x, -v.z, v.y, at == 12U ? 1.0F : 0.0F}) out[at++] = value;
}

void place_of(std::span<const float, 16> m, float scale, Scene* scene) noexcept {
    const auto column = [&m](std::size_t i) { return Vec3{m[i], m[i + 2U], -m[i + 1U]}; };
    const auto unit = [](Vec3 v) {
        const float length = std::max(std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z), 1.0e-9F);
        return Vec3{v.x / length, v.y / length, v.z / length};
    };
    const Vec3 right = unit(column(0)), up = unit(column(4)), back = unit(column(8)), eye = column(12);
    const float units = kMetre / std::max(scale, 1.0e-6F);
    scene->eye = {eye.x * units, eye.y * units, eye.z * units};
    scene->pitch = std::clamp(std::asin(std::clamp(-back.y, -1.0F, 1.0F)), -1.55F, 1.55F);
    // Straight up or down the top of the picture says where it faces.
    const bool steep = std::abs(back.y) > 0.9998F;
    const float side = back.y > 0.0F ? 1.0F : -1.0F;
    scene->yaw = steep ? std::atan2(up.x * side, up.z * side) : std::atan2(-back.x, -back.z);
    const auto basis = camera_basis(scene->yaw, scene->pitch);
    scene->roll = std::atan2(-(right.x * basis.up.x + right.y * basis.up.y + right.z * basis.up.z),
                             right.x * basis.right.x + right.y * basis.right.y + right.z * basis.right.z);
}

motion::MotionLoadReport load_motion(Session* session, std::size_t index) noexcept {
    auto report = motion::load_library_motion(session, index);
    if (session != nullptr) session->chosen_motion = report.ok ? Session::ChosenMotion{2, static_cast<int>(index), -1} : Session::ChosenMotion{};
    return report;
}
motion::MotionLoadReport load_scripted(Session* session, std::size_t script, std::size_t index) noexcept {
    auto report = motion::load_scripted_motion(session, script, index);
    if (session != nullptr)
        session->chosen_motion = report.ok ? Session::ChosenMotion{3, static_cast<int>(script), static_cast<int>(index)} : Session::ChosenMotion{};
    return report;
}

}  // namespace dmcresource::spider::phone
