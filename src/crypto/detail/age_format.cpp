//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/crypto/detail/age_format.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/chacha20_poly1305.h>
#include <sgcl/crypto/constant_time.h>
#include <sgcl/crypto/hkdf.h>
#include <sgcl/crypto/hmac.h>
#include <sgcl/crypto/secure_zero.h>
#include <sgcl/crypto/sha256.h>
#include <src/crypto/detail/age_format.h>
#include <src/crypto/detail/ct_text.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

namespace sgcl::inline v1::crypto::detail::age {
    uint32_t bech32_polymod(const std::vector<uint8_t>& v) noexcept {
        static constexpr uint32_t g[5] = {0x3b6a57b2, 0x26508e6d, 0x1ea119fa, 0x3d4233dd, 0x2a1462b3};
        uint32_t chk = 1;
        for (uint8_t x : v) {
            const uint32_t top = chk >> 25;
            chk = (chk & 0x1ffffff) << 5 ^ x;
            for (int i = 0; i < 5; ++i) {
                chk ^= ((top >> i) & 1) ? g[i] : 0;
            }
        }
        return chk;
    }

    std::vector<uint8_t> bech32_expand(std::string_view hrp) {
        std::vector<uint8_t> v;
        for (char c : hrp) {
            v.push_back(uint8_t(c) >> 5);
        }
        v.push_back(0);
        for (char c : hrp) {
            v.push_back(uint8_t(c) & 31);
        }
        return v;
    }

    namespace {
        // One step of the checksum (BIP 173), over the values one at a time:
        // no vector holds the data's 5-bit groups, which are an identity's
        // secret. Each generator is taken by a mask of its bit of the top,
        // behind a barrier, never by a choice the compiler may make a
        // branch (DESIGN 1484)
        uint32_t polymod_step(uint32_t chk, uint8_t x) noexcept {
            static constexpr uint32_t g[5] = {0x3b6a57b2, 0x26508e6d, 0x1ea119fa, 0x3d4233dd, 0x2a1462b3};
            const uint32_t top = chk >> 25;
            chk = (chk & 0x1ffffff) << 5 ^ x;
            for (int i = 0; i < 5; ++i) {
                chk ^= g[i] & value_barrier(0u - ((top >> i) & 1u));
            }
            return chk;
        }

        uint32_t polymod_hrp(std::string_view hrp) noexcept {
            uint32_t chk = 1;
            for (char c : hrp) {
                chk = polymod_step(chk, uint8_t(uint8_t(c) >> 5));
            }
            chk = polymod_step(chk, 0);
            for (char c : hrp) {
                chk = polymod_step(chk, uint8_t(uint8_t(c) & 31));
            }
            return chk;
        }
    }

    size_t bech32_size(std::string_view hrp, size_t n) noexcept {
        return hrp.size() + 1 + (n * 8 + 4) / 5 + 6;
    }

    void bech32_encode_to(char* out, std::string_view hrp, const unsigned char* data, size_t n, bool upper) noexcept {
        size_t at = 0;
        for (char c : hrp) {
            out[at++] = c;
        }
        out[at++] = '1';
        uint32_t chk = polymod_hrp(hrp);
        uint32_t acc = 0;
        int bits = 0;
        for (size_t i = 0; i < n; ++i) {
            acc = acc << 8 | data[i];
            bits += 8;
            while (bits >= 5) {
                bits -= 5;
                const uint8_t f = uint8_t(acc >> bits & 31);
                chk = polymod_step(chk, f);
                out[at++] = ct_text::bech32_char(f);   // a scan, no table the group indexes (DESIGN 1484)
            }
        }
        if (bits > 0) {
            const uint8_t f = uint8_t(acc << (5 - bits) & 31);
            chk = polymod_step(chk, f);
            out[at++] = ct_text::bech32_char(f);
        }
        for (int i = 0; i < 6; ++i) {
            chk = polymod_step(chk, 0);
        }
        const uint32_t mod = chk ^ 1;
        for (int i = 0; i < 6; ++i) {
            out[at++] = ct_text::bech32_char(mod >> (5 * (5 - i)) & 31);
        }
        if (upper) {
            for (size_t i = 0; i < at; ++i) {
                out[i] = char(out[i] - (unsigned(out[i] - 'a') < 26u) * 32);
            }
        }
        acc = 0;
        secure_zero(&acc, sizeof acc);
    }

    std::string bech32_encode(std::string_view hrp, const unsigned char* data, size_t n, bool upper) {
        std::string out(bech32_size(hrp, n), '\0');
        bech32_encode_to(out.data(), hrp, data, n, upper);
        return out;
    }

    bool bech32_decode(std::string_view text, std::string& hrp, Bytes& out) {
        bool lower = false, upper = false;
        for (char c : text) {
            lower |= unsigned(uint8_t(c) - 'a') < 26u;   // no short circuit on the character (DESIGN 1484)
            upper |= unsigned(uint8_t(c) - 'A') < 26u;
            if ((unsigned char)c < 33 || (unsigned char)c > 126) {
                return false;
            }
        }
        const size_t sep = text.rfind('1');
        if ((lower && upper) || sep == std::string_view::npos || sep == 0 || sep + 7 > text.size()) {
            return false;
        }
        hrp.clear();
        hrp.reserve(sep);
        for (char c : text.substr(0, sep)) {
            hrp += char(c + (unsigned(c - 'A') < 26u) * 32);
        }
        // the checksum first, over the characters where they lie; then the
        // bytes, into out reserved once: no block that held a group of an
        // identity's secret is let go of unzeroed
        // each group's value by a scan of the 32 characters that chooses by
        // masks (std::strchr stopped at the value's place), whether every
        // one is of the alphabet decided after them all (DESIGN 1484)
        const std::string_view groups = text.substr(sep + 1);
        uint32_t chk = polymod_hrp(hrp);
        uint32_t bad = 0;
        for (char c : groups) {
            const char l = char(c + (unsigned(c - 'A') < 26u) * 32);
            chk = polymod_step(chk, uint8_t(ct_text::bech32_value(uint8_t(l), bad)));
        }
        if (bad != 0 || chk != 1) {
            return false;
        }
        const size_t data_groups = groups.size() - 6;
        out.clear();
        out.reserve(data_groups * 5 / 8);
        uint32_t acc = 0;
        int bits = 0;
        for (size_t i = 0; i < data_groups; ++i) {
            const char l = char(groups[i] + (unsigned(groups[i] - 'A') < 26u) * 32);
            acc = acc << 5 | ct_text::bech32_value(uint8_t(l), bad);
            bits += 5;
            if (bits >= 8) {
                bits -= 8;
                out.push_back((unsigned char)(acc >> bits));
            }
        }
        const bool ok = bits < 5 && (acc & ((1u << bits) - 1)) == 0;
        acc = 0;
        secure_zero(&acc, sizeof acc);
        return ok;
    }

    std::string base64(const unsigned char* p, size_t n, bool padded) {
        std::string out;
        size_t i = 0;
        for (; i + 3 <= n; i += 3) {
            const uint32_t v = uint32_t(p[i]) << 16 | uint32_t(p[i + 1]) << 8 | p[i + 2];
            for (int k = 3; k >= 0; --k) {
                out += base64_alphabet[v >> (6 * k) & 63];
            }
        }
        if (n - i == 1) {
            const uint32_t v = uint32_t(p[i]) << 16;
            out += base64_alphabet[v >> 18 & 63];
            out += base64_alphabet[v >> 12 & 63];
            if (padded) {
                out += "==";
            }
        } else if (n - i == 2) {
            const uint32_t v = uint32_t(p[i]) << 16 | uint32_t(p[i + 1]) << 8;
            out += base64_alphabet[v >> 18 & 63];
            out += base64_alphabet[v >> 12 & 63];
            out += base64_alphabet[v >> 6 & 63];
            if (padded) {
                out += '=';
            }
        }
        return out;
    }

    bool unbase64(std::string_view s, Bytes& out, bool padded) {
        if (padded) {
            if (s.size() % 4 != 0) {
                return false;
            }
            size_t pad = 0;
            while (pad < 2 && !s.empty() && s.back() == '=') {
                s.remove_suffix(1);
                ++pad;
            }
        }
        if (s.size() % 4 == 1) {
            return false;
        }
        out.clear();
        uint32_t acc = 0;
        int bits = 0;
        for (char c : s) {
            const char* at = c ? std::strchr(base64_alphabet, c) : nullptr;
            if (!at) {
                return false;
            }
            acc = acc << 6 | uint32_t(at - base64_alphabet);
            bits += 6;
            if (bits >= 8) {
                bits -= 8;
                out.push_back((unsigned char)(acc >> bits));
            }
        }
        return (acc & ((1u << bits) - 1)) == 0;
    }

    bool base64_ok(std::string_view s) noexcept {
        if (s.size() % 4 == 1) {
            return false;
        }
        uint32_t last = 0;
        for (char c : s) {
            const char* at = c ? std::strchr(base64_alphabet, c) : nullptr;
            if (!at) {
                return false;
            }
            last = uint32_t(at - base64_alphabet);
        }
        // the bits of the last character past the data: 4 of two
        // characters, 2 of three
        const size_t r = s.size() % 4;
        return r == 0 || (last & (r == 2 ? 0xfu : 0x3u)) == 0;
    }

    size_t StanzaView::size() const noexcept {
        const std::string_view a = _args();
        size_t n = 1;
        for (char c : a) {
            n += c == ' ' ? 1 : 0;
        }
        return n;
    }

    std::string_view StanzaView::operator[](size_t i) const noexcept {
        std::string_view a = _args();
        for (; i > 0; --i) {
            const size_t sp = a.find(' ');
            if (sp == std::string_view::npos) {
                return std::string_view();
            }
            a.remove_prefix(sp + 1);
        }
        return a.substr(0, a.find(' '));
    }

    // Its lines of 64 characters, each ended by a newline, the last one
    // shorter: decoded one after the other, each a whole number of groups
    // but the last
    void StanzaView::body(Bytes& out) const {
        out.clear();
        out.reserve(body_size());
        const char* p = reinterpret_cast<const char*>(_h) + _at.body;
        for (size_t left = _at.body_chars; left > 0; p += 65) {
            const size_t n = left < 64 ? left : 64;
            uint32_t acc = 0;
            int bits = 0;
            for (size_t i = 0; i < n; ++i) {
                acc = acc << 6 | uint32_t(std::strchr(base64_alphabet, p[i]) - base64_alphabet);
                bits += 6;
                if (bits >= 8) {
                    bits -= 8;
                    out.push_back((unsigned char)(acc >> bits));
                }
            }
            left -= n;
        }
    }

    void write_stanza(std::string& out, const Stanza& s) {
        out += "->";
        for (const auto& a : s.args) {
            out += ' ';
            out += a;
        }
        out += '\n';
        const std::string b = base64(s.body.data(), s.body.size());
        size_t at = 0;
        while (b.size() - at >= 64) {
            out.append(b, at, 64);
            out += '\n';
            at += 64;
        }
        out.append(b, at, std::string::npos);
        out += '\n';
    }

    void header_mac(const unsigned char* file_key, const unsigned char* header, size_t n, unsigned char* out) {
        auto key = hkdf<sha256>::derive(span<const byte>(), span<const byte>(reinterpret_cast<const byte*>(file_key), 16),
                                        span<const byte>(reinterpret_cast<const byte*>("header"), 6), 32);
        auto mac = hmac<sha256>::of(span<const byte>(reinterpret_cast<const byte*>(header), n), key.as_span());
        std::memcpy(out, mac.data(), 32);
    }

    size_t header_bytes(const std::vector<Stanza>& stanzas) noexcept {
        size_t n = version_line.size() + 1 + 4 + 43 + 1;
        for (const auto& s : stanzas) {
            n += 2 + 1;   // "->" and the line's end
            for (const auto& a : s.args) {
                n += 1 + a.size();
            }
            const size_t b = (s.body.size() * 4 + 2) / 3;   // unpadded base64
            n += b / 64 * 65 + b % 64 + 1;
        }
        return n;
    }

    std::string write_header(const std::vector<Stanza>& stanzas, const unsigned char* file_key) {
        std::string h(version_line);
        h += '\n';
        for (const auto& s : stanzas) {
            write_stanza(h, s);
        }
        h += "---";
        unsigned char mac[32];
        header_mac(file_key, reinterpret_cast<const unsigned char*>(h.data()), h.size(), mac);
        h += ' ';
        h += base64(mac, 32);
        h += '\n';
        return h;
    }

    bool good_arg(std::string_view a) noexcept {
        if (a.empty()) {
            return false;
        }
        for (char c : a) {
            if ((unsigned char)c < 33 || (unsigned char)c > 126) {
                return false;
            }
        }
        return true;
    }

    int read_header(const unsigned char* p, size_t n, Header& h, std::string& why) {
        size_t at = 0;
        const size_t scan = n < max_header ? n : max_header;   // the bytes a header may span
        auto line = [&](std::string_view& l) -> int {
            const void* nl = at < scan ? std::memchr(p + at, '\n', scan - at) : nullptr;
            if (!nl) {
                if (n >= max_header) {
                    why = "age: a header past a mebibyte";
                    return -1;
                }
                return 0;
            }
            const size_t end = size_t(static_cast<const unsigned char*>(nl) - p);
            l = std::string_view(reinterpret_cast<const char*>(p + at), end - at);
            at = end + 1;
            return 1;
        };
        std::string_view l;
        int r = line(l);
        if (r < 0) {
            return r;
        }
        if (r == 0) {
            why = "age: no version line";
            return r;
        }
        if (l != version_line) {
            why = "age: not an age file of version 1 (the first line)";
            return -1;
        }
        h.stanzas.clear();
        for (;;) {
            r = line(l);
            if (r < 0) {
                return r;
            }
            if (r == 0) {
                why = "age: the header has no end";
                return r;
            }
            if (l.rfind("---", 0) == 0) {
                if (l.size() != 4 + 43 || l[3] != ' ') {
                    why = "age: the header's MAC line";
                    return -1;
                }
                Bytes mac;
                if (!unbase64(l.substr(4), mac) || mac.size() != 32) {
                    why = "age: the header's MAC is not base64 of 32 bytes";
                    return -1;
                }
                std::memcpy(h.mac, mac.data(), 32);
                h.mac_end = at - l.size() - 1 + 3;
                h.size = at;
                return 1;
            }
            if (l.rfind("-> ", 0) != 0) {
                why = "age: a header line that is no stanza";
                return -1;
            }
            // the arguments checked here, kept as where they lie
            StanzaAt s;
            const std::string_view args = l.substr(3);
            s.args = uint32_t(reinterpret_cast<const unsigned char*>(args.data()) - p);
            s.args_size = uint32_t(args.size());
            if (args.empty()) {
                why = "age: a stanza without a type";
                return -1;
            }
            for (std::string_view rest = args; !rest.empty();) {
                const size_t sp = rest.find(' ');
                if (!good_arg(rest.substr(0, sp))) {
                    why = "age: a stanza's argument";
                    return -1;
                }
                rest = sp == std::string_view::npos ? std::string_view() : rest.substr(sp + 1);
                if (sp != std::string_view::npos && rest.empty()) {
                    why = "age: a stanza's argument";
                    return -1;
                }
            }
            // the body's lines checked canonical one by one: a line of 64
            // characters is whole groups of four, so the lines read apart
            // as the body read whole
            s.body = uint32_t(at);
            for (;;) {
                r = line(l);
                if (r < 0) {
                    return r;
                }
                if (r == 0) {
                    why = "age: a stanza's body has no end";
                    return r;
                }
                if (l.size() > 64) {
                    why = "age: a stanza's body line past 64 columns";
                    return -1;
                }
                if ((!l.empty() && l[0] == '-') || !base64_ok(l)) {   // a "---" line taken as a body would hide the MAC line
                    why = "age: a stanza's body is not canonical base64";
                    return -1;
                }
                s.body_chars += uint32_t(l.size());
                if (l.size() < 64) {
                    break;
                }
            }
            h.stanzas.push_back(s);
        }
    }

    chacha20_poly1305 payload_key(const unsigned char* file_key, const unsigned char* nonce) {
        auto k = hkdf<sha256>::derive(span<const byte>(reinterpret_cast<const byte*>(nonce), 16),
                                      span<const byte>(reinterpret_cast<const byte*>(file_key), 16),
                                      span<const byte>(reinterpret_cast<const byte*>("payload"), 7), 32);
        return chacha20_poly1305(k.as_span());
    }

    size_t payload_chunks(size_t len) noexcept {
        const size_t full = chunk_size + tag_size;
        if (len < tag_size) {
            return 0;
        }
        const size_t chunks = (len + full - 1) / full;
        const size_t last = len - (chunks - 1) * full;
        if (last < tag_size || (last == tag_size && chunks > 1)) {
            return 0;
        }
        return chunks;
    }

    void seal_payload(const chacha20_poly1305& key, const unsigned char* p, size_t n, unsigned char* out) {
        unsigned char nonce[12];
        uint64_t counter = 0;
        do {
            const size_t take = std::min(n, chunk_size);
            const bool last = take == n;
            stream_nonce(counter++, last, nonce);
            key.seal_to(span<byte>(reinterpret_cast<byte*>(out), take + tag_size), span<const byte>(reinterpret_cast<const byte*>(nonce), 12),
                        span<const byte>(reinterpret_cast<const byte*>(p), take));
            p += take;
            n -= take;
            out += take + tag_size;
        } while (n != 0);
    }

    bool open_payload(const chacha20_poly1305& key, const unsigned char* p, size_t len, size_t chunks, unsigned char* out, std::string& why) {
        const size_t full = chunk_size + tag_size;
        unsigned char nonce[12];
        for (size_t i = 0; i < chunks; ++i) {
            const bool last = i + 1 == chunks;
            const size_t m = last ? len - i * full : full;
            stream_nonce(i, last, nonce);
            if (!key.open_to(span<byte>(reinterpret_cast<byte*>(out), m - tag_size), span<const byte>(reinterpret_cast<const byte*>(nonce), 12),
                             span<const byte>(reinterpret_cast<const byte*>(p), m))) {
                why = "age: a payload chunk does not authenticate (damaged, truncated, or not the last)";
                return false;
            }
            p += m;
            out += m - tag_size;
        }
        return true;
    }

    void stream_room_zeroed(StreamBytes& v, size_t need, size_t most) {
        if (need <= v.capacity()) {
            return;
        }
        StreamBytes grown;
        grown.reserve(stream_block(v.capacity(), need, most));
        const size_t n = v.size();
        if (n != 0) {
            sgcl::detail::VectorOverwrite::resize(grown, n);   // written whole below
            sgcl::detail::copy_bytes(grown.data(), v.data(), n);
        }
        if (v.capacity() != 0) {
            secure_zero(stream_data(v), v.capacity());   // the old block's whole room: what lay past the size too
        }
        v.swap(grown);
    }

    void StreamSealer::push(const unsigned char* p, size_t n, StreamBytes& out) {
        if (n == 0) {
            return;
        }
        // the chunks this call seals, one each time more than a chunk
        // waits: (all that waits - 1) / chunk_size, out grown once by them
        const size_t sealed = (_buffer.size() + n - 1) / chunk_size;
        if (sealed != 0) {
            stream_room(out, out.size() + sealed * (chunk_size + tag_size));
        }
        // the buffer's chunk completed and sealed when more than it waits;
        // its bytes stay in the block, written over by the next chunk and
        // zeroed over the block's room at finish, by the destructor (a throw
        // of the seal included) and by a growth
        if (!_buffer.empty() && _buffer.size() + n > chunk_size) {
            const size_t take = chunk_size - _buffer.size();
            _append(p, take);
            p += take;
            n -= take;
            _seal(stream_data(_buffer), chunk_size, false, out);
            _buffer.clear();
        }
        // whole chunks straight from the caller's bytes while more than a
        // chunk waits (the buffer is empty here), the rest kept
        while (n > chunk_size) {
            _seal(p, chunk_size, false, out);
            p += chunk_size;
            n -= chunk_size;
        }
        _append(p, n);
    }

    void StreamSealer::finish(StreamBytes& out) {
        _seal(stream_data(_buffer), _buffer.size(), true, out);
        _wipe();
    }

    bool StreamOpener::push(const unsigned char* p, size_t n, StreamBytes& out, std::string& why) {
        if (n == 0) {
            return true;
        }
        if (_done) {
            why = "age: bytes past the payload's last chunk";
            return false;
        }
        const size_t full = chunk_size + tag_size;
        // the chunks this call opens, one each time a byte past a whole
        // chunk has come: (all that came - 1) / full, out grown once by them
        const size_t total = _buffer.size() + n;
        if (total > full) {
            stream_room_zeroed(out, out.size() + (total - 1) / full * chunk_size, SIZE_MAX);
        }
        while (n != 0) {
            const size_t take = std::min(n, full + 1 - _buffer.size());
            stream_append(_buffer, p, take, full + 1);
            p += take;
            n -= take;
            if (_buffer.size() > full) {
                if (!_open(stream_data(_buffer), full, false, out, why)) {
                    return false;
                }
                _buffer.erase(_buffer.begin(), _buffer.begin() + long(full));
            }
        }
        return true;
    }

    bool StreamOpener::finish(StreamBytes& out, std::string& why) {
        if (_done) {
            return true;
        }
        if (_buffer.size() < tag_size) {
            why = "age: the payload ends before its last chunk";
            return false;
        }
        if (_buffer.size() == tag_size && _counter != 0) {
            why = "age: an empty last chunk after others";
            return false;
        }
        if (!_open(stream_data(_buffer), _buffer.size(), true, out, why)) {
            return false;
        }
        _buffer.clear();
        _done = true;
        return true;
    }

    bool StreamOpener::_open(const unsigned char* p, size_t n, bool last, StreamBytes& out, std::string& why) {
        unsigned char nonce[12];
        stream_nonce(_counter++, last, nonce);
        const size_t at = out.size();
        stream_room_zeroed(out, at + n - tag_size, SIZE_MAX);
        sgcl::detail::VectorOverwrite::resize(out, at + n - tag_size);   // written whole by open_to (zeroed by it on a failure), cut back on a failure
        auto r = _key.open_to(span<byte>(out.data() + at, n - tag_size), span<const byte>(reinterpret_cast<const byte*>(nonce), 12),
                              span<const byte>(reinterpret_cast<const byte*>(p), n));
        if (!r) {
            out.resize(at);
            why = "age: a payload chunk does not authenticate (damaged, truncated, or not the last)";
            return false;
        }
        return true;
    }

    std::string armor(const unsigned char* p, size_t n) {
        std::string out(armor_begin);
        out += '\n';
        const std::string b = base64(p, n, true);
        for (size_t at = 0; at < b.size(); at += 64) {
            out.append(b, at, 64);
            out += '\n';
        }
        out += armor_end;
        out += '\n';
        return out;
    }

    bool is_armored(const unsigned char* p, size_t n) noexcept {
        size_t i = 0;
        while (i < n && (p[i] == ' ' || p[i] == '\t' || p[i] == '\r' || p[i] == '\n')) {
            ++i;
        }
        return n - i >= armor_begin.size() && std::memcmp(p + i, armor_begin.data(), armor_begin.size()) == 0;
    }

    bool dearmor(const unsigned char* p, size_t n, Bytes& out, std::string& why) {
        std::string_view t(reinterpret_cast<const char*>(p), n);
        while (!t.empty() && (t.front() == ' ' || t.front() == '\t' || t.front() == '\r' || t.front() == '\n')) {
            t.remove_prefix(1);
        }
        while (!t.empty() && (t.back() == ' ' || t.back() == '\t' || t.back() == '\r' || t.back() == '\n')) {
            t.remove_suffix(1);
        }
        std::vector<std::string_view> lines;
        while (!t.empty()) {
            size_t nl = t.find('\n');
            std::string_view l = t.substr(0, nl);
            if (!l.empty() && l.back() == '\r') {
                l.remove_suffix(1);
            }
            lines.push_back(l);
            t = nl == std::string_view::npos ? std::string_view() : t.substr(nl + 1);
        }
        if (lines.size() < 2 || lines.front() != armor_begin || lines.back() != armor_end) {
            why = "age: the armor's first or last line";
            return false;
        }
        std::string b;
        for (size_t i = 1; i + 1 < lines.size(); ++i) {
            const bool last = i + 2 == lines.size();
            if (lines[i].size() > 64 || (!last && lines[i].size() != 64) || lines[i].empty()) {
                why = "age: an armor line of the wrong length";
                return false;
            }
            b += lines[i];
        }
        if (!unbase64(b, out, true)) {
            why = "age: the armor is not base64";
            return false;
        }
        return true;
    }
}
