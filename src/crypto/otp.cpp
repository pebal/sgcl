//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/crypto/otp.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/crypto/otp.h>

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/hash_id.h>
#include <sgcl/crypto/hmac.h>
#include <sgcl/crypto/random.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/crypto/secure_zero.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/crypto/detail/bytes.h>
#include <sgcl/crypto/sha1.h>
#include <sgcl/crypto/sha256.h>
#include <sgcl/crypto/sha512.h>
#include <sgcl/time/datetime.h>
#include <src/crypto/detail/ct_text.h>
#include <src/crypto/detail/wiped.h>
#include <sgcl/encoding/base32.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

// The key URI's characters (otp_key::parse and to_string)
namespace sgcl::inline v1::crypto {
    namespace detail {
        inline bool otp_unreserved(unsigned char c) noexcept {
            return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '.' || c == '_' || c == '~' || c == '@';
        }

        // s percent-encoded at out, at most 3 bytes for one; the end written
        char* otp_percent_encode(char* out, const string& s) noexcept;

        inline int otp_hex(char c) noexcept {
            return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
        }

        // Percent-decoded, '+' as a space where plus_space (a query's value);
        // false for a '%' not followed by two hex digits
        SGCL_API bool otp_percent_decode(std::string_view in, std::string& out, bool plus_space);

        SGCL_API bool otp_iequal(std::string_view a, std::string_view b) noexcept;

        SGCL_API bool otp_number(std::string_view s, uint64_t& out) noexcept;
    }
}

namespace sgcl::inline v1::crypto {
    namespace detail {
        void otp_check(const otp_options& o) {
            if (o.algorithm != hash_id::sha1 && o.algorithm != hash_id::sha256 && o.algorithm != hash_id::sha512) {
                throw invalid_argument("sgcl::crypto::otp: an algorithm other than SHA-1, SHA-256 and SHA-512");
            }
            if (o.digits < 6 || o.digits > 10) {
                throw invalid_argument("sgcl::crypto::otp: digits outside 6 to 10");
            }
            if (o.period == 0) {
                throw invalid_argument("sgcl::crypto::otp: a period of 0 seconds");
            }
        }

        uint32_t otp_value(span<const byte> secret, uint64_t counter, const otp_options& o) noexcept {
            unsigned char c[8];
            store_be64(c, counter);
            auto mac = [&]<class H>(std::type_identity<H>) -> uint32_t {
                hmac<H> m(secret);
                m.update(span<const byte>(reinterpret_cast<const byte*>(c), 8));
                auto d = m.value();
                const unsigned char* p = bytes(d.data());
                const size_t off = p[d.size() - 1] & 0x0f;
                uint32_t bin = uint32_t(p[off] & 0x7f) << 24 | uint32_t(p[off + 1]) << 16 | uint32_t(p[off + 2]) << 8 | uint32_t(p[off + 3]);
                secure_zero(d.data(), d.size());
                return bin;
            };
            uint32_t bin = o.algorithm == hash_id::sha256   ? mac(std::type_identity<sha256>())
                         : o.algorithm == hash_id::sha512 ? mac(std::type_identity<sha512>())
                                                          : mac(std::type_identity<sha1>());
            static constexpr uint64_t powers[11] = {1, 10, 100, 1000, 10000, 100000, 1000000, 10000000, 100000000, 1000000000, 10000000000ull};
            return uint32_t(bin % powers[o.digits]);
        }

        string otp_text(uint32_t value, uint32_t digits) {
            char buf[10];
            for (uint32_t i = digits; i-- > 0;) {
                buf[i] = char('0' + value % 10);
                value /= 10;
            }
            return string(buf, digits);
        }

        int64_t otp_parse_code(string_view code, uint32_t digits) noexcept {
            if (code.size() != digits) {
                return -1;
            }
            int64_t v = 0;
            for (char ch : code) {
                if (ch < '0' || ch > '9') {
                    return -1;
                }
                v = v * 10 + (ch - '0');
            }
            return v;
        }

        optional<uint64_t> otp_find(span<const byte> secret, uint64_t first, uint64_t count, int64_t given,
                                           const otp_options& o) noexcept {
            if (given < 0) {
                return nullopt;
            }
            uint64_t found = 0, match = 0;
            for (uint64_t i = 0; i < count; ++i) {
                const uint64_t diff = uint64_t(otp_value(secret, first + i, o)) ^ uint64_t(given);
                const uint64_t same = ((diff | (0 - diff)) >> 63) ^ 1;   // 1 when equal
                const uint64_t mask = 0 - same;
                match = (match & ~mask) | ((first + i) & mask);
                found |= same;
            }
            if (!found) {
                return nullopt;
            }
            return match;
        }

        uint64_t totp_step(int64_t unix_seconds, uint32_t period) {
            if (unix_seconds < 0) {
                throw invalid_argument("sgcl::crypto::totp: a time before the Unix epoch");
            }
            return uint64_t(unix_seconds) / period;
        }
    }

    auto hotp::verify(span<const byte> secret, uint64_t counter, string_view code,
                                                   const otp_options& o) -> optional<uint64_t> {
        detail::otp_check(o);
        const uint64_t window = uint64_t(o.skew) + 1;
        const uint64_t count = counter > UINT64_MAX - (window - 1) ? UINT64_MAX - counter + 1 : window;
        return detail::otp_find(secret, counter, count, detail::otp_parse_code(code, o.digits), o);
    }

    auto totp::verify(span<const byte> secret, string_view code,
                                                   const time::datetime& at, const otp_options& o) -> optional<uint64_t> {
        detail::otp_check(o);
        if (at.unix_seconds() < 0) {
            return nullopt;
        }
        const uint64_t now = detail::totp_step(at.unix_seconds(), o.period);
        const uint64_t first = now >= o.skew ? now - o.skew : 0;
        return detail::otp_find(secret, first, now - first + o.skew + 1, detail::otp_parse_code(code, o.digits), o);
    }

    namespace detail {
        char* otp_percent_encode(char* out, const string& s) noexcept {
            static const char hexdigits[] = "0123456789ABCDEF";
            for (char ch : s) {
                unsigned char c = static_cast<unsigned char>(ch);
                if (otp_unreserved(c)) {
                    *out++ = ch;
                } else {
                    *out++ = '%';
                    *out++ = hexdigits[c >> 4];
                    *out++ = hexdigits[c & 15];
                }
            }
            return out;
        }

        bool otp_percent_decode(std::string_view in, std::string& out, bool plus_space) {
            out.clear();
            for (size_t i = 0; i < in.size(); ++i) {
                char c = in[i];
                if (c == '%') {
                    if (i + 2 >= in.size()) {
                        return false;
                    }
                    int h = otp_hex(in[i + 1]), l = otp_hex(in[i + 2]);
                    if (h < 0 || l < 0) {
                        return false;
                    }
                    out += char(h << 4 | l);
                    i += 2;
                } else if (c == '+' && plus_space) {
                    out += ' ';
                } else {
                    out += c;
                }
            }
            return true;
        }

        bool otp_iequal(std::string_view a, std::string_view b) noexcept {
            if (a.size() != b.size()) {
                return false;
            }
            for (size_t i = 0; i < a.size(); ++i) {
                char x = a[i], y = b[i];
                if (x >= 'A' && x <= 'Z') {
                    x = char(x - 'A' + 'a');
                }
                if (y >= 'A' && y <= 'Z') {
                    y = char(y - 'A' + 'a');
                }
                if (x != y) {
                    return false;
                }
            }
            return true;
        }

        bool otp_number(std::string_view s, uint64_t& out) noexcept {
            if (s.empty() || s.size() > 20) {
                return false;
            }
            uint64_t v = 0;
            for (char c : s) {
                if (c < '0' || c > '9') {
                    return false;
                }
                uint64_t d = uint64_t(c - '0');
                if (v > (UINT64_MAX - d) / 10) {
                    return false;
                }
                v = v * 10 + d;
            }
            out = v;
            return true;
        }
    }

    otp_key otp_key::clone() const {
        otp_key k;
        k.type = type;
        k.secret = secret.clone();
        k.issuer = issuer;
        k.account = account;
        k.options = options;
        k.counter = counter;
        return k;
    }

    otp_key otp_key::generate(const string& issuer, const string& account, const otp_options& o) {
        detail::otp_check(o);
        otp_key k;
        k.secret = random::secret(20);
        k.issuer = issuer;
        k.account = account;
        k.options = o;
        return k;
    }

    expected<otp_key, error> otp_key::parse(string_view uri) noexcept {
        auto malformed = [](const char* why) {
            return unexpected(error(errc::malformed, string(std::string("sgcl::crypto::otp_key: ") + why)));
        };
        auto unsupported = [](const char* why) {
            return unexpected(error(errc::unsupported, string(std::string("sgcl::crypto::otp_key: ") + why)));
        };
        std::string_view s = uri;
        if (s.size() < 10 || !detail::otp_iequal(s.substr(0, 10), "otpauth://")) {
            return malformed("not an otpauth:// URI");
        }
        s.remove_prefix(10);
        const size_t slash = s.find('/');
        if (slash == std::string_view::npos) {
            return malformed("no label");
        }
        otp_key k;
        std::string_view type = s.substr(0, slash);
        if (detail::otp_iequal(type, "totp")) {
            k.type = otp_type::totp;
        } else if (detail::otp_iequal(type, "hotp")) {
            k.type = otp_type::hotp;
        } else {
            return unsupported("a type other than totp and hotp");
        }
        s.remove_prefix(slash + 1);
        const size_t q = s.find('?');
        const std::string_view raw_label = s.substr(0, q);
        std::string label;
        if (!detail::otp_percent_decode(raw_label, label, false)) {
            return malformed("a bad percent-encoding in the label");
        }
        // the issuer and the account are split where the issuer
        // parameter says, when there is one, and at the first colon
        // otherwise; spaces after the colon are not the account's
        std::string_view query = q == std::string_view::npos ? std::string_view() : s.substr(q + 1);
        bool has_secret = false, has_counter = false, has_issuer = false;
        // a parameter's text, the secret's base32 among them: reserved
        // whole so that no growth leaves a copy in a freed buffer, and
        // zeroed on every way out (detail/wiped.h)
        detail::Wiped<std::string> value;
        value->reserve(query.size());
        while (!query.empty()) {
            size_t amp = query.find('&');
            std::string_view pair = query.substr(0, amp);
            query = amp == std::string_view::npos ? std::string_view() : query.substr(amp + 1);
            if (pair.empty()) {
                continue;
            }
            size_t eq = pair.find('=');
            std::string_view name = pair.substr(0, eq);
            if (!detail::otp_percent_decode(eq == std::string_view::npos ? std::string_view() : pair.substr(eq + 1), *value, true)) {
                return malformed("a bad percent-encoding in a parameter");
            }
            uint64_t n = 0;
            if (detail::otp_iequal(name, "secret")) {
                // base32 of any case, the padding optional, spaces skipped
                detail::Wiped<std::string> clean;
                clean->reserve(value->size());
                for (char c : *value) {
                    if (c == ' ' || c == '=') {   // not of the alphabet: the text's structure
                        continue;
                    }
                    *clean += c;
                }
                if (clean->empty()) {
                    return malformed("an empty secret");
                }
                // either case read in constant time, no table a character
                // of the secret indexes and no branch on its case
                // (ct_text.h; DESIGN 1484): what
                // base32::standard.without_padding().lenient() reads of the
                // text in upper case
                constexpr auto b32 = encoding::base32::standard.without_padding().lenient();
                secret_bytes sec(b32.max_decoded_size(clean->size()));
                size_t got = 0;
                const bool decoded = detail::ct_text::base32_decode_lenient(clean->data(), clean->size(),
                                                                            reinterpret_cast<unsigned char*>(sec.as_span().data()), &got);
                clean.wipe();
                if (!decoded || got == 0) {
                    return malformed("a secret that is not base32");
                }
                sec.resize(got);
                k.secret = std::move(sec);
                has_secret = true;
            } else if (detail::otp_iequal(name, "issuer")) {
                k.issuer = string(value->data(), value->size());
                has_issuer = true;
            } else if (detail::otp_iequal(name, "algorithm")) {
                if (detail::otp_iequal(*value, "SHA1")) {
                    k.options.algorithm = hash_id::sha1;
                } else if (detail::otp_iequal(*value, "SHA256")) {
                    k.options.algorithm = hash_id::sha256;
                } else if (detail::otp_iequal(*value, "SHA512")) {
                    k.options.algorithm = hash_id::sha512;
                } else {
                    return unsupported("an algorithm other than SHA1, SHA256 and SHA512");
                }
            } else if (detail::otp_iequal(name, "digits")) {
                if (!detail::otp_number(*value, n)) {
                    return malformed("digits that are not a number");
                }
                if (n < 6 || n > 10) {
                    return unsupported("digits outside 6 to 10");
                }
                k.options.digits = uint32_t(n);
            } else if (detail::otp_iequal(name, "period")) {
                if (!detail::otp_number(*value, n) || n == 0 || n > 0xffffffffu) {
                    return malformed("a period that is not a number of seconds");
                }
                k.options.period = uint32_t(n);
            } else if (detail::otp_iequal(name, "counter")) {
                if (!detail::otp_number(*value, n)) {
                    return malformed("a counter that is not a number");
                }
                k.counter = n;
                has_counter = true;
            }
        }
        if (!has_secret) {
            return malformed("no secret");
        }
        if (k.type == otp_type::hotp && !has_counter) {
            return malformed("an HOTP key without its counter");
        }
        size_t account_at = 0;
        if (has_issuer) {
            std::string_view prefix(k.issuer.data(), k.issuer.size());
            if (!prefix.empty() && label.size() > prefix.size() && std::string_view(label).substr(0, prefix.size()) == prefix
                && label[prefix.size()] == ':') {
                account_at = prefix.size() + 1;
            }
        } else {
            // a literal colon first, an encoded one (%3A) after it
            size_t colon = raw_label.find(':');
            size_t width = 1;
            if (colon == std::string_view::npos) {
                for (size_t i = 0; i + 2 < raw_label.size(); ++i) {
                    if (raw_label[i] == '%' && raw_label[i + 1] == '3' && (raw_label[i + 2] == 'A' || raw_label[i + 2] == 'a')) {
                        colon = i;
                        width = 3;
                        break;
                    }
                }
            }
            if (colon != std::string_view::npos) {
                std::string issuer;
                detail::otp_percent_decode(raw_label.substr(0, colon), issuer, false);
                k.issuer = string(issuer.data(), issuer.size());
                std::string account;
                detail::otp_percent_decode(raw_label.substr(colon + width), account, false);
                size_t a = 0;
                while (a < account.size() && account[a] == ' ') {
                    ++a;
                }
                k.account = string(account.data() + a, account.size() - a);
                return k;
            }
        }
        if (account_at != 0) {
            while (account_at < label.size() && label[account_at] == ' ') {
                ++account_at;
            }
        }
        k.account = string(label.data() + account_at, label.size() - account_at);
        return k;
    }

    auto otp_key::to_uri() const -> secret_text {
        detail::otp_check(options);
        constexpr auto b32 = encoding::base32::standard.without_padding();
        // the text holds the secret's base32: written straight into the
        // secret's zeroing storage, sized once from a bound (the issuer and
        // the account percent-encoded at most three bytes for one, the fixed
        // parts and the numbers under 128) and cut to what was written, so
        // that no other buffer ever holds it (RULES 3.17)
        const size_t secret_text_size = b32.encoded_size(secret.size());
        secret_bytes bytes(128 + 6 * issuer.size() + 3 * account.size() + secret_text_size);
        char* const first = reinterpret_cast<char*>(bytes.as_span().data());
        char* at = first;
        auto put = [&at](std::string_view t) noexcept {
            sgcl::detail::copy_bytes(at, t.data(), t.size());
            at += t.size();
        };
        auto put_number = [&put](std::string_view name, uint64_t v) noexcept {
            char digits[20];
            char* end = digits + sizeof digits;
            char* p = end;
            do {
                *--p = char('0' + v % 10);
                v /= 10;
            } while (v != 0);
            put(name);
            put(std::string_view(p, size_t(end - p)));
        };
        put(type == otp_type::totp ? "otpauth://totp/" : "otpauth://hotp/");
        if (!issuer.empty()) {
            at = detail::otp_percent_encode(at, issuer);
            *at++ = ':';
        }
        at = detail::otp_percent_encode(at, account);
        put("?secret=");
        // in constant time, no table a value of the secret indexes
        // (ct_text.h; DESIGN 1484)
        at += detail::ct_text::base32_encode(reinterpret_cast<const unsigned char*>(secret.as_span().data()), secret.size(), at);
        if (!issuer.empty()) {
            put("&issuer=");
            at = detail::otp_percent_encode(at, issuer);
        } else if (std::string_view(account.data(), account.size()).find(':') != std::string_view::npos) {
            put("&issuer=");   // an account with a colon is not split into an issuer when read back
        }
        if (options.algorithm != hash_id::sha1) {
            put(options.algorithm == hash_id::sha256 ? "&algorithm=SHA256" : "&algorithm=SHA512");
        }
        if (options.digits != 6) {
            put_number("&digits=", options.digits);
        }
        if (type == otp_type::totp && options.period != 30) {
            put_number("&period=", options.period);
        }
        if (type == otp_type::hotp) {
            put_number("&counter=", counter);
        }
        bytes.resize(size_t(at - first));   // what it drops zeroed
        return secret_text(std::move(bytes));
    }
}

namespace sgcl::inline v1::crypto {
    auto hotp::generate(span<const byte> secret, uint64_t counter, const otp_options& o) -> string {
        detail::otp_check(o);
        return detail::otp_text(detail::otp_value(secret, counter, o), o.digits);
    }

    auto totp::generate(span<const byte> secret, const otp_options& o) -> string {
        return generate(secret, time::now(), o);
    }

    auto totp::generate(span<const byte> secret, const time::datetime& at, const otp_options& o) -> string {
        detail::otp_check(o);
        return detail::otp_text(detail::otp_value(secret, detail::totp_step(at.unix_seconds(), o.period), o), o.digits);
    }
}
