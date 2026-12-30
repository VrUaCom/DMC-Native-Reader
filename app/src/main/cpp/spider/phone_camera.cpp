#include "dmcresource/spider/phone_camera.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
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

#include "dmcresource/spider/qr_code.h"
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
    int addresses{};
    // The caller's thread only:
    touch::Recogniser fingers;
    touch::Surface surface;
    bool holding{};              // fingers may be down in the recogniser
    double latest{};
    std::optional<double> lag;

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

    Reply answer_to(std::string_view method, std::string_view path, std::string_view body, const std::string& peer) {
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
            line = "A phone at " + peer + " asks to move the camera.";
            return {200, "text/plain; charset=utf-8", session_key};
        }
        if (path.starts_with("/s/")) {
            if (method != "POST") return {405, {}, {}};
            if (!same_key(path.substr(3), session_key)) return {403, "text/plain; charset=utf-8", "ended"};
            heard = Clock::now();
            if (state == State::silent) {
                state = State::connected;
                line = "The phone at " + phone + " moves the camera.";
            }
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
                     "Content-Security-Policy: default-src 'none'; style-src 'unsafe-inline'; script-src 'unsafe-inline'; connect-src 'self'\r\n"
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
    me.line = "The phone at " + me.phone + " moves the camera.";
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
            out.message += "\nThe phone only sends fingers: no file and no picture leaves this device.";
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
            if (out.message.empty()) out.message = "Move the camera here with the fingers on a phone. Nothing is installed on it.";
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

Camera& shared() {
    static Camera one;
    return one;
}

}  // namespace dmcresource::spider::phone
