#include "lan_server.hpp"

#include <arpa/inet.h>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <memory>
#include <netinet/in.h>
#include <set>
#include <string>
#include <sys/socket.h>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>
#include <vector>

using namespace switchu::daemon::lan;

#define CHECK(c)                                                                            \
    do                                                                                      \
    {                                                                                       \
        if (!(c))                                                                           \
        {                                                                                   \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #c);      \
            std::abort();                                                                   \
        }                                                                                   \
    } while (0)

static uint64_t g_now = 1000000;
static const std::string kKey = "k3yK3yk3yK3y0123";
static const std::string kWsKey = "dGhlIHNhbXBsZSBub25jZQ==";
static const std::string kWsAccept = "s3pPLMBiTxaQ9kYGzzhZRbK+xOo=";
static const uint64_t kTid = 0x0100000000010000ULL;

struct H
{
    LanServer s;
    std::vector<std::string> in;
    std::vector<int> joined;
    void pump()
    {
        s.pump(in, joined);
        CHECK(s.openSockets() <= 1 + 2 + 1); // listener + maxPhones + one HTTP connection
    }
};

static ServerConfig config(const std::string& root)
{
    ServerConfig c;
    c.port = 0;
    c.root = root;
    c.key = kKey;
    c.nowMs = [] { return g_now; };
    c.icon = [](uint64_t tid) {
        return tid == kTid ? std::vector<uint8_t>{0xFF, 0xD8, 0xFF} : std::vector<uint8_t>{};
    };
    return c;
}

// Pumps the server until pred() holds or `ms` of real time pass.
template <class F> static bool pumpUntil(H& h, F pred, int ms = 2000)
{
    auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    while (true)
    {
        h.pump();
        if (pred()) return true;
        if (std::chrono::steady_clock::now() > end) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}

struct Client
{
    int fd = -1;
    std::string rx;
    bool eof = false;
    int err = 0;

    explicit Client(uint16_t port)
    {
        fd = ::socket(AF_INET, SOCK_STREAM, 0);
        CHECK(fd >= 0);
        timeval tv{2, 0};
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_port = htons(port);
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        CHECK(::connect(fd, (sockaddr*)&a, sizeof a) == 0);
    }
    ~Client() { closeNow(); }
    Client(const Client&) = delete;
    Client& operator=(const Client&) = delete;

    void closeNow()
    {
        if (fd >= 0) ::close(fd);
        fd = -1;
    }
    // Non-blocking read of whatever is available.
    void poll()
    {
        if (eof || fd < 0) return;
        char buf[65536];
        while (true)
        {
            ssize_t n = ::recv(fd, buf, sizeof buf, MSG_DONTWAIT);
            if (n > 0) { rx.append(buf, (size_t)n); continue; }
            if (n == 0) eof = true;
            else if (errno != EAGAIN && errno != EWOULDBLOCK) { eof = true; err = errno; }
            break;
        }
    }
};

// Sends everything, pumping the server whenever the socket would block.
static void sendAll(H& h, Client& c, const std::string& s)
{
    size_t off = 0;
    auto end = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (off < s.size())
    {
        ssize_t n = ::send(c.fd, s.data() + off, s.size() - off, MSG_DONTWAIT | MSG_NOSIGNAL);
        if (n > 0) { off += (size_t)n; continue; }
        CHECK(n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK));
        CHECK(std::chrono::steady_clock::now() < end);
        h.pump();
    }
}

static int status(const std::string& rx)
{
    if (rx.size() < 12 || rx.compare(0, 9, "HTTP/1.1 ") != 0) return -1;
    return std::atoi(rx.substr(9, 3).c_str());
}

static std::string body(const std::string& rx)
{
    size_t p = rx.find("\r\n\r\n");
    return p == std::string::npos ? std::string() : rx.substr(p + 4);
}

// Full request/response over a fresh connection; returns everything read until EOF.
static std::string request(H& h, const std::string& raw)
{
    Client c(h.s.port());
    sendAll(h, c, raw);
    CHECK(pumpUntil(h, [&] { c.poll(); return c.eof; }));
    return c.rx;
}

static std::string get(H& h, const std::string& target, const char* method = "GET")
{
    return request(h, std::string(method) + " " + target + " HTTP/1.1\r\nHost: sw\r\n\r\n");
}

static std::string wsRequest(const std::string& key)
{
    return "GET /ws?key=" + key +
           " HTTP/1.1\r\nHost: sw\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: " + kWsKey +
           "\r\nSec-WebSocket-Version: 13\r\n\r\n";
}

// Connects and sends a /ws request; returns once the response head (or EOF) arrived.
// On 101 the head is removed from rx so it holds only frames.
static std::unique_ptr<Client> upgrade(H& h, const std::string& key, int* st = nullptr)
{
    auto c = std::make_unique<Client>(h.s.port());
    sendAll(h, *c, wsRequest(key));
    CHECK(pumpUntil(h, [&] { c->poll(); return c->eof || c->rx.find("\r\n\r\n") != std::string::npos; }));
    int code = status(c->rx);
    if (st) *st = code;
    if (code == 101)
    {
        CHECK(c->rx.find("Sec-WebSocket-Accept: " + kWsAccept + "\r\n") != std::string::npos);
        c->rx.erase(0, c->rx.find("\r\n\r\n") + 4);
    }
    return c;
}

static std::string maskedFrame(uint8_t opcode, const std::string& payload)
{
    std::string f;
    f += (char)(0x80 | opcode);
    size_t n = payload.size();
    if (n < 126) f += (char)(0x80 | n);
    else if (n < 65536) { f += (char)(0x80 | 126); f += (char)(n >> 8); f += (char)(n & 0xff); }
    else { f += (char)(0x80 | 127); for (int i = 7; i >= 0; i--) f += (char)((uint64_t)n >> (8 * i)); }
    const uint8_t key[4] = {9, 8, 7, 6};
    f.append((const char*)key, 4);
    for (size_t i = 0; i < n; i++) f += (char)(payload[i] ^ key[i & 3]);
    return f;
}

// Pops one unmasked server frame from rx.
static bool popFrame(std::string& rx, uint8_t& op, std::string& payload)
{
    if (rx.size() < 2) return false;
    uint8_t b1 = (uint8_t)rx[1];
    CHECK(!(b1 & 0x80));
    uint64_t len = b1 & 0x7F;
    size_t pos = 2;
    if (len == 126)
    {
        if (rx.size() < 4) return false;
        len = (uint64_t)(uint8_t)rx[2] << 8 | (uint8_t)rx[3];
        pos = 4;
    }
    else if (len == 127)
    {
        if (rx.size() < 10) return false;
        len = 0;
        for (int i = 0; i < 8; i++) len = (len << 8) | (uint8_t)rx[2 + i];
        pos = 10;
    }
    if (rx.size() < pos + len) return false;
    CHECK((uint8_t)rx[0] & 0x80);
    op = (uint8_t)rx[0] & 0x0F;
    payload = rx.substr(pos, (size_t)len);
    rx.erase(0, pos + (size_t)len);
    return true;
}

// <tmp>/root is the server root; <tmp>/outside.html sits next to it (must never be served).
static std::string makeDir(bool withIndex)
{
    char tmpl[] = "/tmp/lan_server_test.XXXXXX";
    CHECK(::mkdtemp(tmpl) != nullptr);
    std::string d = tmpl;
    CHECK(::mkdir((d + "/root").c_str(), 0700) == 0);
    std::ofstream(d + "/outside.html") << "<p>outside</p>";
    if (withIndex)
    {
        std::ofstream(d + "/root/index.html") << "<p>hi</p>";
        std::ofstream(d + "/root/mid.js") << std::string(300 * 1024, 'm');
        std::ofstream(d + "/root/big.js") << std::string(600 * 1024, 'b');
    }
    return d;
}

static void removeDir(const std::string& d)
{
    ::unlink((d + "/root/index.html").c_str());
    ::unlink((d + "/root/mid.js").c_str());
    ::unlink((d + "/root/big.js").c_str());
    ::unlink((d + "/outside.html").c_str());
    ::rmdir((d + "/root").c_str());
    ::rmdir(d.c_str());
}

// Counting byte heap: a 16-byte header keeps each block's size.
static size_t g_allocs = 0, g_outstanding = 0;
static void* countAlloc(size_t n)
{
    char* p = static_cast<char*>(std::malloc(n + 16));
    if (!p) return nullptr;
    std::memcpy(p, &n, sizeof n);
    g_allocs++;
    g_outstanding += n;
    return p + 16;
}
static void countFree(void* q)
{
    if (!q) return;
    char* p = static_cast<char*>(q) - 16;
    size_t n = 0;
    std::memcpy(&n, p, sizeof n);
    g_outstanding -= n;
    std::free(p);
}

int main()
{
    const std::string base = makeDir(true);
    const std::string emptyBase = makeDir(false);
    const std::string root = base + "/root";
    const std::string empty = emptyBase + "/root";

    { // serves_files
        H h;
        CHECK(h.s.start(config(root)));
        CHECK(h.s.listening() && h.s.port() != 0);
        std::string r = get(h, "/");
        CHECK(status(r) == 200);
        CHECK(r.find("Content-Type: text/html") != std::string::npos);
        CHECK(body(r) == "<p>hi</p>");
        CHECK(status(get(h, "/nope.js")) == 404);
        CHECK(status(get(h, "/", "POST")) == 405);
        CHECK(status(get(h, "/../outside.html")) == 404);
        CHECK(status(get(h, "/mid.js")) == 200); // 300 KB: under the 512 KB cap
        CHECK(status(get(h, "/big.js")) != 200); // over the 512 KB cap: never read
        CHECK(get(h, "/").find("Cache-Control: no-cache\r\n") != std::string::npos); // pages: no-cache
        CHECK(status(request(h, "GET / HTTP/1.1\r\nX: " + std::string(5000, 'a') + "\r\n\r\n")) == 431);
        CHECK(status(request(h, "garbage\r\n\r\n")) == 400);
    }
    { // missing_page
        H h;
        CHECK(h.s.start(config(empty)));
        std::string r = get(h, "/");
        CHECK(status(r) == 200);
        CHECK(body(r) == kMissingPage);
    }
    { // ws_key
        H h;
        CHECK(h.s.start(config(root)));
        int st = 0;
        auto bad = upgrade(h, "wrong", &st);
        CHECK(st == 403);
        CHECK(h.joined.empty() && h.s.phones() == 0);
        g_now += 2001;
        auto ok = upgrade(h, kKey, &st);
        CHECK(st == 101);
        CHECK(h.joined.size() == 1 && h.s.phones() == 1);
        int id = h.joined[0];
        sendAll(h, *ok, maskedFrame(1, "{\"cmd\":\"hello\"}"));
        CHECK(pumpUntil(h, [&] { return !h.in.empty(); }));
        CHECK(h.in.size() == 1 && h.in[0] == "{\"cmd\":\"hello\"}");
        h.s.sendTextTo(id, "{\"type\":\"x\"}");
        uint8_t op = 0;
        std::string p;
        CHECK(pumpUntil(h, [&] { ok->poll(); return popFrame(ok->rx, op, p); }));
        CHECK(op == 1 && p == "{\"type\":\"x\"}" && ok->rx.empty());
        // invalid UTF-8 in a text message (a name cut mid-character) goes out repaired: browsers
        // drop the whole connection (close 1002) on a text frame that isn't UTF-8
        h.s.sendTextTo(id, "{\"name\":\"Caf\xc3\"}");
        CHECK(pumpUntil(h, [&] { ok->poll(); return popFrame(ok->rx, op, p); }));
        CHECK(op == 1 && p == "{\"name\":\"Caf\xef\xbf\xbd\"}");
        const std::string broken = "{\"n\":\"\xe3\x83\"}";
        h.s.sendText(broken.data(), broken.size());
        CHECK(pumpUntil(h, [&] { ok->poll(); return popFrame(ok->rx, op, p); }));
        CHECK(op == 1 && p == "{\"n\":\"\xef\xbf\xbd\"}");
        h.s.sendText(std::string("{\"n\":\"\x80\"}"));
        CHECK(pumpUntil(h, [&] { ok->poll(); return popFrame(ok->rx, op, p); }));
        CHECK(op == 1 && p == "{\"n\":\"\xef\xbf\xbd\"}");
        // ping -> pong with the same payload
        sendAll(h, *ok, maskedFrame(9, "pp"));
        CHECK(pumpUntil(h, [&] { ok->poll(); return popFrame(ok->rx, op, p); }));
        CHECK(op == 10 && p == "pp");
        // close -> close echoed, phone gone
        sendAll(h, *ok, maskedFrame(8, std::string("\x03\xe8", 2)));
        CHECK(pumpUntil(h, [&] { ok->poll(); return ok->eof; }));
        CHECK(popFrame(ok->rx, op, p) && op == 8 && p == std::string("\x03\xe8", 2));
        CHECK(h.s.phones() == 0);
        // /ws with a non-GET method
        CHECK(status(request(h, "POST /ws?key=" + kKey + " HTTP/1.1\r\n\r\n")) == 405);
        g_now += 2001;
    }
    { // cooldown
        H h;
        CHECK(h.s.start(config(root)));
        int st = 0;
        auto bad = upgrade(h, "nope", &st);
        CHECK(st == 403);
        bad->closeNow(); // frees the HTTP slot once the server sees EOF
        CHECK(pumpUntil(h, [&] { return h.s.openSockets() == 1; }));
        g_now += 500;
        {
            Client c(h.s.port());
            sendAll(h, c, wsRequest(kKey));
            CHECK(pumpUntil(h, [&] { c.poll(); return c.eof; }));
            CHECK(c.rx.empty());
            CHECK(h.s.phones() == 0);
        }
        g_now += 1501;
        auto ok = upgrade(h, kKey, &st);
        CHECK(st == 101 && h.s.phones() == 1);
        // missing server key never matches
        h.s.setKey("");
        g_now += 2001;
        CHECK(status(request(h, wsRequest(""))) == 403);
        g_now += 2001;
    }
    { // phone_cap
        H h;
        CHECK(h.s.start(config(root)));
        int st = 0;
        auto a = upgrade(h, kKey, &st);
        CHECK(st == 101);
        auto b = upgrade(h, kKey, &st);
        CHECK(st == 101);
        auto c = upgrade(h, kKey, &st);
        CHECK(st == 503);
        CHECK(h.s.phones() == 2);
    }
    { // icon
        H h;
        CHECK(h.s.start(config(root)));
        std::string r = get(h, "/icon/0100000000010000?key=" + kKey);
        CHECK(status(r) == 200);
        CHECK(r.find("Content-Type: image/jpeg") != std::string::npos);
        CHECK(body(r) == std::string("\xFF\xD8\xFF", 3));
        CHECK(r.find("Cache-Control: private, max-age=86400\r\n") != std::string::npos);
        CHECK(r.find("no-cache") == std::string::npos);
        CHECK(status(get(h, "/icon/0100000000020000?key=" + kKey)) == 404);
        CHECK(status(get(h, "/icon/zz?key=" + kKey)) == 404);
        CHECK(status(get(h, "/icon/0100000000010000?key=bad")) == 403);
        g_now += 2001;
    }
    { // split_request
        H h;
        CHECK(h.s.start(config(root)));
        Client c(h.s.port());
        sendAll(h, c, "GET / HTTP/1.1\r\nHo");
        pumpUntil(h, [] { return false; }, 50);
        c.poll();
        CHECK(!c.eof && c.rx.empty());
        sendAll(h, c, "st: sw\r\n\r\n");
        CHECK(pumpUntil(h, [&] { c.poll(); return c.eof; }));
        CHECK(status(c.rx) == 200 && body(c.rx) == "<p>hi</p>");
    }
    { // reconnect_cycles
        H h;
        CHECK(h.s.start(config(root)));
        for (int i = 0; i < 20; i++)
        {
            int st = 0;
            auto c = upgrade(h, kKey, &st);
            CHECK(st == 101);
            c->closeNow();
            CHECK(pumpUntil(h, [&] { return h.s.phones() == 0; }));
        }
        CHECK(h.s.phones() == 0);
        int st = 0;
        auto c = upgrade(h, kKey, &st);
        CHECK(st == 101 && h.s.phones() == 1);
        std::set<int> ids(h.joined.begin(), h.joined.end());
        CHECK(h.joined.size() == 21 && ids.size() == 21);
    }
    { // stalled_reader
        H h;
        CHECK(h.s.start(config(root)));
        int st = 0;
        auto c = upgrade(h, kKey, &st);
        CHECK(st == 101);
        int id = h.joined.at(0);
        std::vector<uint8_t> big(256 * 1024, 0x5A);
        for (int i = 0; i < 200; i++)
        {
            h.s.sendBinary(big.data(), big.size());
            CHECK(h.s.pendingBytes(id) <= 256 * 1024 + 14);
            h.pump();
            CHECK(h.s.pendingBytes(id) <= 256 * 1024 + 14);
        }
        CHECK(h.s.pendingBytes(id) > 0);
        CHECK(h.s.phones() == 1);
        g_now += 30001;
        h.pump();
        CHECK(h.s.phones() == 0);
        CHECK(h.s.pendingBytes(id) == 0);
    }
    { // text_overflow: queued text beyond 256 KB drops a phone that does not read
        H h;
        CHECK(h.s.start(config(root)));
        int st = 0;
        auto c = upgrade(h, kKey, &st);
        CHECK(st == 101);
        int id = h.joined.at(0);
        std::string chunk(16 * 1024, 'q');
        int sent = 0;
        while (h.s.phones() == 1 && sent < 4000)
        {
            h.s.sendText(chunk);
            CHECK(h.s.pendingBytes(id) <= 256 * 1024 + 2 * (16 * 1024 + 4));
            h.pump();
            sent++;
        }
        CHECK(h.s.phones() == 0);
    }
    { // oversize_frame
        H h;
        CHECK(h.s.start(config(root)));
        int st = 0;
        auto c = upgrade(h, kKey, &st);
        CHECK(st == 101);
        sendAll(h, *c, maskedFrame(1, std::string(70000, 'a')));
        CHECK(pumpUntil(h, [&] { c->poll(); return c->eof; }));
        uint8_t op = 0;
        std::string p;
        CHECK(popFrame(c->rx, op, p));
        CHECK(op == 8 && p.size() == 2 && (((uint8_t)p[0] << 8) | (uint8_t)p[1]) == 1009);
        CHECK(h.s.phones() == 0 && h.in.empty());
    }
    { // bad_frames: reserved opcodes and oversized control frames close the phone
        H h;
        CHECK(h.s.start(config(root)));
        for (const std::string& f : {maskedFrame(3, "x"), maskedFrame(0xB, "x"), maskedFrame(9, std::string(126, 'p'))})
        {
            int st = 0;
            auto c = upgrade(h, kKey, &st);
            CHECK(st == 101 && h.s.phones() == 1);
            sendAll(h, *c, f);
            CHECK(pumpUntil(h, [&] { c->poll(); return c->eof; }));
            uint8_t op = 0;
            std::string p;
            CHECK(popFrame(c->rx, op, p) && op == 8);
            CHECK(h.s.phones() == 0);
        }
    }
    { // slow_client
        H h;
        CHECK(h.s.start(config(root)));
        Client c1(h.s.port());
        h.pump(); // accepted: holds the HTTP slot
        Client c2(h.s.port());
        sendAll(h, c2, "GET / HTTP/1.1\r\nHost: sw\r\n\r\n");
        for (int i = 0; i < 20; i++) h.pump();
        c2.poll();
        CHECK(c2.rx.empty() && !c2.eof);
        g_now += 5001;
        CHECK(pumpUntil(h, [&] { c2.poll(); return c2.eof; }));
        CHECK(status(c2.rx) == 200);
        c1.poll();
        CHECK(c1.eof && c1.rx.empty());
    }
    { // stop_closes_all
        H h;
        CHECK(h.s.start(config(root)));
        uint16_t port = h.s.port();
        int st = 0;
        auto a = upgrade(h, kKey, &st);
        CHECK(st == 101);
        auto b = upgrade(h, kKey, &st);
        CHECK(st == 101);
        h.s.stop();
        CHECK(!h.s.listening() && h.s.phones() == 0);
        h.s.stop(); // idempotent
        auto end = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        while ((!a->eof || !b->eof) && std::chrono::steady_clock::now() < end)
        {
            a->poll();
            b->poll();
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        CHECK(a->eof && a->err == 0 && a->rx.empty());
        CHECK(b->eof && b->err == 0 && b->rx.empty());
        ServerConfig cfg = config(root);
        cfg.port = port;
        CHECK(h.s.start(cfg));
        CHECK(h.s.listening() && h.s.port() == port);
        CHECK(status(get(h, "/")) == 200);
    }

    { // dead_listener: an accept() error other than "try again" stops the server; start() works again
        H h;
        CHECK(h.s.start(config(root)));
        const uint16_t port = h.s.port();
        // Find the listener's fd (the server exposes none): the listening socket bound to `port`.
        int lfd = -1;
        for (int fd = 3; fd < 1024 && lfd < 0; fd++)
        {
            int acc = 0;
            socklen_t al = sizeof acc;
            sockaddr_in a{};
            socklen_t sl = sizeof a;
            if (::getsockopt(fd, SOL_SOCKET, SO_ACCEPTCONN, &acc, &al) == 0 && acc &&
                ::getsockname(fd, (sockaddr*)&a, &sl) == 0 && ntohs(a.sin_port) == port)
                lfd = fd;
        }
        CHECK(lfd >= 0);
        CHECK(::shutdown(lfd, SHUT_RDWR) == 0); // accept() now fails with EINVAL, not EAGAIN
        h.pump();
        CHECK(!h.s.listening() && h.s.openSockets() == 0);
        h.pump(); // a stopped server's pump is a no-op
        CHECK(h.s.start(config(root)));
        CHECK(h.s.listening());
        CHECK(status(get(h, "/")) == 200);
    }
    { // chained_gets: a queued HTTP request is accepted and served in the same pump that reaps
      // the previous one. Two clients send a GET before any pump; each closes on EOF.
      // Pump 1 serves A; pump 2 sees A's close, reaps it and serves B. Bound: 2 pumps
      // (it was 3 when the next accept waited for the following pump).
        H h;
        CHECK(h.s.start(config(root)));
        Client a(h.s.port()), b(h.s.port());
        const std::string req = "GET / HTTP/1.1\r\nHost: sw\r\n\r\n";
        sendAll(h, a, req); // (pumps only if the send would block, which it does not here)
        sendAll(h, b, req);
        std::this_thread::sleep_for(std::chrono::milliseconds(20)); // both handshakes done, data in
        int pumps = 0;
        while ((!a.eof || !b.eof) && pumps < 10)
        {
            h.pump();
            pumps++;
            std::this_thread::sleep_for(std::chrono::milliseconds(20)); // let FINs cross loopback
            for (Client* c : {&a, &b})
            {
                c->poll();
                if (c->eof) c->closeNow();
            }
        }
        CHECK(a.eof && b.eof);
        CHECK(status(a.rx) == 200 && status(b.rx) == 200);
        std::fprintf(stderr, "chained_gets: %d pumps\n", pumps);
        CHECK(pumps <= 2);
    }

    { // closing_phones_hold_places: a closing phone keeps its place until its socket closes
        H h;
        CHECK(h.s.start(config(root)));
        int st = 0;
        auto a = upgrade(h, kKey, &st);
        CHECK(st == 101);
        auto b = upgrade(h, kKey, &st);
        CHECK(st == 101);
        for (Client* c : {a.get(), b.get()})
        {
            sendAll(h, *c, maskedFrame(8, std::string("\x03\xe8", 2)));
            CHECK(pumpUntil(h, [&] { c->poll(); return c->eof; })); // close echoed + our FIN
        }
        CHECK(h.s.phones() == 0 && h.s.openSockets() == 3); // grace not over: both sockets open
        auto c = upgrade(h, kKey, &st);
        CHECK(st == 503);
        c.reset();
        g_now += 2001; // grace over
        CHECK(pumpUntil(h, [&] { return h.s.openSockets() == 1; }));
        auto d = upgrade(h, kKey, &st);
        CHECK(st == 101 && h.s.phones() == 1);
    }
    { // keepalive: quiet phones are pinged at 25 s and dropped at 60 s; a pong keeps one alive
        H h;
        CHECK(h.s.start(config(root)));
        int st = 0;
        auto mute = upgrade(h, kKey, &st);
        CHECK(st == 101);
        auto live = upgrade(h, kKey, &st);
        CHECK(st == 101);
        const uint64_t t0 = g_now;
        g_now = t0 + 24999;
        h.pump();
        mute->poll();
        CHECK(mute->rx.empty());
        g_now = t0 + 25001;
        uint8_t op = 0;
        std::string p, q;
        CHECK(pumpUntil(h, [&] { live->poll(); return popFrame(live->rx, op, p); }));
        CHECK(op == 9);
        CHECK(pumpUntil(h, [&] { mute->poll(); return popFrame(mute->rx, op, q); }));
        CHECK(op == 9);
        sendAll(h, *live, maskedFrame(10, p));
        for (int i = 0; i < 20; i++) h.pump();
        g_now = t0 + 60001;
        h.pump();
        CHECK(h.s.phones() == 1);
        CHECK(pumpUntil(h, [&] { mute->poll(); return mute->eof; }));
        live->poll();
        CHECK(!live->eof);
        sendAll(h, *live, maskedFrame(1, "still here"));
        CHECK(pumpUntil(h, [&] { return !h.in.empty(); }));
        CHECK(h.in.back() == "still here");
    }
    { // byte_heap: every server buffer goes through the pluggable heap and is returned on stop()
        setByteHeap(&countAlloc, &countFree);
        {
            H h;
            CHECK(h.s.start(config(root)));
            CHECK(status(get(h, "/")) == 200);
            int st = 0;
            auto c = upgrade(h, kKey, &st);
            CHECK(st == 101);
            int id = h.joined.at(0);
            sendAll(h, *c, maskedFrame(1, std::string(5000, 't')));
            CHECK(pumpUntil(h, [&] { return !h.in.empty(); }));
            h.s.sendTextTo(id, std::string(3000, 'x'));
            std::vector<uint8_t> bin(40000, 7);
            h.s.sendBinary(bin.data(), bin.size());
            uint8_t op = 0;
            std::string p;
            int got = 0;
            CHECK(pumpUntil(h, [&] {
                c->poll();
                while (popFrame(c->rx, op, p)) got++;
                return got == 2;
            }));
            CHECK(g_allocs > 0 && g_outstanding > 0);
            h.s.stop();
            CHECK(g_outstanding == 0);
        }
        CHECK(g_outstanding == 0);
        setByteHeap(&std::malloc, &std::free);
    }

    removeDir(base);
    removeDir(emptyBase);
    std::puts("LAN server tests passed.");
    return 0;
}
