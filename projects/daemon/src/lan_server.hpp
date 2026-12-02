// Non-blocking LAN server for the companion: static files, title icons and phone WebSockets.
// Header-only, POSIX sockets only (no libnx, no threads) so it builds for the Switch and is
// tested on the host. Everything happens in pump(), which never blocks; time comes from
// ServerConfig::nowMs so tests can drive it with a fake clock.
//
// Budgets (the daemon's socket pool and global heap are small and shared):
// - Sockets: never more than 1 listener + maxPhones + 1 plain-HTTP connection. A closing phone
//   keeps its phone place until its socket is closed; HTTP is served one connection at a time
//   and the slot stays taken until that socket is closed (including its drain).
// - Memory: every buffer the server owns goes through the byte heap (setByteHeap); the
//   daemon points it at newlib's heap so nothing large lands in HOME's 2 MB global heap.
//   Only the text messages handed to the caller (`in`) and short-lived small values are
//   std::string.
#pragma once

#include "lan_http.hpp"

#include <arpa/inet.h>
#include <cerrno>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <deque>
#include <fcntl.h>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <new>
#include <netinet/in.h>
#include <poll.h>
#include <string>
#include <string_view>
#include <sys/socket.h>
#include <unistd.h>
#include <utility>
#include <vector>

namespace switchu::daemon::lan
{

// ---- Pluggable byte heap ---------------------------------------------------------------------

namespace detail
{
inline void* (*g_byteAlloc)(size_t) = &std::malloc;
inline void (*g_byteFree)(void*) = &std::free;
} // namespace detail

// Change only while no LanServer holds buffers (before start / after stop): a buffer must be
// freed by the heap that allocated it.
inline void setByteHeap(void* (*alloc)(size_t), void (*free)(void*))
{
    detail::g_byteAlloc = alloc ? alloc : &std::malloc;
    detail::g_byteFree = free ? free : &std::free;
}

template <class T> struct HeapAllocator
{
    using value_type = T;
    HeapAllocator() noexcept = default;
    template <class U> HeapAllocator(const HeapAllocator<U>&) noexcept {}
    T* allocate(size_t n)
    {
        if (n > (size_t)-1 / sizeof(T)) throw std::bad_alloc();
        void* p = detail::g_byteAlloc(n * sizeof(T));
        if (!p) throw std::bad_alloc();
        return static_cast<T*>(p);
    }
    void deallocate(T* p, size_t) noexcept { detail::g_byteFree(p); }
    template <class U> bool operator==(const HeapAllocator<U>&) const noexcept { return true; }
    template <class U> bool operator!=(const HeapAllocator<U>&) const noexcept { return false; }
};

using Bytes = std::basic_string<char, std::char_traits<char>, HeapAllocator<char>>;

// ---- Server ----------------------------------------------------------------------------------

struct ServerConfig
{
    uint16_t port = 8765;
    std::string root;
    std::string key;
    size_t maxPhones = 2;
    std::function<std::vector<uint8_t>(uint64_t)> icon;
    std::function<uint64_t()> nowMs;
    // Optional: one line per phone that leaves (and why), and per server start/stop. For the
    // daemon's companion.log; empty in tests.
    std::function<void(const char*)> log;
};

inline constexpr int kListenBacklog = 2;
inline constexpr size_t kMaxPhoneFrame = 65536;
inline constexpr size_t kMaxQueuedText = 256 * 1024;
inline constexpr size_t kMaxFileBytes = 512 * 1024; // CI fails any page file larger (check_companion_page.py)
inline constexpr uint64_t kStallMs = 30000;
inline constexpr uint64_t kFailCooldownMs = 2000;
inline constexpr uint64_t kHttpRequestMs = 5000;
inline constexpr uint64_t kDrainMs = 1000;      // HTTP: after our FIN, wait this long for the peer's
inline constexpr uint64_t kPhoneCloseMs = 2000; // a closing phone's socket lives at most this long
inline constexpr uint64_t kPhonePingMs = 25000; // ping a phone quiet for this long
inline constexpr uint64_t kPhoneDeadMs = 60000; // drop a phone quiet for this long
inline constexpr size_t kMaxCooldownIps = 64;
inline constexpr size_t kReadChunk = 16384;

class LanServer
{
public:
    LanServer() = default;
    ~LanServer() { stop(); }
    LanServer(const LanServer&) = delete;
    LanServer& operator=(const LanServer&) = delete;

    bool start(const ServerConfig& cfg)
    {
        stop();
        cfg_ = cfg;
        int fd = ::socket(AF_INET, SOCK_STREAM, 0);
        if (fd < 0) return false;
        int one = 1;
        ::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_port = htons(cfg.port);
        a.sin_addr.s_addr = htonl(INADDR_ANY);
        sockaddr_in b{};
        socklen_t bl = sizeof b;
        if (::bind(fd, reinterpret_cast<sockaddr*>(&a), sizeof a) != 0 || ::listen(fd, kListenBacklog) != 0 ||
            !setNonBlocking(fd) || ::getsockname(fd, reinterpret_cast<sockaddr*>(&b), &bl) != 0)
        {
            ::close(fd);
            return false;
        }
        listenFd_ = fd;
        port_ = ntohs(b.sin_port);
        rbuf_.resize(kReadChunk);
        return true;
    }

    // Closes the listener and every socket and releases every buffer. Idempotent.
    void stop()
    {
        for (Conn& c : conns_)
            if (c.fd >= 0) ::close(c.fd);
        decltype(conns_)().swap(conns_);
        decltype(pfds_)().swap(pfds_);
        Bytes().swap(rbuf_);
        cooldown_.clear();
        if (listenFd_ >= 0) ::close(listenFd_);
        listenFd_ = -1;
        port_ = 0;
    }

    bool listening() const { return listenFd_ >= 0; }
    uint16_t port() const { return port_; }
    void setKey(std::string key) { cfg_.key = std::move(key); }

    // Open phone sessions (closing phones are not counted here, but still hold a phone place).
    size_t phones() const
    {
        size_t n = 0;
        for (const Conn& c : conns_)
            if (!c.dead && c.state == State::Phone) n++;
        return n;
    }

    // Sockets this server owns right now, listener included.
    size_t openSockets() const
    {
        size_t n = listenFd_ >= 0 ? 1 : 0;
        for (const Conn& c : conns_)
            if (c.fd >= 0) n++;
        return n;
    }

    void pump(std::vector<std::string>& in, std::vector<int>& joined)
    {
        if (listenFd_ < 0) return;
        const uint64_t now = nowMs();
        acceptNew(now);
        if (listenFd_ < 0) return; // the listener died: stopped (the owner starts it again)

        pfds_.clear();
        for (const Conn& c : conns_) pfds_.push_back(pollfd{c.dead ? -1 : c.fd, POLLIN, 0});
        if (!pfds_.empty() && ::poll(pfds_.data(), (nfds_t)pfds_.size(), 0) > 0)
        {
            for (size_t i = 0; i < pfds_.size(); i++)
                if (!conns_[i].dead && (pfds_[i].revents & (POLLIN | POLLHUP | POLLERR)))
                    readConn(conns_[i], in, joined, now);
        }

        for (Conn& c : conns_)
        {
            if (c.dead || c.state != State::Phone) continue;
            if (now - c.lastInbound >= kPhoneDeadMs) hardClose(c, "silent 60 s");
            else if (now - c.lastInbound >= kPhonePingMs && !c.pingSent)
            {
                c.pingSent = true;
                enqueue(c, frame(0x9, nullptr, 0), now);
            }
        }

        for (Conn& c : conns_)
            if (!c.dead && (c.pending() > 0 || (c.state == State::Closing && !c.shut))) flush(c, now);

        for (Conn& c : conns_)
        {
            if (c.dead) continue;
            if (c.state == State::Http && now - c.since >= kHttpRequestMs) hardClose(c, "no request");
            else if (c.pending() > 0 && now - c.lastProgress >= kStallMs) hardClose(c, "send stalled 30 s");
            else if (c.state == State::Closing && c.deadline && now >= c.deadline) hardClose(c, "close timed out");
        }
        std::erase_if(conns_, [](const Conn& c) { return c.dead; });

        // A connection closed above frees the HTTP slot: take the next queued one now and
        // read it at once, so back-to-back requests (page, script, icons) are served one per
        // pump instead of one per two.
        const size_t before = conns_.size();
        acceptNew(now);
        if (listenFd_ < 0) return;
        for (size_t i = before; i < conns_.size(); i++)
            if (!conns_[i].dead) readConn(conns_[i], in, joined, now);
        std::erase_if(conns_, [](const Conn& c) { return c.dead; });
    }

    void sendText(const std::string& json) { sendText(json.data(), json.size()); }

    // Text must be UTF-8 or the browser drops the connection (close 1002); broken bytes (a name
    // cut mid-character) go out as U+FFFD. Valid text (all of it, normally) is not copied.
    void sendText(const char* data, size_t n)
    {
        const Bytes f = textFrame(data, n);
        const uint64_t now = nowMs();
        for (Conn& c : conns_)
            if (!c.dead && c.state == State::Phone) queueText(c, f, now);
    }

    void sendTextTo(int phoneId, const std::string& json)
    {
        if (Conn* c = phone(phoneId)) queueText(*c, textFrame(json.data(), json.size()), nowMs());
    }

    // Per phone: dropped while that phone still has unsent bytes.
    void sendBinary(const void* data, size_t n)
    {
        Bytes f;
        const uint64_t now = nowMs();
        for (Conn& c : conns_)
        {
            if (c.dead || c.state != State::Phone || c.pending() > 0) continue;
            if (f.empty()) f = frame(0x2, data, n);
            enqueue(c, f, now);
            flush(c, now);
        }
    }

    size_t pendingBytes(int phoneId) const
    {
        for (const Conn& c : conns_)
            if (!c.dead && c.state == State::Phone && c.id == phoneId) return c.pending();
        return 0;
    }

private:
    enum class State { Http, Phone, Closing };

    struct Conn
    {
        int fd = -1;
        State state = State::Http;
        bool isPhone = false; // upgraded (also while closing): holds a phone place, not the HTTP slot
        int id = 0;
        uint32_t ip = 0;
        bool dead = false;
        bool shut = false;    // our side shut down for writing; draining
        bool pingSent = false;
        uint64_t since = 0;   // accept time
        uint64_t lastProgress = 0;
        uint64_t lastInbound = 0;
        uint64_t deadline = 0; // Closing: hard close at this time (0 = none)
        Bytes in;
        Bytes cur; // the one frame/response being sent
        size_t curOff = 0;
        std::deque<Bytes, HeapAllocator<Bytes>> queue; // whole frames not started yet
        size_t queued = 0;
        size_t pending() const { return cur.size() - curOff + queued; }
    };

    using CooldownMap =
        std::map<uint32_t, uint64_t, std::less<uint32_t>, HeapAllocator<std::pair<const uint32_t, uint64_t>>>;

    ServerConfig cfg_;
    int listenFd_ = -1;
    uint16_t port_ = 0;
    int nextId_ = 1;
    std::vector<Conn, HeapAllocator<Conn>> conns_;
    std::vector<pollfd, HeapAllocator<pollfd>> pfds_;
    Bytes rbuf_;
    CooldownMap cooldown_; // ip (network order) -> failure time

#ifdef MSG_NOSIGNAL
    static constexpr int kSendFlags = MSG_NOSIGNAL;
#else
    static constexpr int kSendFlags = 0;
#endif

    uint64_t nowMs() const
    {
        if (cfg_.nowMs) return cfg_.nowMs();
        return (uint64_t)std::chrono::duration_cast<std::chrono::milliseconds>(
                   std::chrono::steady_clock::now().time_since_epoch())
            .count();
    }

    static bool setNonBlocking(int fd)
    {
        int fl = ::fcntl(fd, F_GETFL, 0);
        return fl >= 0 && ::fcntl(fd, F_SETFL, fl | O_NONBLOCK) == 0;
    }

    static bool wouldBlock(int e) { return e == EAGAIN || e == EWOULDBLOCK || e == EINTR; }

    // Same layout as lan_http's encodeFrame, into the byte heap.
    static Bytes textFrame(const char* data, size_t n)
    {
        const std::string_view text(data, n);
        if (validUtf8(text)) return frame(0x1, data, n);
        const std::string fixed = toValidUtf8(text);
        return frame(0x1, fixed.data(), fixed.size());
    }

    static Bytes frame(uint8_t opcode, const void* data, size_t n)
    {
        Bytes f;
        f.reserve(n + 10);
        f += (char)(0x80 | (opcode & 0x0F));
        if (n < 126) f += (char)n;
        else if (n < 65536) { f += (char)126; f += (char)(n >> 8); f += (char)(n & 0xFF); }
        else
        {
            f += (char)127;
            for (int i = 7; i >= 0; i--) f += (char)((uint64_t)n >> (8 * i));
        }
        if (n) f.append(static_cast<const char*>(data), n);
        return f;
    }

    // Same layout as lan_http's httpResponse; the body is appended by the caller.
    static Bytes responseHead(int status, std::string_view reason, std::string_view type, size_t bodyLen,
                              std::string_view extra = {}, std::string_view cache = "no-cache")
    {
        Bytes r;
        r.reserve(160 + extra.size() + bodyLen);
        r += "HTTP/1.1 ";
        r += std::to_string(status).c_str();
        r += ' ';
        r.append(reason.data(), reason.size());
        r += "\r\nContent-Type: ";
        r.append(type.data(), type.size());
        r += "\r\nContent-Length: ";
        r += std::to_string(bodyLen).c_str();
        r += "\r\nConnection: close\r\nCache-Control: ";
        r.append(cache.data(), cache.size());
        r += "\r\n";
        r.append(extra.data(), extra.size());
        r += "\r\n";
        return r;
    }

    Conn* phone(int id)
    {
        for (Conn& c : conns_)
            if (!c.dead && c.state == State::Phone && c.id == id) return &c;
        return nullptr;
    }

    bool slotBusy() const
    {
        for (const Conn& c : conns_)
            if (!c.dead && !c.isPhone) return true;
        return false;
    }

    size_t phoneSockets() const
    {
        size_t n = 0;
        for (const Conn& c : conns_)
            if (!c.dead && c.isPhone) n++;
        return n;
    }

    bool inCooldown(uint32_t ip, uint64_t now)
    {
        auto it = cooldown_.find(ip);
        if (it == cooldown_.end()) return false;
        if (now - it->second < kFailCooldownMs) return true;
        cooldown_.erase(it);
        return false;
    }

    void keyFailed(uint32_t ip, uint64_t now)
    {
        if (cooldown_.size() >= kMaxCooldownIps)
        {
            for (auto it = cooldown_.begin(); it != cooldown_.end();)
                it = now - it->second >= kFailCooldownMs ? cooldown_.erase(it) : std::next(it);
            if (cooldown_.size() >= kMaxCooldownIps) cooldown_.erase(cooldown_.begin());
        }
        cooldown_[ip] = now;
    }

    bool keyOk(const Request& r) const
    {
        return !cfg_.key.empty() && keysEqual(queryParam(r.query, "key"), cfg_.key);
    }

    void acceptNew(uint64_t now)
    {
        // Plain HTTP is handled one connection at a time; the rest wait in the backlog.
        for (int i = 0; i < 16 && !slotBusy(); i++)
        {
            sockaddr_in a{};
            socklen_t al = sizeof a;
            int fd = ::accept(listenFd_, reinterpret_cast<sockaddr*>(&a), &al);
            if (fd < 0)
            {
                const int e = errno;
                if (e == EINTR || e == ECONNABORTED) continue; // that one is gone; try the next
                if (e == EAGAIN || e == EWOULDBLOCK) return;   // nothing waiting
                // Anything else (e.g. the network went down under the listener) will not heal:
                // stop, so listening() is false and the owner starts a fresh listener.
                note("accept failed (errno %d): stopping", e);
                stop();
                return;
            }
            const uint32_t ip = a.sin_addr.s_addr;
            if (inCooldown(ip, now) || !setNonBlocking(fd))
            {
                ::close(fd); // no bytes sent
                continue;
            }
            Conn c;
            c.fd = fd;
            c.ip = ip;
            c.since = now;
            c.lastProgress = now;
            conns_.push_back(std::move(c));
        }
    }

    void note(const char* fmt, ...)
    {
        if (!cfg_.log) return;
        char line[160];
        va_list ap;
        va_start(ap, fmt);
        std::vsnprintf(line, sizeof line, fmt, ap);
        va_end(ap);
        cfg_.log(line);
    }

    void hardClose(Conn& c, const char* why)
    {
        if (c.isPhone && !c.dead) note("phone %d dropped: %s (errno %d, pending %zu)", c.id, why, errno, c.pending());
        if (c.fd >= 0) ::close(c.fd);
        c.fd = -1;
        c.dead = true;
    }

    static void enqueue(Conn& c, Bytes f, uint64_t now)
    {
        if (c.pending() == 0) c.lastProgress = now;
        c.queued += f.size();
        c.queue.push_back(std::move(f));
    }

    void queueText(Conn& c, Bytes f, uint64_t now)
    {
        enqueue(c, std::move(f), now);
        if (c.queued > kMaxQueuedText) hardClose(c, "text queue over 256 KB");
        else flush(c, now);
    }

    void flush(Conn& c, uint64_t now)
    {
        while (true)
        {
            if (c.curOff == c.cur.size())
            {
                Bytes().swap(c.cur);
                c.curOff = 0;
                if (c.queue.empty()) break;
                c.cur = std::move(c.queue.front());
                c.queue.pop_front();
                c.queued -= c.cur.size();
            }
            ssize_t n = ::send(c.fd, c.cur.data() + c.curOff, c.cur.size() - c.curOff, kSendFlags);
            if (n > 0)
            {
                c.curOff += (size_t)n;
                c.lastProgress = now;
                continue;
            }
            if (n < 0 && wouldBlock(errno)) break;
            hardClose(c, "send failed");
            return;
        }
        if (c.state == State::Closing && c.pending() == 0 && !c.shut)
        {
            // Everything sent: half-close and drain the peer, so close() does not reset the
            // connection (which can discard our response) while request bytes are unread.
            // The socket keeps its place (HTTP slot or phone place) until it is closed.
            ::shutdown(c.fd, SHUT_WR);
            c.shut = true;
            if (!c.isPhone) c.deadline = now + kDrainMs;
        }
    }

    void reply(Conn& c, Bytes response, uint64_t now)
    {
        c.state = State::Closing;
        c.deadline = 0; // the stall rule covers a slow reader
        Bytes().swap(c.in);
        enqueue(c, std::move(response), now);
        flush(c, now);
    }

    void reply(Conn& c, int code, std::string_view reason, std::string_view type, const void* body, size_t n,
               uint64_t now, std::string_view extra = {}, std::string_view cache = "no-cache")
    {
        Bytes r = responseHead(code, reason, type, n, extra, cache);
        if (n) r.append(static_cast<const char*>(body), n);
        reply(c, std::move(r), now);
    }

    void replyStatus(Conn& c, int code, std::string_view reason, uint64_t now, std::string_view extra = {})
    {
        reply(c, code, reason, "text/plain; charset=utf-8", reason.data(), reason.size(), now, extra);
    }

    void closePhone(Conn& c, const char* payload, size_t n, uint64_t now)
    {
        if (c.state == State::Phone)
            note("phone %d closing: code %u", c.id, n >= 2 ? ((unsigned)(uint8_t)payload[0] << 8) | (uint8_t)payload[1] : 0u);
        c.state = State::Closing;
        Bytes().swap(c.in);
        c.deadline = now + kPhoneCloseMs;
        enqueue(c, frame(0x8, payload, n), now);
        flush(c, now);
    }

    void closePhone(Conn& c, uint16_t code, uint64_t now)
    {
        const char p[2] = {(char)(code >> 8), (char)(code & 0xFF)};
        closePhone(c, p, 2, now);
    }

    void readConn(Conn& c, std::vector<std::string>& in, std::vector<int>& joined, uint64_t now)
    {
        for (int i = 0; i < 8 && !c.dead; i++)
        {
            ssize_t n = ::recv(c.fd, rbuf_.data(), rbuf_.size(), 0);
            if (n == 0)
            {
                hardClose(c, "phone closed (EOF)");
                return;
            }
            if (n < 0)
            {
                if (!wouldBlock(errno)) hardClose(c, "recv failed");
                return;
            }
            if (c.state == State::Closing) continue; // drained and discarded
            c.in.append(rbuf_.data(), (size_t)n);
            if (c.state == State::Http) handleHttp(c, in, joined, now);
            else
            {
                c.lastInbound = now;
                c.pingSent = false;
                handleFrames(c, in, now);
            }
            if ((size_t)n < rbuf_.size()) return;
        }
    }

    void handleHttp(Conn& c, std::vector<std::string>& in, std::vector<int>& joined, uint64_t now)
    {
        Request r;
        size_t used = 0;
        switch (parseRequest(std::string_view(c.in.data(), c.in.size()), r, used))
        {
        case Parse::Incomplete: return;
        case Parse::TooLarge: replyStatus(c, 431, "Request Header Fields Too Large", now); return;
        case Parse::Bad: replyStatus(c, 400, "Bad Request", now); return;
        case Parse::Ok: break;
        }
        c.in.erase(0, used);
        if (r.method != "GET")
            replyStatus(c, 405, "Method Not Allowed", now, "Allow: GET\r\n");
        else if (r.path == "/ws")
            handleUpgrade(c, r, in, joined, now);
        else if (r.path.rfind("/icon/", 0) == 0)
            handleIcon(c, r, now);
        else
            handleFile(c, r, now);
    }

    static bool equalsLower(std::string_view s, std::string_view lowerWord)
    {
        if (s.size() != lowerWord.size()) return false;
        for (size_t i = 0; i < s.size(); i++)
        {
            char ch = s[i];
            if (ch >= 'A' && ch <= 'Z') ch = (char)(ch - 'A' + 'a');
            if (ch != lowerWord[i]) return false;
        }
        return true;
    }

    static std::string_view header(const Request& r, const char* name)
    {
        auto it = r.headers.find(name);
        return it == r.headers.end() ? std::string_view() : std::string_view(it->second);
    }

    void handleUpgrade(Conn& c, const Request& r, std::vector<std::string>& in, std::vector<int>& joined,
                       uint64_t now)
    {
        if (!keyOk(r))
        {
            keyFailed(c.ip, now);
            replyStatus(c, 403, "Forbidden", now);
            return;
        }
        const std::string_view wsKey = header(r, "sec-websocket-key");
        if (!equalsLower(header(r, "upgrade"), "websocket") || wsKey.empty())
        {
            replyStatus(c, 400, "Bad Request", now);
            return;
        }
        if (phoneSockets() >= cfg_.maxPhones) // closing phones still hold their place
        {
            replyStatus(c, 503, "Service Unavailable", now);
            return;
        }
        c.state = State::Phone;
        c.isPhone = true;
        c.id = nextId_++;
        c.lastInbound = now;
        joined.push_back(c.id);
        const std::string accept = wsAccept(wsKey);
        Bytes head = "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                     "Sec-WebSocket-Accept: ";
        head.append(accept.data(), accept.size());
        head += "\r\n\r\n";
        enqueue(c, std::move(head), now);
        flush(c, now);
        if (!c.dead && !c.in.empty()) handleFrames(c, in, now);
    }

    void handleIcon(Conn& c, const Request& r, uint64_t now)
    {
        if (!keyOk(r))
        {
            keyFailed(c.ip, now);
            replyStatus(c, 403, "Forbidden", now);
            return;
        }
        uint64_t tid = 0;
        std::vector<uint8_t> data;
        if (parseTid(std::string_view(r.path).substr(6), tid) && cfg_.icon) data = cfg_.icon(tid);
        if (data.empty())
        {
            replyStatus(c, 404, "Not Found", now);
            return;
        }
        const char* type = "application/octet-stream";
        if (data.size() >= 2 && data[0] == 0xFF && data[1] == 0xD8) type = "image/jpeg";
        else if (data.size() >= 4 && data[0] == 0x89 && data[1] == 'P' && data[2] == 'N' && data[3] == 'G')
            type = "image/png";
        // A title's icon does not change: the phone may keep it a day (pages stay no-cache).
        reply(c, 200, "OK", type, data.data(), data.size(), now, {}, "private, max-age=86400");
    }

    enum class FileRead { Ok, Missing, TooLarge };

    // Builds the whole 200 response (head + body) in `out`, reading the file straight into it.
    FileRead fileResponse(const std::string& rel, const char* type, Bytes& out) const
    {
        std::ifstream f;
        f.rdbuf()->pubsetbuf(nullptr, 0); // unbuffered: no stream buffer on the global heap
        f.open(cfg_.root + "/" + rel, std::ios::binary);
        if (!f) return FileRead::Missing;
        f.seekg(0, std::ios::end);
        const std::streamoff size = f.tellg();
        if (size < 0) return FileRead::Missing;
        if ((uint64_t)size > kMaxFileBytes) return FileRead::TooLarge; // never read
        f.seekg(0, std::ios::beg);
        out = responseHead(200, "OK", type, (size_t)size);
        const size_t head = out.size();
        out.resize(head + (size_t)size);
        if (size > 0 && !f.read(out.data() + head, size)) return FileRead::Missing;
        return FileRead::Ok;
    }

    void handleFile(Conn& c, const Request& r, uint64_t now)
    {
        auto rel = safeRelativePath(r.path);
        const char* type = rel ? mimeFor(*rel) : nullptr;
        if (!type)
        {
            replyStatus(c, 404, "Not Found", now);
            return;
        }
        Bytes resp;
        switch (fileResponse(*rel, type, resp))
        {
        case FileRead::Ok: reply(c, std::move(resp), now); return;
        case FileRead::TooLarge: replyStatus(c, 500, "File Too Large", now); return;
        case FileRead::Missing:
            if (*rel == "index.html") reply(c, 200, "OK", type, kMissingPage.data(), kMissingPage.size(), now);
            else replyStatus(c, 404, "Not Found", now);
            return;
        }
    }

    // Header of a client frame; same rules as lan_http's decodeFrame, without copying the payload.
    struct FrameHead
    {
        uint8_t opcode = 0;
        size_t payloadAt = 0;
        size_t len = 0;
        uint8_t mask[4] = {};
    };

    static FrameParse peekFrame(const char* p, size_t n, FrameHead& h)
    {
        if (n < 2) return FrameParse::Incomplete;
        const uint8_t b0 = (uint8_t)p[0], b1 = (uint8_t)p[1];
        if (!(b0 & 0x80) || (b0 & 0x70)) return FrameParse::Bad;
        const uint8_t opcode = b0 & 0x0F;
        if (opcode == 0) return FrameParse::Bad;
        if (!(b1 & 0x80)) return FrameParse::Bad;
        uint64_t len = b1 & 0x7F;
        size_t pos = 2;
        if (len == 126)
        {
            if (n < 4) return FrameParse::Incomplete;
            len = (uint64_t)(uint8_t)p[2] << 8 | (uint8_t)p[3];
            pos = 4;
        }
        else if (len == 127)
        {
            if (n < 10) return FrameParse::Incomplete;
            len = 0;
            for (int i = 0; i < 8; i++) len = (len << 8) | (uint8_t)p[2 + i];
            pos = 10;
        }
        if (len > kMaxPhoneFrame) return FrameParse::TooLarge;
        if (n < pos + 4 + len) return FrameParse::Incomplete;
        for (int i = 0; i < 4; i++) h.mask[i] = (uint8_t)p[pos + i];
        h.opcode = opcode;
        h.payloadAt = pos + 4;
        h.len = (size_t)len;
        return FrameParse::Ok;
    }

    static void unmask(const char* src, const FrameHead& h, char* dst)
    {
        for (size_t i = 0; i < h.len; i++) dst[i] = (char)((uint8_t)src[h.payloadAt + i] ^ h.mask[i & 3]);
    }

    void handleFrames(Conn& c, std::vector<std::string>& in, uint64_t now)
    {
        size_t off = 0;
        while (c.state == State::Phone && !c.dead)
        {
            FrameHead h;
            const char* p = c.in.data() + off;
            FrameParse r = peekFrame(p, c.in.size() - off, h);
            if (r == FrameParse::Incomplete) break;
            if (r == FrameParse::TooLarge)
            {
                closePhone(c, (uint16_t)1009, now);
                return;
            }
            if (r == FrameParse::Bad)
            {
                closePhone(c, (uint16_t)1002, now);
                return;
            }
            off += h.payloadAt + h.len;
            const uint8_t op = h.opcode;
            const bool reserved = (op >= 0x3 && op <= 0x7) || op >= 0xB;
            if (reserved || ((op & 0x8) && h.len > 125))
            {
                closePhone(c, (uint16_t)1002, now);
                return;
            }
            if (op == 0x1)
            {
                std::string text(h.len, '\0');
                unmask(p, h, text.data());
                in.push_back(std::move(text));
            }
            else if (op == 0x8 || op == 0x9)
            {
                char ctl[125];
                unmask(p, h, ctl);
                if (op == 0x8)
                {
                    closePhone(c, ctl, h.len >= 2 ? 2 : 0, now); // echo the status code
                    return;
                }
                enqueue(c, frame(0xA, ctl, h.len), now);
                if (c.queued > kMaxQueuedText) hardClose(c, "text queue over 256 KB");
            }
            // binary frames from a phone and pongs are ignored (a pong already counted as inbound)
        }
        if (c.state == State::Phone && !c.dead) c.in.erase(0, off);
    }
};

} // namespace switchu::daemon::lan
