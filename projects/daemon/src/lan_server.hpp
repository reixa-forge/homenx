// Non-blocking LAN server for the companion: static files, title icons and phone WebSockets.
// Header-only, POSIX sockets only (no libnx, no threads) so it builds for the Switch and is
// tested on the host. Everything happens in pump(), which never blocks; time comes from
// ServerConfig::nowMs so tests can drive it with a fake clock.
#pragma once

#include "lan_http.hpp"

#include <arpa/inet.h>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <fcntl.h>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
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

struct ServerConfig
{
    uint16_t port = 8765;
    std::string root;
    std::string key;
    size_t maxPhones = 2;
    std::function<std::vector<uint8_t>(uint64_t)> icon;
    std::function<uint64_t()> nowMs;
};

inline constexpr int kListenBacklog = 2;
inline constexpr size_t kMaxPhoneFrame = 65536;
inline constexpr size_t kMaxQueuedText = 256 * 1024;
inline constexpr uint64_t kStallMs = 30000;
inline constexpr uint64_t kFailCooldownMs = 2000;
inline constexpr uint64_t kHttpRequestMs = 5000;
inline constexpr uint64_t kDrainMs = 1000;      // after our FIN: wait this long for the peer's
inline constexpr uint64_t kPhoneCloseMs = 2000; // a closing phone gets this long to take its close frame
inline constexpr size_t kMaxDraining = 4;
inline constexpr size_t kMaxCooldownIps = 64;
inline constexpr size_t kMaxFileBytes = 8u * 1024 * 1024;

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
        if (::bind(fd, reinterpret_cast<sockaddr*>(&a), sizeof a) != 0 || ::listen(fd, kListenBacklog) != 0 ||
            !setNonBlocking(fd))
        {
            ::close(fd);
            return false;
        }
        sockaddr_in b{};
        socklen_t bl = sizeof b;
        if (::getsockname(fd, reinterpret_cast<sockaddr*>(&b), &bl) != 0)
        {
            ::close(fd);
            return false;
        }
        listenFd_ = fd;
        port_ = ntohs(b.sin_port);
        return true;
    }

    void stop()
    {
        for (Conn& c : conns_)
            if (c.fd >= 0) ::close(c.fd);
        conns_.clear();
        if (listenFd_ >= 0) ::close(listenFd_);
        listenFd_ = -1;
        port_ = 0;
        cooldown_.clear();
    }

    bool listening() const { return listenFd_ >= 0; }
    uint16_t port() const { return port_; }
    void setKey(std::string key) { cfg_.key = std::move(key); }

    size_t phones() const
    {
        size_t n = 0;
        for (const Conn& c : conns_)
            if (!c.dead && c.state == State::Phone) n++;
        return n;
    }

    void pump(std::vector<std::string>& in, std::vector<int>& joined)
    {
        if (listenFd_ < 0) return;
        const uint64_t now = nowMs();
        acceptNew(now);

        std::vector<pollfd> pfds;
        pfds.reserve(conns_.size());
        for (const Conn& c : conns_) pfds.push_back(pollfd{c.dead ? -1 : c.fd, POLLIN, 0});
        if (!pfds.empty() && ::poll(pfds.data(), (nfds_t)pfds.size(), 0) > 0)
        {
            for (size_t i = 0; i < pfds.size(); i++)
                if (!conns_[i].dead && (pfds[i].revents & (POLLIN | POLLHUP | POLLERR)))
                    readConn(conns_[i], in, joined, now);
        }

        for (Conn& c : conns_)
            if (!c.dead && (c.pending() > 0 || (c.state == State::Closing && !c.shut))) flush(c, now);

        for (Conn& c : conns_)
        {
            if (c.dead) continue;
            if (c.state == State::Http && now - c.since >= kHttpRequestMs) hardClose(c);
            else if (c.pending() > 0 && now - c.lastProgress >= kStallMs) hardClose(c);
            else if (c.state == State::Closing && c.deadline && now >= c.deadline) hardClose(c);
        }
        reap();
    }

    void sendText(const std::string& json) { sendText(json.data(), json.size()); }

    void sendText(const char* data, size_t n)
    {
        const std::string frame = encodeFrame(0x1, data, n);
        const uint64_t now = nowMs();
        for (Conn& c : conns_)
            if (!c.dead && c.state == State::Phone) queueText(c, frame, now);
    }

    void sendTextTo(int phoneId, const std::string& json)
    {
        if (Conn* c = phone(phoneId)) queueText(*c, encodeFrame(0x1, json.data(), json.size()), nowMs());
    }

    // Per phone: dropped while that phone still has unsent bytes.
    void sendBinary(const void* data, size_t n)
    {
        std::string frame;
        const uint64_t now = nowMs();
        for (Conn& c : conns_)
        {
            if (c.dead || c.state != State::Phone || c.pending() > 0) continue;
            if (frame.empty()) frame = encodeFrame(0x2, data, n);
            enqueue(c, frame, now);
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
        int id = 0;
        uint32_t ip = 0;
        bool slot = false;  // holds the single plain-HTTP slot
        bool dead = false;
        bool shut = false;  // our side shut down for writing; draining
        uint64_t since = 0; // accept time
        uint64_t lastProgress = 0;
        uint64_t deadline = 0; // Closing: hard close at this time (0 = none)
        std::string in;
        std::string cur; // the one frame/response being sent
        size_t curOff = 0;
        std::deque<std::string> queue; // whole frames not started yet
        size_t queued = 0;
        size_t pending() const { return cur.size() - curOff + queued; }
    };

    ServerConfig cfg_;
    int listenFd_ = -1;
    uint16_t port_ = 0;
    int nextId_ = 1;
    std::vector<Conn> conns_;
    std::map<uint32_t, uint64_t> cooldown_; // ip (network order) -> failure time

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

    Conn* phone(int id)
    {
        for (Conn& c : conns_)
            if (!c.dead && c.state == State::Phone && c.id == id) return &c;
        return nullptr;
    }

    bool slotBusy() const
    {
        for (const Conn& c : conns_)
            if (!c.dead && c.slot) return true;
        return false;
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
            if (fd < 0) return;
            const uint32_t ip = a.sin_addr.s_addr;
            if (inCooldown(ip, now) || !setNonBlocking(fd))
            {
                ::close(fd); // no bytes sent
                continue;
            }
            Conn c;
            c.fd = fd;
            c.ip = ip;
            c.slot = true;
            c.since = now;
            c.lastProgress = now;
            conns_.push_back(std::move(c));
        }
    }

    void hardClose(Conn& c)
    {
        if (c.fd >= 0) ::close(c.fd);
        c.fd = -1;
        c.dead = true;
        c.slot = false;
    }

    void reap()
    {
        std::erase_if(conns_, [](const Conn& c) { return c.dead; });
    }

    void enqueue(Conn& c, std::string frame, uint64_t now)
    {
        if (c.pending() == 0) c.lastProgress = now;
        c.queued += frame.size();
        c.queue.push_back(std::move(frame));
    }

    void queueText(Conn& c, std::string frame, uint64_t now)
    {
        enqueue(c, std::move(frame), now);
        if (c.queued > kMaxQueuedText) hardClose(c);
        else flush(c, now);
    }

    void flush(Conn& c, uint64_t now)
    {
        while (true)
        {
            if (c.curOff == c.cur.size())
            {
                std::string().swap(c.cur);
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
            hardClose(c);
            return;
        }
        if (c.state == State::Closing && c.pending() == 0 && !c.shut)
        {
            // Everything sent: half-close and drain the peer so close() does not reset the
            // connection while unread request bytes would discard our response.
            c.slot = false;
            size_t draining = 0;
            for (const Conn& o : conns_)
                if (!o.dead && o.shut) draining++;
            if (draining >= kMaxDraining)
            {
                hardClose(c);
                return;
            }
            ::shutdown(c.fd, SHUT_WR);
            c.shut = true;
            c.deadline = now + kDrainMs;
        }
    }

    void reply(Conn& c, std::string response, uint64_t now)
    {
        c.state = State::Closing; // keeps the HTTP slot until the response is out
        c.deadline = 0;
        c.in.clear();
        enqueue(c, std::move(response), now);
        flush(c, now);
    }

    void replyStatus(Conn& c, int code, std::string_view reason, uint64_t now, std::string_view extra = {})
    {
        reply(c, httpResponse(code, reason, "text/plain; charset=utf-8", reason, extra), now);
    }

    void closePhone(Conn& c, std::string payload, uint64_t now)
    {
        c.state = State::Closing;
        c.slot = false;
        c.in.clear();
        c.deadline = now + kPhoneCloseMs;
        enqueue(c, encodeFrame(0x8, payload.data(), payload.size()), now);
        flush(c, now);
    }

    void closePhone(Conn& c, uint16_t code, uint64_t now)
    {
        std::string p;
        p += (char)(code >> 8);
        p += (char)(code & 0xFF);
        closePhone(c, std::move(p), now);
    }

    void readConn(Conn& c, std::vector<std::string>& in, std::vector<int>& joined, uint64_t now)
    {
        char buf[16384];
        for (int i = 0; i < 8 && !c.dead; i++)
        {
            ssize_t n = ::recv(c.fd, buf, sizeof buf, 0);
            if (n == 0)
            {
                hardClose(c);
                return;
            }
            if (n < 0)
            {
                if (!wouldBlock(errno)) hardClose(c);
                return;
            }
            if (c.state == State::Closing) continue; // drained and discarded
            c.in.append(buf, (size_t)n);
            if (c.state == State::Http) handleHttp(c, in, joined, now);
            else if (c.state == State::Phone) handleFrames(c, in, now);
            if ((size_t)n < sizeof buf) return;
        }
    }

    void handleHttp(Conn& c, std::vector<std::string>& in, std::vector<int>& joined, uint64_t now)
    {
        Request r;
        size_t used = 0;
        switch (parseRequest(c.in, r, used))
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

    static std::string lower(std::string s)
    {
        for (char& ch : s)
            if (ch >= 'A' && ch <= 'Z') ch = (char)(ch - 'A' + 'a');
        return s;
    }

    static std::string header(const Request& r, const char* name)
    {
        auto it = r.headers.find(name);
        return it == r.headers.end() ? std::string() : it->second;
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
        const std::string wsKey = header(r, "sec-websocket-key");
        if (lower(header(r, "upgrade")) != "websocket" || wsKey.empty())
        {
            replyStatus(c, 400, "Bad Request", now);
            return;
        }
        if (phones() >= cfg_.maxPhones)
        {
            replyStatus(c, 503, "Service Unavailable", now);
            return;
        }
        c.state = State::Phone;
        c.slot = false;
        c.id = nextId_++;
        joined.push_back(c.id);
        enqueue(c,
                "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                "Sec-WebSocket-Accept: " +
                    wsAccept(wsKey) + "\r\n\r\n",
                now);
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
        reply(c, httpResponse(200, "OK", type, std::string_view((const char*)data.data(), data.size())), now);
    }

    bool readFile(const std::string& rel, std::string& out) const
    {
        std::ifstream f(cfg_.root + "/" + rel, std::ios::binary);
        if (!f) return false;
        f.seekg(0, std::ios::end);
        std::streamoff size = f.tellg();
        if (size < 0 || (uint64_t)size > kMaxFileBytes) return false;
        f.seekg(0, std::ios::beg);
        out.assign((size_t)size, '\0');
        if (size > 0 && !f.read(out.data(), size)) return false;
        return true;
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
        std::string data;
        if (readFile(*rel, data)) reply(c, httpResponse(200, "OK", type, data), now);
        else if (*rel == "index.html") reply(c, httpResponse(200, "OK", type, kMissingPage), now);
        else replyStatus(c, 404, "Not Found", now);
    }

    void handleFrames(Conn& c, std::vector<std::string>& in, uint64_t now)
    {
        size_t off = 0;
        while (c.state == State::Phone && !c.dead)
        {
            Frame f;
            size_t used = 0;
            FrameParse p = decodeFrame(std::string_view(c.in).substr(off), f, used, kMaxPhoneFrame);
            if (p == FrameParse::Incomplete) break;
            if (p == FrameParse::TooLarge)
            {
                closePhone(c, (uint16_t)1009, now);
                return;
            }
            if (p == FrameParse::Bad)
            {
                closePhone(c, (uint16_t)1002, now);
                return;
            }
            off += used;
            const uint8_t op = f.opcode;
            const bool reserved = (op >= 0x3 && op <= 0x7) || op >= 0xB;
            if (reserved || ((op & 0x8) && f.payload.size() > 125))
            {
                closePhone(c, (uint16_t)1002, now);
                return;
            }
            switch (op)
            {
            case 0x1: in.push_back(std::move(f.payload)); break;
            case 0x8: closePhone(c, f.payload.size() >= 2 ? f.payload.substr(0, 2) : std::string(), now); return;
            case 0x9:
                enqueue(c, encodeFrame(0xA, f.payload.data(), f.payload.size()), now);
                if (c.queued > kMaxQueuedText) hardClose(c);
                break;
            default: break; // binary from a phone and pongs are ignored
            }
        }
        if (c.state == State::Phone && !c.dead) c.in.erase(0, off);
    }
};

} // namespace switchu::daemon::lan
