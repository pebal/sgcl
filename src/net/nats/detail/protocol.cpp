//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/net/nats/detail/protocol.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/string.h>
#include <sgcl/crypto/ed25519.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/encoding/base64.h>
#include <sgcl/net/nats/types.h>
#include <src/net/nats/detail/protocol.h>
#include <src/net/detail/secret_base64.h>
#include <src/core/detail/text_simd.h>

#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <system_error>

namespace sgcl::inline v1::net::nats::detail {
    bool nats_subject_valid(std::string_view s, bool wildcards) noexcept {
        if (s.empty() || s.size() > 65535) {
            return false;
        }
        size_t start = 0;
        for (size_t i = 0; i <= s.size(); ++i) {
            if (i == s.size() || s[i] == '.') {
                std::string_view t = s.substr(start, i - start);
                if (t.empty()) {
                    return false;
                }
                if (t.find_first_of("*>") != std::string_view::npos) {
                    if (!wildcards || t.size() != 1 || (t[0] == '>' && i != s.size())) {
                        return false;
                    }
                }
                start = i + 1;
                continue;
            }
            uint8_t c = uint8_t(s[i]);
            if (c <= ' ' || c == 0x7F) {
                return false;
            }
        }
        return true;
    }

    bool nats_match(std::string_view filter, std::string_view subject) noexcept {
        size_t f = 0, s = 0;
        for (;;) {
            size_t fe = filter.find('.', f), se = subject.find('.', s);
            std::string_view ft = filter.substr(f, fe == std::string_view::npos ? std::string_view::npos : fe - f);
            std::string_view st = subject.substr(s, se == std::string_view::npos ? std::string_view::npos : se - s);
            if (ft == ">") {
                return s <= subject.size() && !st.empty();
            }
            if (ft != "*" && ft != st) {
                return false;
            }
            if (fe == std::string_view::npos || se == std::string_view::npos) {
                return fe == std::string_view::npos && se == std::string_view::npos;
            }
            f = fe + 1;
            s = se + 1;
        }
    }

    bool nats_number(std::string_view t, uint64_t& out) noexcept {
        if (t.empty() || t.size() > 19) {
            return false;
        }
        auto r = std::from_chars(t.data(), t.data() + t.size(), out);
        return r.ec == std::errc() && r.ptr == t.data() + t.size();
    }

    size_t nats_words(std::string_view line, std::string_view* out, size_t max) noexcept {
        // the words between runs of SP and HTAB: a short line by a search
        // for the next separator, sixteen bytes a step; a line of 64 bytes
        // and more (a reply inbox) by one mask of its separators, the words
        // between its bits (measured: 20 B 15.5 -> 11.0 ns, 70 B 41 -> 12.5)
        namespace text_simd = sgcl::detail::text_simd;
        const char* p = line.data();
        const char* const end = p + line.size();
        const auto set = text_simd::small_set(' ', '\t');
        size_t n = 0;
        if (line.size() >= 64) {
            auto separators = text_simd::block_scanner(p, end, set);
            for (const char* start = p;;) {
                const char* q = separators.next();
                if (q > start) {
                    if (n == max) {
                        return max + 1;   // words left over: more than max
                    }
                    out[n++] = std::string_view(start, size_t(q - start));
                }
                if (q == end) {
                    return n;
                }
                start = q + 1;
            }
        }
        for (;;) {
            while (p != end && (*p == ' ' || *p == '\t')) {
                ++p;
            }
            if (p == end) {
                return n;
            }
            if (n == max) {
                return max + 1;
            }
            const char* q = text_simd::find_first_of(p, end, set);
            out[n++] = std::string_view(p, size_t(q - p));
            p = q;
        }
    }

    bool nats_read_headers(std::string_view b, message& m) {
        constexpr std::string_view Version = "NATS/1.0";
        if (b.size() < Version.size() + 4 || b.substr(0, Version.size()) != Version || b.substr(b.size() - 4) != "\r\n\r\n") {
            return false;
        }
        size_t eol = b.find("\r\n");
        std::string_view first = b.substr(Version.size(), eol - Version.size());
        while (!first.empty() && first[0] == ' ') {
            first.remove_prefix(1);
        }
        if (!first.empty()) {
            size_t sp = first.find(' ');
            uint64_t status = 0;
            if (!nats_number(first.substr(0, sp), status) || status > 999) {
                return false;
            }
            m.status = int(status);
            if (sp != std::string_view::npos) {
                m.description = string(first.substr(sp + 1));
            }
        }
        size_t at = eol + 2;
        while (at < b.size() - 2) {
            size_t e = b.find("\r\n", at);
            std::string_view line = b.substr(at, e - at);
            size_t colon = line.find(':');
            if (colon == std::string_view::npos || colon == 0) {
                return false;
            }
            std::string_view value = line.substr(colon + 1);
            while (!value.empty() && (value[0] == ' ' || value[0] == '\t')) {
                value.remove_prefix(1);
            }
            m.headers.push_back({string(line.substr(0, colon)), string(value)});
            at = e + 2;
        }
        return true;
    }

    void nats_write_headers(std::string& out, const message& m) {
        out += "NATS/1.0";
        if (m.status) {
            out += ' ';
            out += std::to_string(m.status);
            if (!m.description.empty()) {
                out += ' ';
                out.append(m.description.as_string_view());
            }
        }
        out += "\r\n";
        for (auto& [n, v] : m.headers) {
            out.append(n.as_string_view());
            out += ": ";
            out.append(v.as_string_view());
            out += "\r\n";
        }
        out += "\r\n";
    }

    bool nats_header_valid(const message& m) noexcept {
        for (auto& [n, v] : m.headers) {
            if (n.empty() || n.as_string_view().find_first_of(":\r\n") != std::string_view::npos || v.as_string_view().find_first_of("\r\n") != std::string_view::npos) {
                return false;
            }
        }
        return m.description.as_string_view().find_first_of("\r\n") == std::string_view::npos;
    }

    void nats_write_pub(std::string& out, const message& m, const std::string& block) {
        nats_write_pub(out, m, block, m.data.as_span());
    }

    void nats_write_pub(std::string& out, const message& m, const std::string& block, span<const byte> data) {
        bool headers = !m.headers.empty() || m.status;
        if (!headers) {
            out += "PUB ";
            out.append(m.subject.as_string_view());
            if (!m.reply.empty()) {
                out += ' ';
                out.append(m.reply.as_string_view());
            }
            out += ' ';
            out += std::to_string(data.size());
            out += "\r\n";
        } else {
            out += "HPUB ";
            out.append(m.subject.as_string_view());
            if (!m.reply.empty()) {
                out += ' ';
                out.append(m.reply.as_string_view());
            }
            out += ' ';
            out += std::to_string(block.size());
            out += ' ';
            out += std::to_string(block.size() + data.size());
            out += "\r\n";
            out += block;
        }
        out.append(reinterpret_cast<const char*>(data.data()), data.size());
        out += "\r\n";
    }

    void nats_write_pub(std::string& out, const message& m) {
        std::string block;
        if (!m.headers.empty() || m.status) {
            nats_write_headers(block, m);
        }
        nats_write_pub(out, m, block);
    }

    namespace {
        // Whether the line starts with the word w (any case), the whole line or followed by a space or a tab
        bool nats_is(std::string_view line, std::string_view w) noexcept {
            if (line.size() < w.size()) {
                return false;
            }
            for (size_t i = 0; i < w.size(); ++i) {
                if ((line[i] | 0x20) != (w[i] | 0x20)) {
                    return false;
                }
            }
            return line.size() == w.size() || line[w.size()] == ' ' || line[w.size()] == '\t';
        }

        // A MSG or HMSG line (without its CRLF) read; -1 for one that does not read, 0 for another line
        int nats_msg_line(std::string_view line, size_t max_payload, NatsMsgHead& h, const char*& why) noexcept {
            const bool msg = nats_is(line, "MSG"), hmsg = !msg && nats_is(line, "HMSG");
            if (!msg && !hmsg) {
                return 0;
            }
            std::string_view words[6];
            size_t n = nats_words(line, words, 6);
            h = NatsMsgHead();
            h.hmsg = hmsg;
            bool ok = msg ? (n == 4 || n == 5) : (n == 5 || n == 6);
            if (!ok || !nats_number(words[n - 1], h.total) || !nats_number(words[2], h.sid) || h.total > max_payload + 65536) {
                why = "a MSG line that does not read";
                return -1;
            }
            if (hmsg && (!nats_number(words[n - 2], h.hlen) || h.hlen > h.total)) {
                why = "an HMSG line that does not read";
                return -1;
            }
            h.subject = words[1];
            if (msg ? n == 5 : n == 6) {
                h.reply = words[3];
            }
            return 1;
        }
    }

    long nats_msg_head(std::string_view b, size_t max_payload, NatsMsgHead& h, const char*& why) noexcept {
        size_t eol = b.find("\r\n");
        if (eol == std::string_view::npos) {
            return 0;
        }
        int k = nats_msg_line(b.substr(0, eol), max_payload, h, why);
        return k <= 0 ? k : long(eol + 2);
    }

    long nats_parse(std::string_view b, size_t max_payload, NatsFrame& f, const char*& why) {
        size_t eol = b.find("\r\n");
        if (eol == std::string_view::npos) {
            if (b.size() > NatsLineMax) {
                why = "a line past its limit";
                return -1;
            }
            return 0;
        }
        std::string_view line = b.substr(0, eol);
        NatsMsgHead h;
        if (int k = nats_msg_line(line, max_payload, h, why); k != 0) {
            if (k < 0) {
                return -1;
            }
            size_t want = eol + 2 + size_t(h.total) + 2;
            if (b.size() < want) {
                return 0;
            }
            if (b.substr(want - 2, 2) != "\r\n") {
                why = "a payload without its CRLF";
                return -1;
            }
            std::string_view payload = b.substr(eol + 2, size_t(h.total));
            f = NatsFrame();
            f.k = NatsFrame::kind::msg;
            f.sid = h.sid;
            f.m.subject = string(h.subject);
            if (!h.reply.empty()) {
                f.m.reply = string(h.reply);
            }
            if (h.hmsg) {
                if (!nats_read_headers(payload.substr(0, size_t(h.hlen)), f.m)) {
                    why = "an HMSG header block that does not read";
                    return -1;
                }
                f.m.data = string(payload.substr(size_t(h.hlen)));
            } else {
                f.m.data = string(payload);
            }
            return long(want);
        }
        auto is = [&](std::string_view w) {
            return nats_is(line, w);
        };
        f = NatsFrame();
        if (is("PING")) {
            f.k = NatsFrame::kind::ping;
        } else if (is("PONG")) {
            f.k = NatsFrame::kind::pong;
        } else if (is("+OK")) {
            f.k = NatsFrame::kind::ok;
        } else if (is("-ERR")) {
            f.k = NatsFrame::kind::err;
            f.text = line.substr(line.size() > 4 ? 5 : 4);
        } else if (is("INFO")) {
            f.k = NatsFrame::kind::info;
            f.text = line.substr(line.size() > 4 ? 5 : 4);
        } else {
            why = "an unknown line";
            return -1;
        }
        return long(eol + 2);
    }

    uint16_t nats_crc16(const uint8_t* p, size_t n) noexcept {
        uint16_t crc = 0;
        for (size_t i = 0; i < n; ++i) {
            crc ^= uint16_t(p[i]) << 8;
            for (int b = 0; b < 8; ++b) {
                // the polynomial by a mask of the top bit, no branch: a seed's bits pass here
                crc = uint16_t((crc << 1) ^ (0x1021u & (0u - (uint32_t(crc) >> 15))));
            }
        }
        return crc;
    }

    optional<crypto::secret<32>> nats_seed(std::string_view text, uint8_t& kind) {
        // 36 bytes (the prefix pair, the seed, the CRC) are 58 characters of
        // base32 without padding; a longer text is no seed, and the bound
        // below keeps the decoding in the secret_bytes' own 64 bytes
        if (text.size() > 64) {
            return nullopt;
        }
        // through the constant-time coder (DESIGN 1582): the seed's characters index no table
        crypto::secret_bytes raw;
        if (!net::detail::decode_base32_secret(text, raw) || raw.size() != 36) {
            return nullopt;
        }
        auto b = reinterpret_cast<const uint8_t*>(raw.as_span().data());
        uint16_t crc = uint16_t(b[34] | b[35] << 8);
        if (crc != nats_crc16(b, 34) || (b[0] & 0xF8) != NkeySeedPrefix) {
            return nullopt;
        }
        kind = uint8_t((b[0] & 7) << 5 | (b[1] & 0xF8) >> 3);
        crypto::secret<32> seed = crypto::detail::SecretAccess::make<32>();
        std::memcpy(crypto::detail::SecretAccess::data(seed), b + 2, 32);
        return seed;
    }

    string nats_public_key(uint8_t kind, span<const byte> key) {
        uint8_t raw[35];
        raw[0] = kind;
        for (size_t i = 0; i < 32; ++i) {
            raw[1 + i] = uint8_t(key[i]);
        }
        uint16_t crc = nats_crc16(raw, 33);
        raw[33] = uint8_t(crc);
        raw[34] = uint8_t(crc >> 8);
        return NkeyBase32.encode(span<const byte>(reinterpret_cast<const byte*>(raw), 35));
    }

    bool nats_sign_nonce(std::string_view seed_text, std::string_view nonce, string& public_key, string& signature) {
        uint8_t kind = 0;
        auto seed = nats_seed(seed_text, kind);
        if (!seed) {
            return false;
        }
        auto key = crypto::ed25519::private_key::from_seed(seed->bytes());
        if (!key) {
            return false;
        }
        auto pk = key->public_key();   // the bytes are a view of it: it lives until they are read
        auto pub = pk.bytes();
        public_key = nats_public_key(kind, span<const byte>(pub.data(), pub.size()));
        auto sig = key->sign(span<const byte>(reinterpret_cast<const byte*>(nonce.data()), nonce.size()));
        // rules-lint: ok K6: the nonce's signature, sent
        signature = encoding::base64::raw_url.encode(span<const byte>(sig.data(), sig.size()));
        return true;
    }
}
