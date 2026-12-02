// Minimal HTTP/1.1 + WebSocket building blocks for the LAN companion server.
// Header-only, std only (no libnx) so it builds and is tested on the host.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <map>
#include <optional>
#include <string>
#include <string_view>

namespace switchu::daemon::lan
{

struct Request
{
    std::string method, path, query;
    std::map<std::string, std::string> headers; // names lowercased
};

enum class Parse { Incomplete, Ok, Bad, TooLarge };

inline constexpr size_t kMaxRequestHead = 4096;

inline Parse parseRequest(std::string_view buf, Request& out, size_t& consumed)
{
    size_t end = buf.find("\r\n\r\n");
    if (end == std::string_view::npos)
        return buf.size() >= kMaxRequestHead ? Parse::TooLarge : Parse::Incomplete;
    if (end + 4 > kMaxRequestHead) return Parse::TooLarge;

    std::string_view head = buf.substr(0, end);
    size_t eol = head.find("\r\n");
    std::string_view line = head.substr(0, eol);
    size_t sp1 = line.find(' ');
    if (sp1 == std::string_view::npos || sp1 == 0) return Parse::Bad;
    size_t sp2 = line.find(' ', sp1 + 1);
    if (sp2 == std::string_view::npos || sp2 == sp1 + 1) return Parse::Bad;
    std::string_view version = line.substr(sp2 + 1);
    if (version != "HTTP/1.1" && version != "HTTP/1.0") return Parse::Bad;
    std::string_view target = line.substr(sp1 + 1, sp2 - sp1 - 1);
    if (target.empty() || target[0] != '/') return Parse::Bad;

    Request r;
    r.method.assign(line.substr(0, sp1));
    size_t q = target.find('?');
    r.path.assign(target.substr(0, q));
    if (q != std::string_view::npos) r.query.assign(target.substr(q + 1));

    while (eol != std::string_view::npos)
    {
        size_t start = eol + 2;
        eol = head.find("\r\n", start);
        std::string_view h = head.substr(start, eol == std::string_view::npos ? std::string_view::npos : eol - start);
        size_t colon = h.find(':');
        if (colon == std::string_view::npos || colon == 0) return Parse::Bad;
        std::string name(h.substr(0, colon));
        for (char& c : name)
            if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
        std::string_view v = h.substr(colon + 1);
        while (!v.empty() && (v.front() == ' ' || v.front() == '\t')) v.remove_prefix(1);
        while (!v.empty() && (v.back() == ' ' || v.back() == '\t')) v.remove_suffix(1);
        r.headers[name].assign(v);
    }
    out = std::move(r);
    consumed = end + 4;
    return Parse::Ok;
}

// Value of `name` in "a=b&c=d"; "" if absent. No percent-decoding.
inline std::string queryParam(std::string_view query, std::string_view name)
{
    while (!query.empty())
    {
        size_t amp = query.find('&');
        std::string_view pair = query.substr(0, amp);
        size_t eq = pair.find('=');
        if (pair.substr(0, eq) == name)
            return eq == std::string_view::npos ? std::string() : std::string(pair.substr(eq + 1));
        if (amp == std::string_view::npos) break;
        query.remove_prefix(amp + 1);
    }
    return {};
}

inline std::optional<std::string> safeRelativePath(std::string_view urlPath)
{
    if (urlPath.empty() || urlPath[0] != '/') return std::nullopt;
    if (urlPath == "/") return std::string("index.html");
    for (char c : urlPath)
        if (c == '%' || c == '\\' || (unsigned char)c < 0x20) return std::nullopt; // includes NUL
    std::string_view rest = urlPath.substr(1);
    while (true)
    {
        size_t slash = rest.find('/');
        std::string_view seg = rest.substr(0, slash);
        if (seg.empty() || seg[0] == '.') return std::nullopt;
        if (slash == std::string_view::npos) break;
        rest.remove_prefix(slash + 1);
    }
    return std::string(urlPath.substr(1));
}

inline const char* mimeFor(std::string_view file)
{
    size_t dot = file.rfind('.');
    if (dot == std::string_view::npos) return nullptr;
    std::string_view ext = file.substr(dot + 1);
    if (ext == "html") return "text/html; charset=utf-8";
    if (ext == "js") return "text/javascript; charset=utf-8";
    if (ext == "json") return "application/json";
    if (ext == "webmanifest") return "application/manifest+json";
    if (ext == "png") return "image/png";
    if (ext == "jpg" || ext == "jpeg") return "image/jpeg";
    if (ext == "woff2") return "font/woff2";
    if (ext == "svg") return "image/svg+xml";
    if (ext == "txt") return "text/plain; charset=utf-8";
    return nullptr;
}

inline std::array<uint8_t, 20> sha1(std::string_view data)
{
    uint32_t h[5] = {0x67452301u, 0xEFCDAB89u, 0x98BADCFEu, 0x10325476u, 0xC3D2E1F0u};
    auto rol = [](uint32_t v, int s) { return (v << s) | (v >> (32 - s)); };
    auto block = [&](const uint8_t* p) {
        uint32_t w[80];
        for (int i = 0; i < 16; i++)
            w[i] = (uint32_t)p[4 * i] << 24 | (uint32_t)p[4 * i + 1] << 16 | (uint32_t)p[4 * i + 2] << 8 | p[4 * i + 3];
        for (int i = 16; i < 80; i++) w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
        uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
        for (int i = 0; i < 80; i++)
        {
            uint32_t f, k;
            if (i < 20) { f = (b & c) | (~b & d); k = 0x5A827999u; }
            else if (i < 40) { f = b ^ c ^ d; k = 0x6ED9EBA1u; }
            else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8F1BBCDCu; }
            else { f = b ^ c ^ d; k = 0xCA62C1D6u; }
            uint32_t t = rol(a, 5) + f + e + k + w[i];
            e = d; d = c; c = rol(b, 30); b = a; a = t;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e;
    };

    const uint8_t* p = reinterpret_cast<const uint8_t*>(data.data());
    size_t n = data.size();
    size_t full = n / 64;
    for (size_t i = 0; i < full; i++) block(p + 64 * i);

    uint8_t tail[128] = {};
    size_t rem = n - full * 64;
    if (rem) std::memcpy(tail, p + full * 64, rem);
    tail[rem] = 0x80;
    size_t tailLen = rem + 1 + 8 <= 64 ? 64 : 128;
    uint64_t bits = (uint64_t)n * 8;
    for (int i = 0; i < 8; i++) tail[tailLen - 1 - i] = (uint8_t)(bits >> (8 * i));
    block(tail);
    if (tailLen == 128) block(tail + 64);

    std::array<uint8_t, 20> out{};
    for (int i = 0; i < 5; i++)
        for (int j = 0; j < 4; j++) out[4 * i + j] = (uint8_t)(h[i] >> (24 - 8 * j));
    return out;
}

inline std::string base64(const uint8_t* data, size_t n)
{
    static const char* t = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string s;
    s.reserve((n + 2) / 3 * 4);
    size_t i = 0;
    for (; i + 2 < n; i += 3)
    {
        uint32_t v = (uint32_t)data[i] << 16 | (uint32_t)data[i + 1] << 8 | data[i + 2];
        s += t[v >> 18]; s += t[(v >> 12) & 63]; s += t[(v >> 6) & 63]; s += t[v & 63];
    }
    if (i + 1 == n)
    {
        uint32_t v = (uint32_t)data[i] << 16;
        s += t[v >> 18]; s += t[(v >> 12) & 63]; s += "==";
    }
    else if (i + 2 == n)
    {
        uint32_t v = (uint32_t)data[i] << 16 | (uint32_t)data[i + 1] << 8;
        s += t[v >> 18]; s += t[(v >> 12) & 63]; s += t[(v >> 6) & 63]; s += '=';
    }
    return s;
}

inline std::string wsAccept(std::string_view clientKey)
{
    std::string in(clientKey);
    in += "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
    auto d = sha1(in);
    return base64(d.data(), d.size());
}

// Constant time over the longer length; false on length mismatch.
inline bool keysEqual(std::string_view a, std::string_view b)
{
    size_t n = a.size() > b.size() ? a.size() : b.size();
    unsigned diff = a.size() != b.size();
    for (size_t i = 0; i < n; i++)
    {
        unsigned x = i < a.size() ? (unsigned char)a[i] : 0;
        unsigned y = i < b.size() ? (unsigned char)b[i] : 0;
        diff |= x ^ y;
    }
    return diff == 0;
}

inline bool parseTid(std::string_view hex16, uint64_t& out)
{
    if (hex16.size() != 16) return false;
    uint64_t v = 0;
    for (char c : hex16)
    {
        unsigned d;
        if (c >= '0' && c <= '9') d = (unsigned)(c - '0');
        else if (c >= 'a' && c <= 'f') d = (unsigned)(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') d = (unsigned)(c - 'A' + 10);
        else return false;
        v = (v << 4) | d;
    }
    out = v;
    return true;
}

// Server-to-client frame: FIN set, unmasked.
inline std::string encodeFrame(uint8_t opcode, const void* data, size_t n)
{
    std::string f;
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

struct Frame
{
    uint8_t opcode = 0;
    std::string payload;
};

enum class FrameParse { Incomplete, Ok, Bad, TooLarge };

// Client-to-server frame: the mask bit is required. Fragmentation is not supported
// (FIN=0 or a continuation opcode is Bad).
inline FrameParse decodeFrame(std::string_view buf, Frame& out, size_t& consumed, size_t maxPayload = 65536)
{
    if (buf.size() < 2) return FrameParse::Incomplete;
    const uint8_t b0 = (uint8_t)buf[0], b1 = (uint8_t)buf[1];
    if (!(b0 & 0x80) || (b0 & 0x70)) return FrameParse::Bad;
    const uint8_t opcode = b0 & 0x0F;
    if (opcode == 0) return FrameParse::Bad;
    if (!(b1 & 0x80)) return FrameParse::Bad;
    uint64_t len = b1 & 0x7F;
    size_t pos = 2;
    if (len == 126)
    {
        if (buf.size() < 4) return FrameParse::Incomplete;
        len = (uint64_t)(uint8_t)buf[2] << 8 | (uint8_t)buf[3];
        pos = 4;
    }
    else if (len == 127)
    {
        if (buf.size() < 10) return FrameParse::Incomplete;
        len = 0;
        for (int i = 0; i < 8; i++) len = (len << 8) | (uint8_t)buf[2 + i];
        pos = 10;
    }
    if (len > maxPayload) return FrameParse::TooLarge;
    if (buf.size() < pos + 4 + len) return FrameParse::Incomplete;
    uint8_t mask[4];
    for (int i = 0; i < 4; i++) mask[i] = (uint8_t)buf[pos + i];
    pos += 4;
    out.opcode = opcode;
    out.payload.resize((size_t)len);
    for (size_t i = 0; i < len; i++) out.payload[i] = (char)((uint8_t)buf[pos + i] ^ mask[i & 3]);
    consumed = pos + (size_t)len;
    return FrameParse::Ok;
}

inline std::string httpResponse(int status, std::string_view reason, std::string_view contentType,
                                std::string_view body, std::string_view extraHeaders = {})
{
    std::string r = "HTTP/1.1 " + std::to_string(status) + " ";
    r += reason;
    r += "\r\nContent-Type: ";
    r += contentType;
    r += "\r\nContent-Length: " + std::to_string(body.size());
    r += "\r\nConnection: close\r\nCache-Control: no-cache\r\n";
    r += extraHeaders;
    r += "\r\n";
    r += body;
    return r;
}

// ---- UTF-8. Browsers drop the whole WebSocket (close 1002) on a text frame that isn't UTF-8,
// and names from the SD (a title or .nro name cut mid-character) can carry broken bytes.

// Length of the valid UTF-8 character at s[i] (1-4), or 0 if it isn't one; then `bad` is how many
// bytes to replace with one U+FFFD (the "maximal subpart" rule browsers use).
inline size_t utf8Char(std::string_view s, size_t i, size_t& bad)
{
    const auto at = [&](size_t k) { return static_cast<unsigned char>(s[k]); };
    const unsigned char c = at(i);
    bad = 1;
    if (c < 0x80) return 1;
    size_t n;
    unsigned char lo = 0x80, hi = 0xBF; // range of the second byte
    if (c >= 0xC2 && c <= 0xDF) n = 2;
    else if (c >= 0xE0 && c <= 0xEF)
    {
        n = 3;
        if (c == 0xE0) lo = 0xA0;      // no overlongs
        else if (c == 0xED) hi = 0x9F; // no UTF-16 surrogates
    }
    else if (c >= 0xF0 && c <= 0xF4)
    {
        n = 4;
        if (c == 0xF0) lo = 0x90;      // no overlongs
        else if (c == 0xF4) hi = 0x8F; // not past U+10FFFF
    }
    else return 0;
    for (size_t k = 1; k < n; k++)
    {
        if (i + k >= s.size()) return 0;
        const unsigned char b = at(i + k);
        if (k == 1 ? (b < lo || b > hi) : (b < 0x80 || b > 0xBF)) return 0;
        bad = k + 1;
    }
    return n;
}

inline bool validUtf8(std::string_view s)
{
    size_t bad = 0;
    for (size_t i = 0; i < s.size();)
    {
        const size_t n = utf8Char(s, i, bad);
        if (!n) return false;
        i += n;
    }
    return true;
}

// `s` with each broken sequence replaced by U+FFFD.
inline std::string toValidUtf8(std::string_view s)
{
    std::string out;
    out.reserve(s.size() + 8);
    size_t bad = 0;
    for (size_t i = 0; i < s.size();)
    {
        const size_t n = utf8Char(s, i, bad);
        if (n)
        {
            out.append(s.data() + i, n);
            i += n;
        }
        else
        {
            out += "\xEF\xBF\xBD";
            i += bad;
        }
    }
    return out;
}


inline constexpr std::string_view kMissingPage =
    "<!doctype html><html><head><meta charset=\"utf-8\"><meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
    "<title>HomeNX</title></head><body style=\"font-family:sans-serif;padding:2em\">"
    "<h1>Companion page not installed \xe2\x80\x94 update HomeNX</h1></body></html>";

} // namespace switchu::daemon::lan
