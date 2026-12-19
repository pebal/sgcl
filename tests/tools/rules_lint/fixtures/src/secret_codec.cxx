// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py): code K6 (package 1583), a secret coded as text by a
// coder that is not constant-time. Each form the rows of packages 1579 and 1582 took is listed once, the row it stands
// for named beside it (the place at the base b233a9cd7), and next to it the same road through crypto's constant-time
// coder (src/net/detail/secret_base64.h over crypto::detail::ct_text), which is none. A coder given no secret, a
// coder's size query on a secret, a mark naming K6 and a mark of another code close the file. Each line with an
// "expect:" comment says what the lint must find on it; a line without one must give nothing.
#include <sgcl/crypto/random.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/encoding/base32.h>
#include <sgcl/encoding/base64.h>
#include <sgcl/encoding/hex.h>
#include <src/net/detail/secret_base64.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::fixture {
    // ---- a secret form as the destination: src/net/dns_update.cpp:255, s3/server.cpp:450, http/webhook.cpp:81,
    // acme/detail/jws_verify.cpp:44 and :46 -------------------------------------------------------------------------
    bool k6_key(std::string_view text, crypto::secret_bytes& key) {
        key = crypto::secret_bytes(encoding::base64::standard.max_decoded_size(text.size()));
        auto n = encoding::base64::standard.decode_to(key.as_span(), text);   // expect: K6
        return n.has_value();
    }
    bool k6_key_ct(std::string_view text, crypto::secret_bytes& key) {
        return net::detail::decode_base64_secret(text, key);
    }

    // ---- a secret form handed whole, converted to its span: src/net/sasl.cpp:105 ------------------------------------
    std::optional<crypto::secret_bytes> k6_stored(std::string_view s) {
        crypto::secret_bytes out(encoding::base64::standard.max_decoded_size(s.size()));
        auto n = encoding::base64::standard.decode_to(out, s);   // expect: K6
        if (!n || *n != 32) {
            return std::nullopt;
        }
        return out;
    }
    std::optional<crypto::secret_bytes> k6_stored_ct(std::string_view s) {
        crypto::secret_bytes out;
        if (!net::detail::decode_base64_secret(s, out) || out.size() != 32) {
            return std::nullopt;
        }
        return out;
    }

    // ---- a destination inside a secret form's storage, the data a secret form's span: src/net/sasl.cpp:471,
    // webdav/client.cpp:153 --------------------------------------------------------------------------------------------
    crypto::secret_text k6_line(std::string_view head, const crypto::secret_bytes& proof) {
        const size_t n = encoding::base64::standard.encoded_size(proof.size());
        crypto::secret_bytes out(head.size() + n);
        char* at = reinterpret_cast<char*>(out.as_span().data());
        sgcl::detail::copy_bytes(at, head.data(), head.size());
        encoding::base64::standard.encode_to(span<char>(at + head.size(), n), proof.as_span());   // expect: K6
        return crypto::secret_text(std::move(out));
    }
    crypto::secret_bytes k6_line_ct(std::string_view head, const crypto::secret_bytes& proof) {
        return net::detail::base64_secret_line(head, proof.as_span(), "\r\n");
    }

    // ---- a parameter K1's vocabulary names: src/net/detail/secret_base64.h:51 ----------------------------------------
    string k6_named(span<const byte> secret) {
        return encoding::base64::standard.encode(secret);   // expect: K6
    }
    void k6_named_ct(char* out, span<const byte> secret) {
        net::detail::encode_base64_secret(out, secret);
    }

    // ---- a secret<N>'s bytes, through hex's static form ---------------------------------------------------------------
    string k6_seed_hex(const crypto::secret<32>& seed) {
        return encoding::hex::encode(seed.bytes());   // expect: K6
    }
    void k6_seed_hex_ct(char* out, const crypto::secret<32>& seed) {
        net::detail::encode_hex_secret(out, seed.bytes());
    }

    // ---- a frame buffer a secret form takes later: a constructor's argument and a copy into its storage --------------
    crypto::secret_text k6_later_text(span<const byte> raw) {
        char text[44];
        encoding::base64::standard.encode_to(span<char>(text, 44), raw.first(32));   // expect: K6
        return crypto::secret_text(std::string_view(text, 44));
    }
    crypto::secret_text k6_later_text_ct(span<const byte> raw) {
        char text[44];
        net::detail::encode_base64_secret(text, raw.first(32));
        return crypto::secret_text(std::string_view(text, 44));
    }
    crypto::secret_bytes k6_later_copy(std::string_view text) {
        std::array<byte, 33> raw{};
        auto n = encoding::base64::standard.decode_to(span<byte>(raw), text);   // expect: K6
        crypto::secret_bytes key(n ? *n : 0);
        sgcl::detail::copy_bytes(key.as_span().data(), raw.data(), key.size());
        return key;
    }

    // ---- bytes the random source filled, coded into a plain string: src/net/oauth2/oauth2.cpp:78,
    // http/csrf.cpp:242, http/csp.cpp:50 ------------------------------------------------------------------------------
    string k6_token() {
        byte raw[32];
        crypto::random::fill(span<byte>(raw, sizeof raw));
        return encoding::base64::raw_url.encode(span<const byte>(raw, sizeof raw));   // expect: K6
    }
    string k6_token_ct() {
        byte raw[32];
        crypto::random::fill(span<byte>(raw, sizeof raw));
        return net::detail::base64url_text(raw);
    }
    string k6_nonce() {
        byte raw[16];
        crypto::random::fill(span<byte>(raw, 16));
        char text[24];
        encoding::base64::standard.encode_to(span<char>(text, 24), span<const byte>(raw, 16));   // expect: K6
        return string(std::string_view(text, 24));
    }

    // ---- the same in a lambda, read with its function: src/net/oidc/oidc.cpp:43 -------------------------------------
    struct K6Pair {
        string state, nonce;
    };
    K6Pair k6_state() {
        auto one = [] {
            byte raw[16];
            crypto::random::fill(span<byte>(raw, sizeof raw));
            return encoding::base64::raw_url.encode(span<const byte>(raw, sizeof raw));   // expect: K6
        };
        K6Pair out;
        out.state = one();
        out.nonce = one();
        return out;
    }

    // ---- a MAC under a secret key: a call's result may carry the key's bytes (undecided): src/net/http/csrf.cpp:81 ---
    std::array<byte, 32> k6_sign(span<const byte> message, span<const byte> key);
    string k6_mac(const crypto::secret_bytes& key, span<const byte> message) {
        const std::array<byte, 32> mac = k6_sign(message, key.as_span());
        return encoding::base64::raw_url.encode(span<const byte>(mac.data(), mac.size()));   // expect: K6
    }

    // ---- a module's own coders -----------------------------------------------------------------------------------------
    namespace {
        // a table of its own, read at a value's index: src/net/http/detail/auth.cpp:72 (write_hex), :86
        void k6_write_hex(char* out, const byte* p, size_t n) {
            static constexpr char digits[] = "0123456789abcdef";
            for (size_t i = 0; i < n; ++i) {
                out[2 * i] = digits[uint8_t(p[i]) >> 4];
                out[2 * i + 1] = digits[uint8_t(p[i]) & 15];
            }
        }
        // a coder that branches on each character, named as one: src/net/imap/detail/words.h:27 and :74
        int k6_base64_value(unsigned char c) {
            if (c >= 'A' && c <= 'Z') {
                return c - 'A';
            }
            if (c >= 'a' && c <= 'z') {
                return c - 'a' + 26;
            }
            if (c >= '0' && c <= '9') {
                return c - '0' + 52;
            }
            return c == '+' ? 62 : c == '/' ? 63 : -1;
        }
        bool k6_decode_base64(std::string_view s, crypto::secret_bytes& out) {
            out = crypto::secret_bytes(s.size() / 4 * 3);
            size_t o = 0;
            uint32_t acc = 0;
            int bits = 0;
            for (unsigned char c : s) {
                const int v = k6_base64_value(c);
                if (v < 0) {
                    return false;
                }
                acc = acc << 6 | uint32_t(v);
                bits += 6;
                if (bits >= 8 && o < out.size()) {
                    bits -= 8;
                    out.as_span()[o++] = byte(acc >> bits);
                }
            }
            return true;
        }
        // a template's coder of a table: src/net/imap/detail/words.h:100 (encode_base64)
        struct K6Line {
            char text[256];
            size_t n = 0;
            void push_back(char c) {
                if (n < sizeof text) {
                    text[n++] = c;
                }
            }
        };
        template<class S>
        void k6_encode_base64(std::string_view s, S& out) {
            static constexpr char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
            for (unsigned char c : s) {
                out.push_back(alphabet[c & 63]);
            }
        }
        // a wrapper: a function handing its parameter to encoding's codec
        string k6_b64(span<const byte> data) {
            return encoding::base64::standard.encode(data);
        }
        // the module's own base32 object (src/net/nats/detail/protocol.h:112) and a Radix of its own
        // (src/net/detail/secret_base64.h:26 at the base)
        constexpr encoding::base32 K6Base32 = encoding::base32::standard.without_padding();
        constexpr encoding::detail::Radix<6> K6Radix {
            "base64", "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/", int('=')};
    }
    void k6_ha1(char* out, const crypto::secret<16>& ha1) {
        k6_write_hex(out, ha1.bytes().data(), 16);   // expect: K6
    }
    void k6_ha1_ct(char* out, const crypto::secret<16>& ha1) {
        net::detail::encode_hex_secret(out, ha1.bytes());
    }
    // src/net/imap/detail/session.h:680
    std::optional<crypto::secret_text> k6_response(std::string_view line) {
        crypto::secret_bytes decoded;
        if (!k6_decode_base64(line, decoded)) {   // expect: K6: named as a coder, undecided
            return std::nullopt;
        }
        return crypto::secret_text(std::move(decoded));
    }
    std::optional<crypto::secret_text> k6_response_ct(std::string_view line) {
        crypto::secret_bytes decoded;
        if (!net::detail::decode_base64_secret(line, decoded)) {
            return std::nullopt;
        }
        return crypto::secret_text(std::move(decoded));
    }
    // src/net/imap/client.cpp:1025
    size_t k6_initial(const crypto::secret_text& first) {
        K6Line line;
        k6_encode_base64(first.as_string_view(), line);   // expect: K6
        return line.n;
    }
    string k6_wrapped(const crypto::secret_bytes& key) {
        return k6_b64(key.as_span());   // expect: K6
    }
    // src/net/nats/detail/protocol.cpp:366
    std::optional<crypto::secret_bytes> k6_seed(std::string_view text) {
        crypto::secret_bytes raw(K6Base32.max_decoded_size(text.size()));
        auto n = K6Base32.decode_to(raw.as_span(), text);   // expect: K6
        if (!n || *n != 36) {
            return std::nullopt;
        }
        return raw;
    }
    std::optional<crypto::secret_bytes> k6_seed_ct(std::string_view text) {
        crypto::secret_bytes raw;
        if (!net::detail::decode_base32_secret(text, raw)) {
            return std::nullopt;
        }
        return raw;
    }
    // src/net/detail/secret_base64.h:35 at the base (decode_base64_secret over its Radix)
    bool k6_radix(std::string_view text, crypto::secret_bytes& out) {
        out = crypto::secret_bytes(K6Radix.max_decoded_size(text.size()));
        auto n = encoding::detail::decode_into(K6Radix, text.data(), text.size(),   // expect: K6
                                               reinterpret_cast<uint8_t*>(out.as_span().data()), out.size());
        return n.has_value();
    }

    // ---- the stream form: an encoder's write ---------------------------------------------------------------------------
    bool k6_stream(const io::writer& w, const crypto::secret_bytes& key) {
        auto e = encoding::base64::standard.encoder_to(w);
        auto n = e.write(key.as_span());   // expect: K6
        auto closed = e.close();
        return n.has_value() && closed.has_value();
    }

    // ---- none: a coder given no secret, a size query on a secret ---------------------------------------------------------
    string k6_public(span<const byte> public_key) {
        return encoding::base32::standard.encode(public_key);
    }
    size_t k6_size(const crypto::secret_bytes& key) {
        return encoding::base64::standard.encoded_size(key.size()) + encoding::hex::encoded_size(key.size());
    }
    // an escape of text reads hex digits under a branch on the character it codes, for some characters only: no
    // coder of K6 (src/net/url.cpp's url_escape, src/crypto/otp.cpp's percent encoding)
    namespace {
        void k6_percent(std::string_view s, K6Line& out) {
            static constexpr char digits[] = "0123456789ABCDEF";
            for (unsigned char c : s) {
                if (c >= 'a' && c <= 'z') {
                    out.push_back(char(c));
                } else {
                    out.push_back('%');
                    out.push_back(digits[c >> 4]);
                    out.push_back(digits[c & 15]);
                }
            }
        }
        // the same escape with a guard that leaves before the digits are read: src/net/url.cpp's url_escape
        void k6_escape_char(K6Line& out, unsigned char c) {
            if (c >= 'a' && c <= 'z') {
                out.push_back(char(c));
                return;
            }
            static constexpr char Digits[] = "0123456789ABCDEF";
            out.push_back('%');
            out.push_back(Digits[c >> 4]);
            out.push_back(Digits[c & 15]);
        }
        // a function whose value is no text hands the coder its parameter itself: a wrapper all the same
        bool k6_check(span<const byte> data, std::string_view want) {
            const string got = encoding::base64::standard.encode(data);
            return got.as_string_view() == want;
        }
        // one that hands the coder a value computed from its parameter (a MAC, a hash, an assembled request) is
        // none: src/net/http/client.cpp's send_request, webhook's verify_with
        bool k6_check_mac(span<const byte> message, std::string_view want) {
            const std::array<byte, 32> mac = k6_sign(message, message);
            const string got = encoding::base64::standard.encode(span<const byte>(mac.data(), mac.size()));
            return got.as_string_view() == want;
        }
    }
    void k6_escaped(const crypto::secret_text& password, K6Line& out) {
        k6_percent(password.as_string_view(), out);
        for (char c : password.as_string_view()) {
            k6_escape_char(out, static_cast<unsigned char>(c));
        }
    }
    bool k6_handed_on(const crypto::secret_bytes& key, std::string_view want) {
        return k6_check(key.as_span(), want);   // expect: K6
    }
    bool k6_handed_computed(const crypto::secret_bytes& key, std::string_view want) {
        return k6_check_mac(key.as_span(), want);
    }
    // a function of another value that hands its parameter on to a wrapper, not to a coder itself: a whole operation
    // handing on a request (src/net/http/client.cpp's round_trip and send_request), none
    namespace {
        bool k6_send(span<const byte> request, std::string_view want) {
            return k6_check(request, want);
        }
    }
    bool k6_sent_on(const crypto::secret_bytes& key, std::string_view want) {
        return k6_send(key.as_span(), want);
    }
    // a wrapper whose coder sees one of its parameters, the secret going to another: the call is weighed by the
    // argument the coder sees (src/crypto/pkcs8.cpp's decrypt_traditional: the DEK-Info's hex, not the password), none
    namespace {
        string k6_iv_text(span<const byte> iv, span<const byte> password) {
            return password.empty() ? string() : encoding::hex::encode(iv);
        }
    }
    string k6_iv_of(span<const byte> iv, const crypto::secret_bytes& password) {
        return k6_iv_text(iv, password.as_span());
    }
    // sixteen bytes compared, not characters: no alphabet (src/net/ping.cpp's ping_quoted_echo, an IPv6 address)
    namespace {
        bool k6_same16(const uint8_t* p) {
            static constexpr std::array<uint8_t, 16> want{};
            bool same = true;
            for (size_t i = 0; i < 16; ++i) {
                same &= p[i] == want[size_t(p[i]) & 15];
            }
            return same;
        }
    }
    bool k6_compared(const crypto::secret<16>& key) {
        return k6_same16(reinterpret_cast<const uint8_t*>(key.bytes().data()));
    }

    // ---- a dump of every byte through hex digits under a name that says no coder: src/net/tls/detail/schedule.h:109
    // (log_key: an unconditional loop, no escape), and its overload handing on a member of its parameter (:132) ------
    namespace {
        void k6_log_line(void (*sink)(std::string_view), const uint8_t* secret, size_t n) {
            static constexpr char Hex[] = "0123456789abcdef";
            char line[96];
            size_t at = 0;
            for (size_t i = 0; i < n && i < 48; ++i) {
                line[at++] = Hex[secret[i] >> 4];
                line[at++] = Hex[secret[i] & 15];
            }
            sink(std::string_view(line, at));
        }
        struct K6Traffic {
            crypto::secret<32> key;
        };
        struct K6Schedule {
            K6Traffic client;
        };
        void k6_log(void (*sink)(std::string_view), const K6Traffic& s) {
            k6_log_line(sink, reinterpret_cast<const uint8_t*>(s.key.bytes().data()), 32);   // expect: K6
        }
    }
    void k6_logged(void (*sink)(std::string_view), const K6Schedule& schedule) {
        k6_log(sink, schedule.client);   // expect: K6
    }

    // ---- a test of the buffer is no branch on the element: the dump stays a table behind a null test before its loop
    // or around it; an escape written by index (its branch on `s[i]`) stays one -----------------------------------------
    namespace {
        void k6_log_guarded(void (*sink)(std::string_view), const uint8_t* secret, size_t n) {
            if (secret == nullptr) {
                return;
            }
            static constexpr char Hex[] = "0123456789abcdef";
            char line[96];
            size_t at = 0;
            for (size_t i = 0; i < n && i < 48; ++i) {
                line[at++] = Hex[secret[i] >> 4];
                line[at++] = Hex[secret[i] & 15];
            }
            sink(std::string_view(line, at));
        }
        void k6_log_under_if(void (*sink)(std::string_view), const uint8_t* secret, size_t n) {
            static constexpr char Hex[] = "0123456789abcdef";
            char line[96];
            size_t at = 0;
            if (secret) {
                for (size_t i = 0; i < n && i < 48; ++i) {
                    line[at++] = Hex[secret[i] >> 4];
                    line[at++] = Hex[secret[i] & 15];
                }
            }
            sink(std::string_view(line, at));
        }
        void k6_escape_by_index(std::string_view s, K6Line& out) {
            static constexpr char Digits[] = "0123456789abcdef";
            for (size_t i = 0; i < s.size(); ++i) {
                if (static_cast<unsigned char>(s[i]) < 0x20) {
                    out.push_back('\\');
                    out.push_back('x');
                    out.push_back(Digits[static_cast<unsigned char>(s[i]) >> 4]);
                    out.push_back(Digits[static_cast<unsigned char>(s[i]) & 15]);
                } else {
                    out.push_back(s[i]);
                }
            }
        }
    }
    void k6_guarded(void (*sink)(std::string_view), const crypto::secret<32>& key) {
        k6_log_guarded(sink, reinterpret_cast<const uint8_t*>(key.bytes().data()), 32);   // expect: K6
    }
    void k6_under_if(void (*sink)(std::string_view), const crypto::secret<32>& key) {
        k6_log_under_if(sink, reinterpret_cast<const uint8_t*>(key.bytes().data()), 32);   // expect: K6
    }
    void k6_escaped_by_index(const crypto::secret_text& password, K6Line& out) {
        k6_escape_by_index(password.as_string_view(), out);
    }

    // ---- plain text decoded into a secret form: the destination is the secret (the fourth kind) ------------------------
    crypto::secret_bytes k6_into(std::string_view text) {
        auto d = encoding::base64::standard.decode(text);   // expect: K6
        if (!d) {
            return crypto::secret_bytes();
        }
        crypto::secret_bytes key(d->size());
        sgcl::detail::copy_bytes(key.as_span().data(), d->data(), key.size());
        return key;
    }
    std::vector<byte> k6_into_plain(std::string_view text) {
        auto d = encoding::base64::standard.decode(text);
        if (!d) {
            return {};
        }
        return std::vector<byte>(d->begin(), d->end());
    }

    // ---- the marks: one naming K6 covers its row; one of another code does not -------------------------------------------
    string k6_sent() {
        byte raw[16];
        crypto::random::fill(span<byte>(raw, sizeof raw));
        // rules-lint: ok K6: a nonce of the protocol, sent in clear (a fixture)
        return encoding::base64::standard.encode(span<const byte>(raw, sizeof raw));   // expect: K6/marked
    }
    void k6_other_mark(char* out, const crypto::secret<16>& ha1) {
        std::memcpy(out, ha1.bytes().data(), size_t(ha1.bytes()[0])), k6_write_hex(out, ha1.bytes().data(), 16);   // rules-lint: ok B1: a mark of another code (a fixture). expect: B1/marked, K6
    }
}
