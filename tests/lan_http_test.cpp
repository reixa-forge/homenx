#include "lan_http.hpp"

#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>

using namespace switchu::daemon::lan;

static std::string hex(const std::array<uint8_t, 20>& d)
{
    static const char* k = "0123456789abcdef";
    std::string s;
    for (uint8_t b : d) { s += k[b >> 4]; s += k[b & 15]; }
    return s;
}

static std::string maskedFrame(uint8_t opcode, const std::string& payload, bool mask = true)
{
    std::string f;
    f += (char)(0x80 | opcode);
    size_t n = payload.size();
    uint8_t m = mask ? 0x80 : 0;
    if (n < 126) f += (char)(m | n);
    else if (n < 65536) { f += (char)(m | 126); f += (char)(n >> 8); f += (char)(n & 0xff); }
    else { f += (char)(m | 127); for (int i = 7; i >= 0; i--) f += (char)((uint64_t)n >> (8 * i)); }
    const uint8_t key[4] = {1, 2, 3, 4};
    if (mask) f.append((const char*)key, 4);
    for (size_t i = 0; i < n; i++) f += (char)(mask ? (payload[i] ^ key[i & 3]) : payload[i]);
    return f;
}

int main()
{
    { // sha1_vectors
        assert(hex(sha1("abc")) == "a9993e364706816aba3e25717850c26c9cd0d89d");
        assert(hex(sha1("")) == "da39a3ee5e6b4b0d3255bfef95601890afd80709");
        assert(hex(sha1(std::string(1000000, 'a'))) == "34aa973cd4c4daa4f61eeb2bdbad27316534016f");
    }
    { // ws_accept
        assert(wsAccept("dGhlIHNhbXBsZSBub25jZQ==") == "s3pPLMBiTxaQ9kYGzzhZRbK+xOo=");
    }
    { // parse_request
        std::string req = "GET /ws?key=abc123&x=1 HTTP/1.1\r\nHost: sw\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n\r\n";
        Request r; size_t used = 0;
        assert(parseRequest(req, r, used) == Parse::Ok);
        assert(used == req.size());
        assert(r.method == "GET" && r.path == "/ws");
        assert(queryParam(r.query, "key") == "abc123");
        assert(queryParam(r.query, "x") == "1");
        assert(queryParam(r.query, "nope").empty());
        assert(r.headers["upgrade"] == "websocket");
        Request r2; size_t u2 = 0;
        assert(parseRequest(req.substr(0, req.size() - 2), r2, u2) == Parse::Incomplete);
        assert(parseRequest(std::string(5000, 'a'), r2, u2) == Parse::TooLarge);
        assert(parseRequest("garbage\r\n\r\n", r2, u2) == Parse::Bad);
    }
    { // paths
        assert(safeRelativePath("/").value() == "index.html");
        assert(safeRelativePath("/jsQR.js").value() == "jsQR.js");
        for (const char* p : {"/%2e%2e/x", "/..%2fx", "/a/../b", "/.hidden", "//etc/passwd", "/a\\b", "", "x"})
            assert(!safeRelativePath(p).has_value());
        assert(!safeRelativePath(std::string_view("/a\0b", 4)).has_value());
    }
    { // mime
        assert(std::strncmp(mimeFor("index.html"), "text/html", 9) == 0);
        assert(std::strcmp(mimeFor("x.woff2"), "font/woff2") == 0);
        assert(mimeFor("x.exe") == nullptr);
        assert(mimeFor("a.js") && mimeFor("a.json") && mimeFor("a.webmanifest") && mimeFor("a.png"));
        assert(mimeFor("a.jpg") && mimeFor("a.jpeg") && mimeFor("a.svg") && mimeFor("a.txt"));
    }
    { // frames
        std::string msg = "{\"cmd\":\"games\"}";
        std::string f = maskedFrame(1, msg);
        Frame fr; size_t used = 0;
        assert(decodeFrame(f, fr, used) == FrameParse::Ok);
        assert(fr.opcode == 1 && fr.payload == msg && used == f.size());
        assert(decodeFrame(f.substr(0, f.size() - 1), fr, used) == FrameParse::Incomplete);
        assert(decodeFrame(maskedFrame(1, msg, false), fr, used) == FrameParse::Bad);
        assert(decodeFrame(maskedFrame(2, std::string(65537, 'x')), fr, used) == FrameParse::TooLarge);
        std::string big(70000, 'z');
        std::string e = encodeFrame(2, big.data(), big.size());
        assert((uint8_t)e[0] == 0x82 && (uint8_t)e[1] == 0x7F);
        uint64_t len = 0;
        for (int i = 0; i < 8; i++) len = (len << 8) | (uint8_t)e[2 + i];
        assert(len == 70000 && e.size() == 10 + 70000);
        assert(encodeFrame(1, "hi", 2) == std::string("\x81\x02hi"));
        std::string mid = encodeFrame(1, big.data(), 300);
        assert((uint8_t)mid[1] == 126 && e.size() > 0 && mid.size() == 4 + 300);
        std::string fin0 = maskedFrame(1, "a"); fin0[0] = 0x01;
        assert(decodeFrame(fin0, fr, used) == FrameParse::Bad);
        std::string cont = maskedFrame(0, "a");
        assert(decodeFrame(cont, fr, used) == FrameParse::Bad);
    }
    { // keys_tids
        assert(keysEqual("ab", "ab"));
        assert(!keysEqual("ab", "ac"));
        assert(!keysEqual("ab", "abc"));
        uint64_t t = 0;
        assert(parseTid("0100000000010000", t) && t == 0x0100000000010000ULL);
        assert(!parseTid("0100", t));
        assert(!parseTid("zz00000000010000", t));
    }
    { // http_response
        std::string r = httpResponse(200, "OK", "text/plain", "hi");
        assert(r.find("HTTP/1.1 200 OK\r\n") == 0);
        assert(r.find("Content-Length: 2\r\n") != std::string::npos);
        assert(r.find("Connection: close\r\n") != std::string::npos);
        assert(r.find("Cache-Control: no-cache\r\n") != std::string::npos);
        assert(r.size() >= 2 && r.substr(r.size() - 4) == "\r\nhi");
        assert(std::string(kMissingPage).find("Companion page not installed \xe2\x80\x94 update HomeNX") != std::string::npos);
        assert(std::string(kMissingPage).find("http") == std::string::npos);
    }
    { // utf8: a name cut mid-character (or any stray byte) must never reach a browser as-is
        assert(validUtf8("plain"));
        assert(validUtf8("Pok\xc3\xa9mon \xe3\x83\x9d\xf0\x9f\x8e\xae"));
        assert(!validUtf8("Caf\xc3"));                 // cut after a lead byte
        assert(!validUtf8("\xe3\x83"));                // cut inside a 3-byte character
        assert(!validUtf8("a\x80" "b"));                   // stray continuation byte
        assert(!validUtf8("\xc0\xaf"));                // overlong
        assert(!validUtf8("\xed\xa0\x80"));            // UTF-16 surrogate
        assert(!validUtf8("\xf4\x90\x80\x80"));        // past U+10FFFF
        assert(!validUtf8("\xff"));
        const std::string rep = "\xef\xbf\xbd"; // U+FFFD
        assert(toValidUtf8("Caf\xc3") == "Caf" + rep);
        assert(toValidUtf8("a\x80" "b") == "a" + rep + "b");
        assert(toValidUtf8("\xe3\x83\x9d ok") == "\xe3\x83\x9d ok");
        assert(toValidUtf8("\xe3\x83x") == rep + "x");
        assert(validUtf8(toValidUtf8("\xff\xfe\xc3\x28\xf0\x9f\x8e")));
    }
    std::puts("LAN http tests passed.");
    return 0;
}
