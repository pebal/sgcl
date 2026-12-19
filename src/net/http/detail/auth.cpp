//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/net/http/detail/auth.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <src/net/http/detail/auth.h>

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/crypto/md5.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/crypto/secure_zero.h>
#include <sgcl/crypto/sha256.h>
#include <sgcl/crypto/sha512.h>
#include <src/net/detail/secret_base64.h>
#include <sgcl/net/http/headers.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::net::http::detail {
    optional<DigestAlgorithm> digest_algorithm(std::string_view a) noexcept {
        DigestAlgorithm out;
        if (a.size() > 5 && iequal(a.substr(a.size() - 5), "-sess")) {
            out.sess = true;
            a.remove_suffix(5);
        }
        if (iequal(a, "MD5")) {
            out.hash = DigestHash::md5;
        } else if (iequal(a, "SHA-256")) {
            out.hash = DigestHash::sha256;
        } else if (iequal(a, "SHA-512-256")) {
            out.hash = DigestHash::sha512_256;
        } else {
            return nullopt;
        }
        return out;
    }

    std::string_view digest_algorithm_name(DigestAlgorithm a) noexcept {
        switch (a.hash) {
            case DigestHash::md5:
                return a.sess ? "MD5-sess" : "MD5";
            case DigestHash::sha256:
                return a.sess ? "SHA-256-sess" : "SHA-256";
            case DigestHash::sha512_256:
                return a.sess ? "SHA-512-256-sess" : "SHA-512-256";
        }
        return "MD5";
    }

    void append_hex_bytes(std::string& out, const unsigned char* p, size_t n) {
        static constexpr char digits[] = "0123456789abcdef";
        for (size_t i = 0; i < n; ++i) {
            out += digits[p[i] >> 4];
            out += digits[p[i] & 15];
        }
    }

    namespace {
        constexpr size_t digest_hex_size(DigestHash h) noexcept {
            return h == DigestHash::md5 ? 32 : 64;
        }

        // H(data) in lower-case hex at out, digest_hex_size(h) characters;
        // the raw digest zeroed before it returns: the hash of a secret is
        // one itself (HA1, RULES 3.17), so its digits come from the
        // constant-time coder, never a table its nibbles index (DESIGN 1582)
        template<class H>
        void hex_of(std::string_view data, char* out) noexcept {
            auto d = H::of(span<const byte>(reinterpret_cast<const byte*>(data.data()), data.size()));
            net::detail::encode_hex_secret(out, span<const byte>(d.data(), d.size()));
            crypto::detail::secure_zero(d.data(), d.size());
        }

        void digest_hex_to(DigestHash h, std::string_view data, char* out) noexcept {
            switch (h) {
                case DigestHash::md5:
                    hex_of<crypto::md5>(data, out);
                    return;
                case DigestHash::sha256:
                    hex_of<crypto::sha256>(data, out);
                    return;
                case DigestHash::sha512_256:
                    hex_of<crypto::sha512_256>(data, out);
                    return;
            }
        }

        std::string_view chars(const crypto::secret_bytes& b) noexcept {
            return std::string_view(reinterpret_cast<const char*>(b.as_span().data()), b.size());
        }

        // The parts joined by ':' in a secret_bytes of the call, zeroed when
        // it goes, never a string (RULES 3.17): A1, the -sess A1' and KD's
        // input, each holding the password or HA1
        crypto::secret_bytes colon_joined(std::initializer_list<std::string_view> parts) noexcept {
            size_t n = parts.size() - 1;
            for (std::string_view p : parts) {
                n += p.size();
            }
            crypto::secret_bytes out(n);
            byte* at = out.as_span().data();
            bool first = true;
            for (std::string_view p : parts) {
                if (!first) {
                    *at++ = byte(':');
                }
                first = false;
                sgcl::detail::copy_bytes(at, p.data(), p.size());
                at += p.size();
            }
            return out;
        }
    }

    std::string digest_hex(DigestHash h, std::string_view data) {
        std::string out(digest_hex_size(h), '\0');
        digest_hex_to(h, data, out.data());
        return out;
    }

    // A1 (user:realm:password), the -sess A1' (HA1:nonce:cnonce) and HA1
    // itself lie in secret_bytes of the call, zeroed as they go: HA1 is
    // password-equivalent for its realm (RFC 7616 §5.2), so neither the
    // password nor its hash lands in a string (RULES 3.17). HA1's 32 or 64
    // hex digits stay inside the object (no allocation)
    crypto::secret_bytes digest_ha1(const DigestInput& in) {
        const size_t hex = digest_hex_size(in.algorithm.hash);
        crypto::secret_bytes ha1(hex);
        char* out = reinterpret_cast<char*>(ha1.as_span().data());
        {
            const crypto::secret_bytes a1 = colon_joined({in.user, in.realm, in.password});
            digest_hex_to(in.algorithm.hash, chars(a1), out);
        }
        if (in.algorithm.sess) {
            const crypto::secret_bytes a1s = colon_joined({chars(ha1), in.nonce, in.cnonce});
            digest_hex_to(in.algorithm.hash, chars(a1s), out);
        }
        return ha1;
    }

    std::string digest_response(const DigestInput& in) {
        const crypto::secret_bytes ha1 = digest_ha1(in);
        std::string a2 = std::string(in.method) + ":" + std::string(in.uri);
        if (in.qop == "auth-int") {
            a2 += ':';
            a2 += in.body_hash;
        }
        const std::string ha2 = digest_hex(in.algorithm.hash, a2);   // of no secret
        // KD(HA1, nonce:nc:cnonce:qop:HA2), or H(HA1:nonce:HA2) without qop
        const crypto::secret_bytes kd = in.qop.empty() ? colon_joined({chars(ha1), in.nonce, ha2})
                                                       : colon_joined({chars(ha1), in.nonce, in.nc, in.cnonce, in.qop, ha2});
        // rules-lint: ok K6: the digest's response, sent in clear
        return digest_hex(in.algorithm.hash, chars(kd));
    }

    auto AuthChallenge::param(std::string_view name) const noexcept -> const std::string* {
        for (auto& p : params) {
            if (iequal(p.first, name)) {
                return &p.second;
            }
        }
        return nullptr;
    }

    optional<std::string> read_quoted(std::string_view s, size_t& used) {
        std::string out;
        for (size_t i = 1; i < s.size(); ++i) {
            const char c = s[i];
            if (c == '"') {
                used = i + 1;
                return out;
            }
            // qdtext and quoted-pair: HTAB, SP, VCHAR, obs-text; never another
            // control or DEL, escaped or not
            auto allowed = [](unsigned char u) { return u == '\t' || (u >= 0x20 && u != 0x7F); };
            if (c == '\\') {
                if (i + 1 == s.size() || !allowed((unsigned char)s[i + 1])) {
                    return nullopt;
                }
                out += s[++i];
                continue;
            }
            if (!allowed((unsigned char)c)) {
                return nullopt;
            }
            out += c;
        }
        return nullopt;
    }

    std::vector<AuthChallenge> parse_challenges(std::string_view v) {
        std::vector<AuthChallenge> out;
        size_t at = 0;
        auto skip_ws = [&] {
            while (at < v.size() && (v[at] == ' ' || v[at] == '\t')) {
                ++at;
            }
        };
        auto skip_list = [&] {   // OWS and empty list members
            while (at < v.size() && (v[at] == ' ' || v[at] == '\t' || v[at] == ',')) {
                ++at;
            }
        };
        auto token_at = [&](size_t from) {
            size_t e = from;
            while (e < v.size() && token_char(uint8_t(v[e]))) {
                ++e;
            }
            return e;
        };
        skip_list();
        while (at < v.size()) {
            const size_t e = token_at(at);
            if (e == at) {
                return out;
            }
            AuthChallenge c;
            c.scheme.assign(v.substr(at, e - at));
            at = e;
            // params or token68 after at least one space
            size_t before = at;
            skip_ws();
            if (at == before || at >= v.size() || v[at] == ',') {
                out.push_back(std::move(c));
                skip_list();
                continue;
            }
            // token68 (its characters, then '='s, then OWS and a comma or the
            // end) when it reads as one; "name=value" never does, since a
            // value follows its '='
            size_t t = at;
            while (t < v.size() && token68_char(v[t])) {
                ++t;
            }
            size_t after = t;
            while (after < v.size() && v[after] == '=') {
                ++after;
            }
            const size_t end68 = after;
            while (after < v.size() && (v[after] == ' ' || v[after] == '\t')) {
                ++after;
            }
            if (t > at && (after == v.size() || v[after] == ',')) {
                c.token68.assign(v.substr(at, end68 - at));
                at = after;
                out.push_back(std::move(c));
                skip_list();
                continue;
            }
            // auth-params: name BWS "=" BWS ( token / quoted-string ), by commas
            for (;;) {
                skip_ws();
                const size_t ne = token_at(at);
                if (ne == at) {
                    break;
                }
                size_t p = ne;
                while (p < v.size() && (v[p] == ' ' || v[p] == '\t')) {
                    ++p;
                }
                if (p >= v.size() || v[p] != '=') {
                    break;   // a new challenge's scheme, not a param
                }
                std::string name(v.substr(at, ne - at));
                at = p + 1;
                skip_ws();
                std::string value;
                if (at < v.size() && v[at] == '"') {
                    size_t used = 0;
                    auto q = read_quoted(v.substr(at), used);
                    if (!q) {
                        out.push_back(std::move(c));
                        return out;
                    }
                    value = std::move(*q);
                    at += used;
                } else {
                    const size_t ve = token_at(at);
                    value.assign(v.substr(at, ve - at));
                    at = ve;
                }
                for (auto& ch : name) {
                    ch = ascii_lower(ch);
                }
                c.params.emplace_back(std::move(name), std::move(value));
                skip_ws();
                if (at < v.size() && v[at] == ',') {
                    ++at;
                    skip_ws();
                    // the next item: a param (name=) or a new challenge (scheme)
                    const size_t ne2 = token_at(at);
                    size_t p2 = ne2;
                    while (p2 < v.size() && (v[p2] == ' ' || v[p2] == '\t')) {
                        ++p2;
                    }
                    if (ne2 > at && p2 < v.size() && v[p2] == '=') {
                        continue;
                    }
                    break;
                }
                break;
            }
            out.push_back(std::move(c));
            skip_list();
        }
        return out;
    }

    void append_quoted(std::string& out, std::string_view v) {
        out += '"';
        for (char c : v) {
            if (c == '"' || c == '\\') {
                out += '\\';
            }
            out += c;
        }
        out += '"';
    }

    std::string encode_ext_value(std::string_view v) {
        std::string out = "UTF-8''";
        static constexpr char digits[] = "0123456789ABCDEF";
        for (unsigned char c : v) {
            const bool attr = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '!' || c == '#' ||
                              c == '$' || c == '&' || c == '+' || c == '-' || c == '.' || c == '^' || c == '_' || c == '`' || c == '|' ||
                              c == '~';
            if (attr) {
                out += char(c);
            } else {
                out += '%';
                out += digits[c >> 4];
                out += digits[c & 15];
            }
        }
        return out;
    }

    optional<std::string> decode_ext_value(std::string_view v) {
        const size_t q1 = v.find('\'');
        if (q1 == std::string_view::npos) {
            return nullopt;
        }
        const size_t q2 = v.find('\'', q1 + 1);
        if (q2 == std::string_view::npos || !iequal(v.substr(0, q1), "UTF-8")) {
            return nullopt;
        }
        std::string out;
        for (size_t i = q2 + 1; i < v.size(); ++i) {
            if (v[i] == '%') {
                if (i + 2 >= v.size()) {
                    return nullopt;
                }
                auto hex = [](char c) -> int {
                    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
                };
                const int a = hex(v[i + 1]), b = hex(v[i + 2]);
                if (a < 0 || b < 0) {
                    return nullopt;
                }
                out += char(a * 16 + b);
                i += 2;
            } else {
                out += v[i];
            }
        }
        return out;
    }

    crypto::secret_text basic_credentials(std::string_view user, std::string_view password) noexcept {
        crypto::secret_bytes pair(user.size() + password.size() + 1);
        byte* p = pair.as_span().data();
        sgcl::detail::copy_bytes(p, user.data(), user.size());
        p += user.size();
        *p++ = byte(':');
        sgcl::detail::copy_bytes(p, password.data(), password.size());
        crypto::secret_bytes value(6 + net::detail::base64_secret_size(pair.size()));
        span<byte> out = value.as_span();
        std::memcpy(out.data(), "Basic ", 6);
        (void)net::detail::encode_base64_secret(reinterpret_cast<char*>(out.data()) + 6, span<const byte>(pair));   // the constant-time coder (DESIGN 1582)
        return crypto::secret_text(std::move(value));
    }

    optional<BasicCredentials> read_basic(std::string_view v) {
        v = trim_ows(v);
        if (v.size() < 6 || !iequal(v.substr(0, 5), "basic") || (v[5] != ' ' && v[5] != '\t')) {
            return nullopt;
        }
        std::string_view token = trim_ows(v.substr(6));
        crypto::secret_bytes raw;   // the decoding buffer, zeroed as the call returns
        if (!net::detail::decode_base64_secret(token, raw)) {   // the constant-time coder (DESIGN 1582)
            return nullopt;
        }
        const std::string_view text = net::detail::secret_view(raw);
        const size_t colon = text.find(':');
        if (colon == std::string_view::npos) {
            return nullopt;
        }
        return BasicCredentials{std::string(text.substr(0, colon)), crypto::secret_text(text.substr(colon + 1))};
    }
}
