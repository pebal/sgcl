//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/net/http/detail/websocket.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/compress/detail/deflate.h>
#include <sgcl/compress/detail/inflate.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/sha1.h>
#include <sgcl/encoding/base64.h>
#include <sgcl/net/http/headers.h>
#include <sgcl/net/http/websocket.h>
#include <src/net/http/detail/websocket.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace sgcl::inline v1::net::http::detail {
    WsParse parse_ws_frame(const uint8_t* p, size_t n, bool expect_mask, bool deflate, WsFrame& f, const char*& why) noexcept {
        if (n < 2) {
            return WsParse::more;
        }
        const uint8_t b0 = p[0], b1 = p[1];
        f.fin = (b0 & 0x80) != 0;
        f.rsv1 = (b0 & 0x40) != 0;
        f.opcode = WsOpcode(b0 & 0x0F);
        f.masked = (b1 & 0x80) != 0;
        if ((b0 & 0x30) || (f.rsv1 && !deflate)) {
            why = "a reserved bit set";
            return WsParse::invalid;
        }
        switch (f.opcode) {
            case WsOpcode::continuation:
            case WsOpcode::text:
            case WsOpcode::binary:
            case WsOpcode::close:
            case WsOpcode::ping:
            case WsOpcode::pong:
                break;
            default:
                why = "a reserved opcode";
                return WsParse::invalid;
        }
        if (f.masked != expect_mask) {
            why = expect_mask ? "a client's frame unmasked" : "a server's frame masked";
            return WsParse::invalid;
        }
        uint64_t len = b1 & 0x7F;
        size_t h = 2;
        if (len == 126) {
            if (n < 4) {
                return WsParse::more;
            }
            len = (uint64_t(p[2]) << 8) | p[3];
            h = 4;
        } else if (len == 127) {
            if (n < 10) {
                return WsParse::more;
            }
            len = 0;
            for (int i = 0; i < 8; ++i) {
                len = (len << 8) | p[2 + i];
            }
            if (len >> 63) {
                why = "a length with its top bit set";
                return WsParse::invalid;
            }
            h = 10;
        }
        if (f.control()) {
            if (!f.fin) {
                why = "a control frame fragmented";
                return WsParse::invalid;
            }
            if (len > 125) {
                why = "a control frame longer than 125 bytes";
                return WsParse::invalid;
            }
            if (f.rsv1) {
                why = "a control frame compressed";
                return WsParse::invalid;
            }
        }
        if (f.masked) {
            if (n < h + 4) {
                return WsParse::more;
            }
            f.mask = uint32_t(p[h]) | (uint32_t(p[h + 1]) << 8) | (uint32_t(p[h + 2]) << 16) | (uint32_t(p[h + 3]) << 24);
            h += 4;
        } else {
            f.mask = 0;
        }
        f.length = len;
        f.header = h;
        return WsParse::frame;
    }

    void ws_mask(uint8_t* p, size_t n, uint32_t mask, uint64_t offset) noexcept {
        const unsigned r = unsigned(offset & 3) * 8;
        uint32_t m = r ? (mask >> r) | (mask << (32 - r)) : mask;
        // a counted loop of words: the compiler makes it vector loads and
        // stores (NEON / SSE2); the loop to an 8-byte boundary first and
        // `i + 8 <= n` kept it eight bytes a step (measured 20 -> 80 GB/s
        // at 1 KB to 64 KB)
        const uint64_t m64 = uint64_t(m) | (uint64_t(m) << 32);
        const size_t words = n / 8;
        for (size_t j = 0; j < words; ++j) {
            uint64_t w;
            std::memcpy(&w, p + 8 * j, 8);
            w ^= m64;
            std::memcpy(p + 8 * j, &w, 8);
        }
        for (size_t i = 8 * words; i < n; ++i) {   // i a multiple of four: the key from m's first byte
            p[i] ^= uint8_t(m);
            m = (m >> 8) | (m << 24);
        }
    }

    void ws_mask_copy(uint8_t* __restrict out, const uint8_t* __restrict in, size_t n, uint32_t mask) noexcept {
        // out and in apart (restrict) and a counted loop: the compiler makes
        // it vector loads and stores (NEON / SSE2, unrolled); with the two
        // possibly overlapping it stayed eight bytes a step
        const uint64_t m64 = uint64_t(mask) | (uint64_t(mask) << 32);
        const size_t words = n / 8;
        for (size_t j = 0; j < words; ++j) {
            uint64_t w;
            std::memcpy(&w, in + 8 * j, 8);
            w ^= m64;
            std::memcpy(out + 8 * j, &w, 8);
        }
        size_t i = 8 * words;
        uint32_t m = mask;   // i is a multiple of four: the key from its first byte
        for (; i < n; ++i) {
            out[i] = uint8_t(in[i] ^ uint8_t(m));
            m = (m >> 8) | (m << 24);
        }
    }

    bool parse_ws_close(const uint8_t* p, size_t n, uint16_t& code, std::string& reason) noexcept {
        reason.clear();
        if (n == 0) {
            code = 1005;
            return true;
        }
        if (n == 1) {
            return false;
        }
        code = uint16_t((p[0] << 8) | p[1]);
        if (!sendable_close_code(code) || !valid_utf8(p + 2, n - 2)) {
            return false;
        }
        reason.assign(reinterpret_cast<const char*>(p + 2), n - 2);
        return true;
    }

    string ws_accept(std::string_view key) noexcept {
        crypto::sha1 h;
        h.update(span<const byte>(reinterpret_cast<const byte*>(key.data()), key.size()));
        static constexpr char guid[] = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
        h.update(span<const byte>(reinterpret_cast<const byte*>(guid), sizeof(guid) - 1));
        auto d = h.value();
        return encoding::base64::standard.encode(span<const byte>(d.data(), d.size()));
    }

    std::vector<std::string> ws_tokens(const headers& h, std::string_view name) noexcept {
        std::vector<std::string> out;
        for (auto& f : HeadersAccess::fields(h)) {
            if (!iequal(f.first.as_string_view(), name)) {
                continue;
            }
            std::string_view v = f.second.as_string_view();
            while (!v.empty()) {
                auto comma = v.find(',');
                auto item = trim_ows(v.substr(0, comma));
                if (!item.empty()) {
                    out.emplace_back(item);
                }
                if (comma == std::string_view::npos) {
                    break;
                }
                v.remove_prefix(comma + 1);
            }
        }
        return out;
    }

    bool parse_ws_deflate(std::string_view ext, WsDeflateParams& p) noexcept {
        p = WsDeflateParams();
        auto semi = ext.find(';');
        if (!iequal(trim_ows(ext.substr(0, semi)), "permessage-deflate")) {
            return false;
        }
        bool seen[4] = {};
        while (semi != std::string_view::npos) {
            ext.remove_prefix(semi + 1);
            semi = ext.find(';');
            std::string_view param = trim_ows(ext.substr(0, semi));
            auto eq = param.find('=');
            std::string_view key = trim_ows(param.substr(0, eq));
            std::string_view value = eq == std::string_view::npos ? std::string_view() : trim_ows(param.substr(eq + 1));
            if (value.size() >= 2 && value.front() == '"' && value.back() == '"') {
                value = value.substr(1, value.size() - 2);
            }
            auto bits = [&](int& out) {
                if (value.empty()) {
                    out = 0;
                    return true;
                }
                if (value.size() > 2 || value[0] < '0' || value[0] > '9' || (value.size() == 2 && (value[1] < '0' || value[1] > '9')) || value[0] == '0') {
                    return false;
                }
                int v = value.size() == 2 ? (value[0] - '0') * 10 + (value[1] - '0') : value[0] - '0';
                if (v < 8 || v > 15) {
                    return false;
                }
                out = v;
                return true;
            };
            int index;
            if (iequal(key, "server_no_context_takeover") && value.empty() && eq == std::string_view::npos) {
                index = 0;
                p.server_no_context_takeover = true;
            } else if (iequal(key, "client_no_context_takeover") && value.empty() && eq == std::string_view::npos) {
                index = 1;
                p.client_no_context_takeover = true;
            } else if (iequal(key, "server_max_window_bits")) {
                index = 2;
                if (!bits(p.server_max_window_bits) || p.server_max_window_bits == 0) {
                    return false;   // a value it must have
                }
                p.server_max_window_bits_given = true;
            } else if (iequal(key, "client_max_window_bits")) {
                index = 3;
                if (!bits(p.client_max_window_bits)) {
                    return false;
                }
                p.client_max_window_bits_given = true;
            } else {
                return false;
            }
            if (seen[index]) {
                return false;
            }
            seen[index] = true;
        }
        return true;
    }

    optional<WsDeflateParams> choose_ws_deflate(const std::vector<std::string>& offers) noexcept {
        for (const auto& o : offers) {
            WsDeflateParams p;
            if (!parse_ws_deflate(o, p)) {
                continue;
            }
            if (p.server_max_window_bits_given && p.server_max_window_bits < 15) {
                continue;
            }
            return p;
        }
        return nullopt;
    }

    std::string ws_deflate_answer(const WsDeflateParams& p) noexcept {
        std::string s = "permessage-deflate";
        if (p.server_no_context_takeover) {
            s += "; server_no_context_takeover";
        }
        if (p.client_no_context_takeover) {
            s += "; client_no_context_takeover";
        }
        return s;
    }

    const char* check_ws_answer(int status, const headers& h, std::string_view key, const std::vector<std::string>& offered_protocols, bool offered_deflate,
                                       WsAnswer& out) noexcept {
        if (status != 101) {
            return "the status is not 101";
        }
        if (!ws_has_token(h, "upgrade", "websocket")) {
            return "no Upgrade: websocket";
        }
        if (!ws_has_token(h, "connection", "upgrade")) {
            return "no Connection: upgrade";
        }
        auto accept = HeadersAccess::find(h, "sec-websocket-accept");
        if (!accept || trim_ows(*accept) != ws_accept(key).as_string_view()) {
            return "a Sec-WebSocket-Accept not of the key";
        }
        auto protocols = ws_tokens(h, "sec-websocket-protocol");
        if (protocols.size() > 1) {
            return "more than one subprotocol";
        }
        if (protocols.size() == 1) {
            bool found = false;
            for (auto& o : offered_protocols) {
                found |= o == protocols[0];
            }
            if (!found) {
                return "a subprotocol not offered";
            }
            out.subprotocol = string(std::string_view(protocols[0]));
        }
        auto extensions = ws_tokens(h, "sec-websocket-extensions");
        for (auto& e : extensions) {
            WsDeflateParams p;
            if (!offered_deflate || out.deflate || !parse_ws_deflate(e, p)) {
                return "an extension not offered";
            }
            if (p.client_max_window_bits_given && p.client_max_window_bits != 15) {
                return "client_max_window_bits below 15";   // the client's compressor uses 32 KB
            }
            out.deflate = p;
        }
        return nullptr;
    }

    int check_ws_request(std::string_view method, int minor, const headers& h, const char*& why) noexcept {
        if (method != "GET") {
            why = "not a GET";
            return 405;
        }
        if (minor != 1) {
            why = "not HTTP/1.1";
            return 400;
        }
        if (!ws_has_token(h, "upgrade", "websocket")) {
            why = "no Upgrade: websocket";
            return 400;
        }
        if (!ws_has_token(h, "connection", "upgrade")) {
            why = "no Connection: upgrade";
            return 400;
        }
        auto version = HeadersAccess::find(h, "sec-websocket-version");
        if (!version || trim_ows(*version) != "13") {
            why = "not version 13";
            return 426;
        }
        auto key = HeadersAccess::find(h, "sec-websocket-key");
        if (!key) {
            why = "no Sec-WebSocket-Key";
            return 400;
        }
        auto k = trim_ows(*key);
        auto decoded = encoding::base64::standard.decode(string(k));
        if (!decoded || decoded->size() != 16) {
            why = "a Sec-WebSocket-Key not of 16 bytes";
            return 400;
        }
        return 0;
    }

    bool ws_origin_allowed(const headers& h, const std::vector<std::string>& allowed) noexcept {
        auto origin = HeadersAccess::find(h, "origin");
        if (!origin) {
            return true;
        }
        std::string_view o = trim_ows(*origin);
        auto scheme = o.find("://");
        std::string_view host = scheme == std::string_view::npos ? o : o.substr(scheme + 3);
        auto slash = host.find('/');
        if (slash != std::string_view::npos) {
            host = host.substr(0, slash);
        }
        auto own = HeadersAccess::find(h, "host");
        if (own && iequal(trim_ows(*own), host)) {
            return true;
        }
        for (auto& a : allowed) {
            if (a == "*" || iequal(a, host) || iequal(a, o)) {
                return true;
            }
        }
        return false;
    }

    namespace {
        // A pool of states, at most one a hardware thread (taken and given
        // back around one call that never waits)
        template<class T>
        struct WsPool {
            std::mutex lock;
            std::vector<std::unique_ptr<T>> free;

            std::unique_ptr<T> take() {
                {
                    std::lock_guard g(lock);
                    if (!free.empty()) {
                        auto t = std::move(free.back());
                        free.pop_back();
                        return t;
                    }
                }
                return nullptr;
            }

            void give(std::unique_ptr<T> t) noexcept {
                static const size_t most = std::max<size_t>(1, std::thread::hardware_concurrency());
                std::lock_guard g(lock);
                if (free.size() < most) {
                    if (free.capacity() < most) {
                        free.reserve(most);   // once: the pool's room for every thread
                    }
                    free.push_back(std::move(t));
                }
            }
        };

        WsPool<compress::detail::Deflater>& ws_deflaters() {
            static WsPool<compress::detail::Deflater> pool;
            return pool;
        }

        WsPool<WsInflater>& ws_inflaters() {
            static WsPool<WsInflater> pool;
            return pool;
        }
    }

    std::unique_ptr<compress::detail::Deflater> ws_take_deflater() {
        if (auto d = ws_deflaters().take()) {
            return d;
        }
        return std::make_unique<compress::detail::Deflater>(1);
    }

    void ws_give_deflater(std::unique_ptr<compress::detail::Deflater> d) noexcept {
        d->reset();
        ws_deflaters().give(std::move(d));
    }

    std::unique_ptr<WsInflater> ws_take_inflater() {
        if (auto i = ws_inflaters().take()) {
            return i;
        }
        return std::make_unique<WsInflater>();
    }

    void ws_give_inflater(std::unique_ptr<WsInflater> i) noexcept {
        i->reset();
        ws_inflaters().give(std::move(i));
    }

    void WsDeflate::compress(const uint8_t* data, size_t n, std::vector<uint8_t>& out) noexcept {
        out.clear();
        std::unique_ptr<compress::detail::Deflater> borrowed;
        compress::detail::Deflater* d;
        if (_reset_out) {
            borrowed = ws_take_deflater();
            d = borrowed.get();
        } else {
            if (!_deflater) {
                _deflater = std::make_unique<compress::detail::Deflater>(1);
            }
            d = _deflater.get();
        }
        d->write(data, n, out);
        d->flush(out);
        out.resize(out.size() - 4);   // the flush's empty stored block, 00 00 FF FF
        if (borrowed) {
            ws_give_deflater(std::move(borrowed));   // reset there: the next message starts afresh
        }
    }

    bool WsDeflate::decompress(const uint8_t* in, size_t n, vector<byte>& out, size_t limit, bool& too_large) noexcept {
        too_large = false;
        static constexpr uint8_t tail[4] = {0, 0, 0xFF, 0xFF};
        std::unique_ptr<WsInflater> borrowed;
        WsInflater* z;
        if (_reset_in) {
            borrowed = ws_take_inflater();
            z = borrowed.get();
        } else {
            if (!_inflater) {
                _inflater = std::make_unique<WsInflater>();
            }
            z = _inflater.get();
        }
        bool ok = _feed(*z, in, n, out, limit, too_large) && (z->ended || _feed(*z, tail, 4, out, limit, too_large));
        if (borrowed) {
            ws_give_inflater(std::move(borrowed));   // reset there, whatever the message came to
        } else if (ok && z->ended) {
            // a last block (BFINAL) ended the stream, as RFC 7692 §7.2.3.4
            // allows: the next message starts another, over the same window
            z->state.reset();
            z->ended = false;
        }
        return ok;
    }

    bool WsDeflate::_feed(WsInflater& z, const uint8_t* in, size_t n, vector<byte>& out, size_t limit, bool& too_large) noexcept {
        using namespace compress::detail;
        const uint8_t* end = in + n;
        const size_t window_bytes = 2 * WindowSize;
        for (;;) {
            if (z.pos + MaxMatch + 8 > window_bytes) {
                size_t keep = std::min<size_t>(z.pos, WindowSize);
                sgcl::detail::move_bytes(z.window.data(), z.window.data() + z.pos - keep, keep);
                z.pos = keep;
            }
            size_t before = z.pos;
            auto st = inflate(z.state, in, end, z.window.data(), z.pos, window_bytes);
            size_t made = z.pos - before;
            if (made) {
                if (out.size() + made > limit) {
                    too_large = true;
                    return false;
                }
                size_t at = out.size();
                out.resize(at + made);
                sgcl::detail::copy_bytes(out.data() + at, z.window.data() + before, made);
            }
            if (st == InflateStatus::failed) {
                return false;
            }
            if (st == InflateStatus::done) {
                z.ended = true;
                return true;
            }
            if (st == InflateStatus::need_input && in == end) {
                return true;
            }
        }
    }
}
