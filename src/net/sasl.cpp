//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/sasl.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/function.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/crypto/x509.h>
#include <sgcl/encoding/base64.h>
#include <sgcl/io/error.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/error.h>

#include <sgcl/net/sasl.h>
#include <sgcl/crypto/sha512.h>
#include <sgcl/crypto/sha256.h>
#include <sgcl/crypto/secure_zero.h>
#include <sgcl/crypto/hmac.h>
#include <sgcl/crypto/constant_time.h>
#include <sgcl/crypto/pbkdf2.h>
#include <sgcl/crypto/random.h>
#include <sgcl/crypto/sha1.h>
#include <sgcl/txt/normalize.h>
#include <sgcl/net/tls.h>
#include <sgcl/core/detail/bytes.h>
#include <src/net/detail/secret_base64.h>
#include <src/net/sasl_state.h>
#include <array>
#include <cstring>

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace sgcl::inline v1::net::sasl {
    namespace detail {
        vector<byte> hmac_of(scram_hash h, span<const byte> key, span<const byte> data) {
            if (h == scram_hash::sha1) {
                auto d = crypto::hmac<crypto::sha1>::of(data, key);
                return vector<byte>(d.begin(), d.end());
            }
            auto d = crypto::hmac<crypto::sha256>::of(data, key);
            return vector<byte>(d.begin(), d.end());
        }

        crypto::secret_bytes salted_password(scram_hash h, std::string_view password, span<const byte> salt, uint32_t iterations) {
            crypto::secret_bytes out(hash_size(h));
            const span<const byte> pw(reinterpret_cast<const byte*>(password.data()), password.size());
            if (h == scram_hash::sha1) {
                crypto::pbkdf2<crypto::sha1>::derive_to(out.as_span(), pw, salt, iterations);
            } else {
                crypto::pbkdf2<crypto::sha256>::derive_to(out.as_span(), pw, salt, iterations);
            }
            return out;
        }

        // HMAC and H of a key or a key's input written straight into wiping
        // storage (a secret_bytes of hash_size): ClientKey, StoredKey,
        // ServerKey and ClientSignature, which with the proof on the wire
        // gives ClientKey; the digest's own copy on the stack zeroed
        template<class D>
        void digest_into(D d, span<byte> out) noexcept {
            sgcl::detail::copy_bytes(out.data(), d.data(), d.size());
            crypto::detail::secure_zero_object(d);
        }

        crypto::secret_bytes hmac_secret(scram_hash h, span<const byte> key, span<const byte> data) {
            crypto::secret_bytes out(hash_size(h));
            if (h == scram_hash::sha1) {
                digest_into(crypto::hmac<crypto::sha1>::of(data, key), out);
            } else {
                digest_into(crypto::hmac<crypto::sha256>::of(data, key), out);
            }
            return out;
        }

        crypto::secret_bytes hash_secret(scram_hash h, span<const byte> data) {
            crypto::secret_bytes out(hash_size(h));
            if (h == scram_hash::sha1) {
                crypto::sha1 x;
                x.update(data);
                digest_into(x.digest(), out);
            } else {
                crypto::sha256 x;
                x.update(data);
                digest_into(x.digest(), out);
            }
            return out;
        }

        // base64 of a key decoded straight into wiping storage, through the
        // constant-time coder (DESIGN 1582): exactly `size` bytes, else
        // nothing
        optional<crypto::secret_bytes> unb64_secret(std::string_view s, size_t size) {
            crypto::secret_bytes out;
            if (!net::detail::decode_base64_secret(s, out) || out.size() != size) {
                return nullopt;
            }
            return out;
        }

        // What a step of an exchange close() ended answers
        io::error scram_closed() {
            return io::error(io::errc::closed, "SCRAM", string("the exchange is closed"));
        }

        // SASLprep's result taken into wiping storage, its own string zeroed:
        // the one place a prepared password lies in a std::string is inside
        // saslprep, for the call
        optional<crypto::secret_text> prepared_secret(std::string_view password) {
            auto p = saslprep(password);
            if (!p) {
                return nullopt;
            }
            crypto::secret_text out{std::string_view(*p)};
            crypto::detail::secure_zero(p->data(), p->size());
            return out;
        }

        optional<vector<byte>> unb64(std::string_view s) {
            auto r = encoding::base64::standard.decode(s);   // read where it lies: decode takes a view (DESIGN 970)
            if (!r) {
                return nullopt;
            }
            return *r;
        }

        bool code_points(std::string_view s, std::u32string& out) {
            for (size_t i = 0; i < s.size();) {
                uint8_t c = uint8_t(s[i]);
                char32_t cp;
                size_t n;
                if (c < 0x80) {
                    cp = c;
                    n = 1;
                } else if ((c & 0xE0) == 0xC0) {
                    cp = c & 0x1F;
                    n = 2;
                } else if ((c & 0xF0) == 0xE0) {
                    cp = c & 0x0F;
                    n = 3;
                } else if ((c & 0xF8) == 0xF0) {
                    cp = c & 0x07;
                    n = 4;
                } else {
                    return false;
                }
                if (i + n > s.size()) {
                    return false;
                }
                for (size_t k = 1; k < n; ++k) {
                    uint8_t d = uint8_t(s[i + k]);
                    if ((d & 0xC0) != 0x80) {
                        return false;
                    }
                    cp = cp << 6 | (d & 0x3F);
                }
                if ((n == 2 && cp < 0x80) || (n == 3 && cp < 0x800) || (n == 4 && (cp < 0x10000 || cp > 0x10FFFF)) || (cp >= 0xD800 && cp <= 0xDFFF)) {
                    return false;
                }
                out.push_back(cp);
                i += n;
            }
            return true;
        }

        void put_utf8(std::string& out, char32_t c) {
            if (c < 0x80) {
                out += char(c);
            } else if (c < 0x800) {
                out += char(0xC0 | (c >> 6));
                out += char(0x80 | (c & 0x3F));
            } else if (c < 0x10000) {
                out += char(0xE0 | (c >> 12));
                out += char(0x80 | ((c >> 6) & 0x3F));
                out += char(0x80 | (c & 0x3F));
            } else {
                out += char(0xF0 | (c >> 18));
                out += char(0x80 | ((c >> 12) & 0x3F));
                out += char(0x80 | ((c >> 6) & 0x3F));
                out += char(0x80 | (c & 0x3F));
            }
        }

        optional<std::string> saslprep(std::string_view s) {
            bool ascii = true;
            for (char c : s) {
                if (uint8_t(c) >= 0x80) {
                    ascii = false;
                    break;
                }
            }
            if (ascii) {
                for (char c : s) {
                    if (uint8_t(c) < 0x20 || c == 0x7F) {
                        return nullopt;
                    }
                }
                return std::string(s);
            }
            std::u32string cps;
            if (!code_points(s, cps)) {
                return nullopt;
            }
            std::string mapped;
            for (char32_t c : cps) {
                if (mapped_to_nothing(c)) {
                    continue;
                }
                put_utf8(mapped, non_ascii_space(c) ? char32_t(' ') : c);
            }
            string n = txt::normalize(string(std::string_view(mapped)), txt::nfkc);
            std::u32string out;
            if (!code_points(n.as_string_view(), out)) {
                return nullopt;
            }
            for (char32_t c : out) {
                if (prohibited(c) || non_ascii_space(c)) {
                    return nullopt;
                }
            }
            return std::string(n.as_string_view());
        }

        std::string escape_name(std::string_view s) {
            std::string out;
            for (char c : s) {
                if (c == '=') {
                    out += "=3D";
                } else if (c == ',') {
                    out += "=2C";
                } else {
                    out += c;
                }
            }
            return out;
        }

        optional<std::string_view> attribute(std::string_view msg, char name) noexcept {
            size_t at = 0;
            while (at <= msg.size()) {
                size_t c = msg.find(',', at);
                std::string_view a = msg.substr(at, c == std::string_view::npos ? std::string_view::npos : c - at);
                if (a.size() >= 2 && a[0] == name && a[1] == '=') {
                    return a.substr(2);
                }
                if (c == std::string_view::npos) {
                    break;
                }
                at = c + 1;
            }
            return nullopt;
        }

        span<const byte> unknown_user_key() {
            static const std::array<uint8_t, 32> key = [] {
                std::array<uint8_t, 32> k{};
                crypto::random::fill(span<byte>(reinterpret_cast<byte*>(k.data()), k.size()));
                return k;
            }();
            return span<const byte>(reinterpret_cast<const byte*>(key.data()), key.size());
        }

        std::string make_nonce() {
            uint8_t r[24];
            crypto::random::fill(span<byte>(reinterpret_cast<byte*>(r), sizeof r));
            // rules-lint: ok K6: the nonce, sent in clear
            std::string n = std::string(encoding::base64::standard.encode(span<const byte>(reinterpret_cast<const byte*>(r), sizeof r)).as_string_view());
            crypto::detail::secure_zero(r, sizeof r);
            return n;
        }
    }

    auto scram_credentials::derive(string_view password, scram_hash h, const vector<byte>& salt, uint32_t iterations) -> scram_credentials {
        auto p = detail::prepared_secret(password);
        if (!p) {
            throw invalid_argument("sgcl::net::sasl::scram_credentials::derive: a password SASLprep refuses");
        }
        if (iterations == 0) {
            throw invalid_argument("sgcl::net::sasl::scram_credentials::derive: no iteration");
        }
        scram_credentials c;
        c.hash = h;
        c.salt = salt;
        c.iterations = iterations;
        crypto::secret_bytes sp = detail::salted_password(h, p->as_string_view(), span<const byte>(salt.data(), salt.size()), iterations);
        p->clear();
        const crypto::secret_bytes ck = detail::hmac_secret(h, sp, detail::text_bytes("Client Key"));
        c.stored_key = detail::hash_secret(h, ck);
        c.server_key = detail::hmac_secret(h, sp, detail::text_bytes("Server Key"));
        return c;
    }

    auto scram_credentials::parse(string_view text) noexcept -> expected<scram_credentials, io::error> {
        std::string_view v = text;
        // the error never holds the text: its StoredKey and ServerKey
        // are secrets, and an error's message goes to logs
        auto bad = [] {
            return unexpected(net::detail::net_error(errc::sasl_failed, "parse SCRAM credentials", string("a text not of RFC 5803's form")));
        };
        scram_credentials c;
        size_t d1 = v.find('$');
        if (d1 == std::string_view::npos) {
            return bad();
        }
        std::string_view mech = v.substr(0, d1);
        if (mech == "SCRAM-SHA-1") {
            c.hash = scram_hash::sha1;
        } else if (mech == "SCRAM-SHA-256") {
            c.hash = scram_hash::sha256;
        } else {
            return bad();
        }
        size_t colon1 = v.find(':', d1);
        size_t d2 = v.find('$', d1 + 1);
        if (colon1 == std::string_view::npos || d2 == std::string_view::npos || colon1 > d2) {
            return bad();
        }
        std::string_view it = v.substr(d1 + 1, colon1 - d1 - 1);
        uint64_t n = 0;
        if (it.empty() || it.size() > 10) {
            return bad();
        }
        for (char ch : it) {
            if (ch < '0' || ch > '9') {
                return bad();
            }
            n = n * 10 + uint64_t(ch - '0');
        }
        if (n == 0 || n > 0xFFFFFFFFu) {
            return bad();
        }
        c.iterations = uint32_t(n);
        auto salt = detail::unb64(v.substr(colon1 + 1, d2 - colon1 - 1));
        size_t colon2 = v.find(':', d2);
        if (!salt || salt->empty() || colon2 == std::string_view::npos) {
            return bad();
        }
        const size_t hs = detail::hash_size(c.hash);
        auto sk = detail::unb64_secret(v.substr(d2 + 1, colon2 - d2 - 1), hs);   // the keys decoded into wiping storage
        auto vk = detail::unb64_secret(v.substr(colon2 + 1), hs);
        if (!sk || !vk) {
            return bad();
        }
        c.salt = std::move(*salt);
        c.stored_key = std::move(*sk);
        c.server_key = std::move(*vk);
        return c;
    }

    scram_client::scram_client(scram_hash h, string_view user, string_view password, const options& o)
    : _s(make_tracked<detail::ScramClientState>()) {
        _s->hash = h;
        auto u = detail::saslprep(user);
        auto p = detail::prepared_secret(password);
        _s->bad_name = !u || !p || u->empty();
        _s->user = detail::escape_name(u ? *u : std::string(user));
        if (p) {
            _s->password = std::move(*p);
        }
        _s->authzid = detail::escape_name(o.authzid.as_string_view());
        _s->binding = o.binding;
        _s->binding_data = o.binding_data;
        _s->server_plus = o.supports_binding;
        _s->nonce = o.nonce.empty() ? detail::make_nonce() : std::string(o.nonce.as_string_view());
        _s->max_iterations = o.max_iterations;
        if (_s->binding != channel_binding::none) {
            _s->gs2 = std::string("p=") + detail::binding_name(_s->binding) + ",";
        } else {
            _s->gs2 = _s->server_plus ? "y," : "n,";
        }
        if (!_s->authzid.empty()) {
            _s->gs2 += "a=" + _s->authzid;
        }
        _s->gs2 += ",";
        _s->first_bare = "n=" + _s->user + ",r=" + _s->nonce;
    }

    auto scram_client::mechanism() const noexcept -> string {
        return scram_mechanism(_s->hash, _s->binding != channel_binding::none);
    }

    auto scram_client::first() const -> string {
        return string(std::string_view(_s->gs2 + _s->first_bare));
    }

    auto scram_client::final(string_view server_first) -> expected<crypto::secret_text, io::error> {
        auto& s = *_s;
        if (s.closed) {
            return unexpected(detail::scram_closed());
        }
        if (s.stage != 0) {
            return unexpected(detail::sasl_error("final() out of its turn"));
        }
        // the password's work ends with this step, whatever it answers:
        // dropped (zeroed) on every way out, a refusal's included (RULES
        // 3.17), as the server's final() drops its keys
        struct DropPassword {
            detail::ScramClientState& s;

            ~DropPassword() {
                s.password.clear();
            }
        };
        const DropPassword drop{s};
        s.stage = 3;
        if (s.bad_name) {
            return unexpected(detail::sasl_error("a user or password SASLprep refuses"));
        }
        std::string_view sf = server_first;
        if (sf.starts_with("m=")) {
            return unexpected(detail::sasl_error("the server asks for an extension"));
        }
        if (auto e = detail::attribute(sf, 'e')) {
            return unexpected(detail::sasl_error("the server refused: " + std::string(*e)));
        }
        auto r = detail::attribute(sf, 'r');
        auto salt64 = detail::attribute(sf, 's');
        auto it = detail::attribute(sf, 'i');
        if (!sf.starts_with("r=") || !r || !salt64 || !it) {
            return unexpected(detail::sasl_error("a server-first message without r, s and i"));
        }
        if (!r->starts_with(s.nonce) || r->size() == s.nonce.size() || !detail::nonce_valid(*r)) {
            return unexpected(detail::sasl_error("the server's nonce does not extend the client's"));
        }
        auto salt = detail::unb64(*salt64);
        if (!salt || salt->empty()) {
            return unexpected(detail::sasl_error("a salt that is not base64"));
        }
        uint64_t n = 0;
        if (it->empty() || it->size() > 10) {
            return unexpected(detail::sasl_error("an iteration count that is not one"));
        }
        for (char c : *it) {
            if (c < '0' || c > '9') {
                return unexpected(detail::sasl_error("an iteration count that is not one"));
            }
            n = n * 10 + uint64_t(c - '0');
        }
        if (n == 0 || n > 0xFFFFFFFFu) {
            return unexpected(detail::sasl_error("an iteration count that is not one"));
        }
        if (n > s.max_iterations) {
            return unexpected(detail::sasl_error("the server asks for " + std::to_string(n) + " iterations, past the limit of " + std::to_string(s.max_iterations)));
        }
        std::string cbind = s.gs2;
        for (byte b : s.binding_data) {
            cbind += char(b);
        }
        std::string without_proof = "c=" + detail::b64(std::string_view(cbind)) + ",r=" + std::string(*r);
        std::string auth = s.first_bare + "," + std::string(sf) + "," + without_proof;
        crypto::secret_bytes sp = detail::salted_password(s.hash, s.password.as_string_view(), span<const byte>(salt->data(), salt->size()), uint32_t(n));
        s.password.clear();   // the password's work is done: the proof needs the salted password alone
        // ClientKey, StoredKey, ClientSignature and ServerKey in wiping
        // storage of the call (RULES 3.17): the proof, ClientKey XOR
        // ClientSignature, goes on the wire, and either one with it gives
        // the other
        const crypto::secret_bytes ck = detail::hmac_secret(s.hash, sp, detail::text_bytes("Client Key"));
        const crypto::secret_bytes stored = detail::hash_secret(s.hash, ck);
        const crypto::secret_bytes csig = detail::hmac_secret(s.hash, stored, detail::text_bytes(auth));
        const span<const byte> k = ck.as_span(), g = csig.as_span();
        crypto::secret_bytes proof(k.size());
        {
            const span<byte> p = proof;
            for (size_t i = 0; i < k.size(); ++i) {
                p[i] = k[i] ^ g[i];
            }
        }
        const crypto::secret_bytes sk = detail::hmac_secret(s.hash, sp, detail::text_bytes("Server Key"));
        s.server_signature = detail::hmac_of(s.hash, sk, detail::text_bytes(auth));
        s.stage = 1;
        // the message without the proof, ",p=" and the proof's base64 written
        // once, at the final size, into wiping storage handed to the result:
        // no plain copy of the message or the proof on the way (RULES 3.17)
        const size_t n64 = net::detail::base64_secret_size(proof.size());
        crypto::secret_bytes message(without_proof.size() + 3 + n64);
        char* at = reinterpret_cast<char*>(message.as_span().data());
        sgcl::detail::copy_bytes(at, without_proof.data(), without_proof.size());
        std::memcpy(at + without_proof.size(), ",p=", 3);
        (void)net::detail::encode_base64_secret(at + without_proof.size() + 3, proof.as_span());   // the constant-time coder (DESIGN 1582)
        return crypto::secret_text(std::move(message));
    }

    auto scram_client::verify(string_view server_final) -> expected<void, io::error> {
        auto& s = *_s;
        if (s.closed) {
            return unexpected(detail::scram_closed());
        }
        if (s.stage != 1) {
            return unexpected(detail::sasl_error("verify() out of its turn"));
        }
        s.stage = 3;
        std::string_view v = server_final;
        if (auto e = detail::attribute(v, 'e')) {
            return unexpected(detail::sasl_error("the server refused: " + std::string(*e)));
        }
        auto sig64 = detail::attribute(v, 'v');
        if (!sig64) {
            return unexpected(detail::sasl_error("a server-final message without v"));
        }
        auto sig = detail::unb64(*sig64);
        if (!sig || !crypto::constant_time::equal(span<const byte>(sig->data(), sig->size()), span<const byte>(s.server_signature.data(), s.server_signature.size()))) {
            return unexpected(detail::sasl_error("the server's signature does not verify: it does not know the password"));
        }
        s.stage = 2;
        return {};
    }

    bool scram_client::verified() const noexcept {
        return _s->stage == 2;
    }

    void scram_client::close() noexcept {
        detail::ScramClientState& s = *_s;
        s.password.clear();   // zeroed now
        s.closed = true;
    }

    namespace detail {
        constinit std::atomic<void (*)(const ScramClientState*)> scram_end_test_hook{nullptr};

        void scram_end(const scram_client& c) noexcept {
            if (tracked_ptr<ScramClientState> s = c._s.if_alive()) {   // null for a state that dies in this sweep: its destructor zeroes it
                s->password.clear();
                if (auto hook = scram_end_test_hook.load(std::memory_order_acquire)) {
                    hook(s.get());
                }
            }
        }

        constinit std::atomic<void (*)(const ScramServerState*)> scram_server_test_hook{nullptr};

        // The end of a server's step: the hook told what the state holds
        struct ServerStepEnd {
            const ScramServerState& s;

            ~ServerStepEnd() {
                if (auto hook = scram_server_test_hook.load(std::memory_order_acquire)) {
                    hook(&s);
                }
            }
        };

        void scram_end(const scram_server& srv) noexcept {
            if (tracked_ptr<ScramServerState> s = srv._s.if_alive()) {   // null for a state that dies in this sweep: its destructor zeroes the keys
                s->keys.reset();
                s->stage = 3;
                if (auto hook = scram_server_test_hook.load(std::memory_order_acquire)) {
                    hook(s.get());
                }
            }
        }

        expected<scram_client, io::error> client_for(const net::connection& c, const ScramPick& p, const string& user, std::string_view password) {
            scram_client::options o;
            if (p.plus) {
                auto d = channel_binding_data(c, channel_binding::tls_exporter);
                if (!d) {
                    return unexpected(d.error());
                }
                o.binding = channel_binding::tls_exporter;
                o.binding_data = std::move(*d);
            } else {
                // "y" over TLS when the server offered no -PLUS (a downgrade it
                // can see); "n" when it did and the program chose to bind none
                o.supports_binding = net::tls::state_of(c).has_value() && !p.plus_offered;
            }
            return scram_client(p.hash, user, password, o);
        }
    }

    auto scram_server::first(string_view client_first) -> expected<string, io::error> {
        auto& s = *_s;
        const detail::ServerStepEnd told{s};
        if (s.closed) {
            return unexpected(detail::scram_closed());
        }
        if (s.stage != 0) {
            return unexpected(detail::sasl_error("first() out of its turn"));
        }
        s.stage = 3;
        std::string_view m = client_first;
        // gs2-cbind-flag "," [authzid] ","
        size_t c1 = m.find(',');
        if (c1 == std::string_view::npos) {
            return unexpected(detail::sasl_error("a client-first message without its GS2 header"));
        }
        size_t c2 = m.find(',', c1 + 1);
        if (c2 == std::string_view::npos) {
            return unexpected(detail::sasl_error("a client-first message without its GS2 header"));
        }
        std::string_view flag = m.substr(0, c1);
        std::string_view az = m.substr(c1 + 1, c2 - c1 - 1);
        if (flag == "n") {
        } else if (flag == "y") {
            if (s.plus_offered) {
                return unexpected(detail::sasl_error("a client that saw no -PLUS where one was offered: a downgrade"));
            }
        } else if (flag == "p=tls-exporter") {
            if (s.tls_exporter.empty()) {
                return unexpected(detail::sasl_error("tls-exporter asked for, and this channel has none"));
            }
        } else if (flag == "p=tls-server-end-point") {
            if (s.tls_server_end_point.empty()) {
                return unexpected(detail::sasl_error("tls-server-end-point asked for, and this channel has none"));
            }
        } else {
            return unexpected(detail::sasl_error("a channel binding not supported"));
        }
        if (!az.empty()) {
            if (!az.starts_with("a=")) {
                return unexpected(detail::sasl_error("an authzid that is not a="));
            }
            auto a = detail::unescape_name(az.substr(2));
            if (!a) {
                return unexpected(detail::sasl_error("an authzid badly escaped"));
            }
            s.authzid = string(std::string_view(*a));
        }
        s.gs2 = std::string(m.substr(0, c2 + 1));
        std::string_view bare = m.substr(c2 + 1);
        if (bare.starts_with("m=")) {
            return unexpected(detail::sasl_error("an extension the server does not take"));
        }
        auto n = detail::attribute(bare, 'n');
        auto r = detail::attribute(bare, 'r');
        if (!bare.starts_with("n=") || !n || !r || !detail::nonce_valid(*r)) {
            return unexpected(detail::sasl_error("a client-first message without n and r"));
        }
        auto user = detail::unescape_name(*n);
        if (!user || user->empty()) {
            return unexpected(detail::sasl_error("a user name empty or badly escaped"));   // saslname is 1*char (RFC 5802 §7)
        }
        s.user = string(std::string_view(*user));
        s.client_first_bare = std::string(bare);
        s.full_nonce = std::string(*r) + s.nonce;
        optional<scram_credentials> creds = s.lookup ? s.lookup(s.user) : nullopt;   // on this frame: its keys move into the state's plain block
        // credentials of another hash, or built field by field (a row of
        // a database) without the hash's sizes, a salt or an iteration:
        // the user taken as unknown, as final() reads the hash's size of
        // each key (net-mail-cloud 12)
        const size_t hs = detail::hash_size(s.hash);
        if (creds && (creds->hash != s.hash || creds->stored_key.size() != hs || creds->server_key.size() != hs || creds->salt.empty() ||
                      creds->iterations == 0)) {
            creds.reset();
        }
        if (creds) {
            s.salt = std::move(creds->salt);
            s.iterations = creds->iterations;
            s.keys = std::make_unique<detail::ScramServerKeys>(detail::ScramServerKeys{std::move(creds->stored_key), std::move(creds->server_key)});
        } else {
            // a user not known: credentials of a salt of its name, that no proof matches
            s.unknown_user = true;
            vector<byte> mac = detail::hmac_of(s.hash, detail::unknown_user_key(), detail::text_bytes(s.user.as_string_view()));   // the same salt every time
            s.salt = vector<byte>(mac.begin(), mac.begin() + 16);
            s.iterations = 4096;
            s.keys = std::make_unique<detail::ScramServerKeys>(detail::ScramServerKeys{crypto::secret_bytes(hs), crypto::secret_bytes(hs)});
        }
        s.server_first = "r=" + s.full_nonce + ",s=" + detail::b64(s.salt) + ",i=" + std::to_string(s.iterations);
        s.stage = 1;
        return string(std::string_view(s.server_first));
    }

    auto scram_server::final(string_view client_final) -> expected<string, io::error> {
        auto& s = *_s;
        // the keys' work ends with this step, whatever it answers: dropped
        // (zeroed) on every way out, before the hook is told
        struct DropKeys {
            detail::ScramServerState& s;

            ~DropKeys() {
                s.keys.reset();
            }
        };
        const detail::ServerStepEnd told{s};
        const DropKeys drop{s};
        if (s.closed) {
            return unexpected(detail::scram_closed());
        }
        if (s.stage != 1) {
            return unexpected(detail::sasl_error("final() out of its turn"));
        }
        s.stage = 3;
        auto refuse = [](const char* e) {
            return unexpected(net::detail::net_error(errc::sasl_failed, "SCRAM", string(std::string("e=") + e)));
        };
        std::string_view m = client_final;
        auto c = detail::attribute(m, 'c');
        auto r = detail::attribute(m, 'r');
        size_t pat = m.rfind(",p=");
        if (!m.starts_with("c=") || !c || !r || pat == std::string_view::npos) {
            return refuse("other-error");
        }
        if (*r != s.full_nonce) {
            return refuse("other-error");
        }
        std::string expect = s.gs2;
        const vector<byte>* data = nullptr;
        if (s.gs2.starts_with("p=tls-exporter")) {
            data = &s.tls_exporter;
        } else if (s.gs2.starts_with("p=tls-server-end-point")) {
            data = &s.tls_server_end_point;
        }
        if (data) {
            for (byte b : *data) {
                expect += char(b);
            }
        }
        auto cb = detail::unb64(*c);
        if (!cb || !crypto::constant_time::equal(span<const byte>(cb->data(), cb->size()), detail::text_bytes(expect))) {
            return refuse("channel-bindings-dont-match");
        }
        // the proof decoded into wiping storage (with a StoredKey it gives
        // the ClientKey; RULES 3.17): exactly the hash's size, else refused
        const size_t hs = detail::hash_size(s.hash);
        auto proof = detail::unb64_secret(m.substr(pat + 3), hs);
        if (!proof) {
            return refuse("invalid-proof");
        }
        std::string auth = s.client_first_bare + "," + s.server_first + "," + std::string(m.substr(0, pat));
        // ClientSignature, the ClientKey it gives with the proof, and its
        // hash (StoredKey when the proof is the user's) in wiping storage
        const crypto::secret_bytes csig = detail::hmac_secret(s.hash, s.keys->stored, detail::text_bytes(auth));
        crypto::secret_bytes ck(hs);
        {
            const span<byte> k = ck;
            const span<const byte> g = csig.as_span(), p = proof->as_span();
            for (size_t i = 0; i < hs; ++i) {
                k[i] = p[i] ^ g[i];
            }
        }
        const crypto::secret_bytes stored = detail::hash_secret(s.hash, ck);
        const bool ok = crypto::constant_time::equal(stored.as_span(), s.keys->stored.as_span());
        if (!ok || s.unknown_user) {
            return refuse("invalid-proof");
        }
        vector<byte> ssig = detail::hmac_of(s.hash, s.keys->server, detail::text_bytes(auth));
        s.stage = 2;
        // rules-lint: ok K6: the server's signature, sent
        return string(std::string_view("v=" + detail::b64(ssig)));
    }

    void scram_server::close() noexcept {
        detail::ScramServerState& s = *_s;
        s.keys.reset();   // their secret_bytes zero them
        s.closed = true;
        s.stage = 3;
    }

    auto scram_server::user() const noexcept -> string {
        return _s->user;
    }

    auto scram_server::authzid() const noexcept -> string {
        return _s->authzid;
    }

    bool scram_server::authenticated() const noexcept {
        return _s->stage == 2;
    }

    auto scram_server::_state(scram_hash h, function<optional<scram_credentials>(const string&)> lookup, const options& o) -> tracked_ptr<detail::ScramServerState> {
        tracked_ptr<detail::ScramServerState> s = make_tracked<detail::ScramServerState>();
        s->hash = h;
        s->lookup = std::move(lookup);
        s->tls_exporter = o.tls_exporter;
        s->tls_server_end_point = o.tls_server_end_point;
        s->plus_offered = o.plus_offered;
        s->nonce = o.nonce.empty() ? detail::make_nonce() : std::string(o.nonce.as_string_view());
        return s;
    }
}

namespace sgcl::inline v1::net::sasl {
    namespace detail {
        vector<byte> hash_of(scram_hash h, span<const byte> data) {
            if (h == scram_hash::sha1) {
                crypto::sha1 x;
                x.update(data);
                auto d = x.digest();
                return vector<byte>(d.begin(), d.end());
            }
            crypto::sha256 x;
            x.update(data);
            auto d = x.digest();
            return vector<byte>(d.begin(), d.end());
        }

        optional<std::string> unescape_name(std::string_view s) {
            std::string out;
            for (size_t i = 0; i < s.size(); ++i) {
                if (s[i] == ',') {
                    return nullopt;
                }
                if (s[i] == '=') {
                    if (s.substr(i, 3) == "=3D") {
                        out += '=';
                    } else if (s.substr(i, 3) == "=2C") {
                        out += ',';
                    } else {
                        return nullopt;
                    }
                    i += 2;
                    continue;
                }
                out += s[i];
            }
            return out;
        }
    }

    expected<vector<byte>, io::error> channel_binding_data(const net::connection& c, channel_binding kind) {
        if (kind == channel_binding::tls_exporter) {
            // the export is a secret_bytes, zeroed as it goes; the binding
            // data, sent in the client's final message, a copy of it
            auto e = net::tls::export_keying_material(c, "EXPORTER-Channel-Binding", span<const byte>(), 32);
            if (!e) {
                return unexpected(e.error());
            }
            const span<const byte> bytes = e->as_span();
            return vector<byte>(bytes.begin(), bytes.end());
        }
        if (kind == channel_binding::tls_server_end_point) {
            vector<byte> der = net::tls::detail::server_leaf_der(c);
            if (der.empty()) {
                return unexpected(io::error(std::make_error_code(std::errc::invalid_argument), "channel binding", string("no server certificate")));
            }
            auto cert = crypto::x509::certificate::parse(span<const byte>(der.data(), der.size()));
            using sa = crypto::x509::signature_algorithm;
            sa alg = cert ? cert->signature_algorithm() : sa::unknown;
            if (alg == sa::sha384_with_rsa || alg == sa::sha384_with_rsa_pss || alg == sa::ecdsa_with_sha384) {
                crypto::sha384 h;
                h.update(span<const byte>(der.data(), der.size()));
                auto d = h.digest();
                return vector<byte>(d.begin(), d.end());
            }
            if (alg == sa::sha512_with_rsa || alg == sa::sha512_with_rsa_pss || alg == sa::ecdsa_with_sha512) {
                crypto::sha512 h;
                h.update(span<const byte>(der.data(), der.size()));
                auto d = h.digest();
                return vector<byte>(d.begin(), d.end());
            }
            crypto::sha256 h;
            h.update(span<const byte>(der.data(), der.size()));
            auto d = h.digest();
            return vector<byte>(d.begin(), d.end());
        }
        return vector<byte>();
    }

    auto scram_credentials::derive(string_view password, scram_hash h, uint32_t iterations) -> scram_credentials {
        vector<byte> salt(16);
        crypto::random::fill(span<byte>(salt.data(), salt.size()));
        return derive(password, h, salt, iterations);
    }

    auto scram_credentials::to_string() const -> crypto::secret_text {
        // sized once and written straight into the secret's storage: the
        // keys' base64 never in a string (RULES 3.17)
        std::string head(scram_mechanism(hash, false).as_string_view());   // the mechanism, the count and the salt: no secret
        head += '$';
        head += std::to_string(iterations);
        head += ':';
        head += detail::b64(salt);
        head += '$';
        const size_t n = head.size() + net::detail::base64_secret_size(stored_key.size()) + 1 + net::detail::base64_secret_size(server_key.size());
        crypto::secret_bytes out(n);
        const span<byte> w = out;
        char* at = reinterpret_cast<char*>(w.data());
        sgcl::detail::copy_bytes(at, head.data(), head.size());
        at += head.size();
        at += net::detail::encode_base64_secret(at, stored_key.as_span());   // the keys through the constant-time coder (DESIGN 1582)
        *at++ = ':';
        at += net::detail::encode_base64_secret(at, server_key.as_span());
        out.resize(size_t(at - reinterpret_cast<char*>(w.data())));
        return crypto::secret_text(std::move(out));
    }

    namespace detail {
        scram_server server_for(const net::connection& c, scram_hash h, bool plus_offered, function<optional<scram_credentials>(const string&)> lookup) {
            scram_server::options o;
            if (net::tls::state_of(c)) {
                if (auto d = channel_binding_data(c, channel_binding::tls_exporter)) {
                    o.tls_exporter = std::move(*d);
                }
                if (auto d = channel_binding_data(c, channel_binding::tls_server_end_point)) {
                    o.tls_server_end_point = std::move(*d);
                }
            }
            o.plus_offered = plus_offered;
            return scram_server(h, std::move(lookup), o);
        }
    }
}
