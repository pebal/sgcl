//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/crypto/age.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/array.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/handle_word.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/age.h>
#include <sgcl/crypto/chacha20_poly1305.h>
#include <sgcl/crypto/detail/bytes.h>
#include <sgcl/crypto/ed25519.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/hash_id.h>
#include <sgcl/crypto/random.h>
#include <sgcl/crypto/rsa.h>
#include <sgcl/crypto/scrypt.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/crypto/secure_zero.h>
#include <sgcl/crypto/sha512.h>
#include <sgcl/crypto/x25519.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/error.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/writer.h>
#include <src/crypto/age_state.h>
#include <sgcl/core/detail/lent.h>   // read()'s buffer
#include <sgcl/io/detail/tables.h>   // make_reader_table, make_writer_table
#include <src/crypto/detail/age_format.h>
#include <src/crypto/detail/secret_digest.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::crypto::age {
    namespace detail {
        void ssh_string(Bytes& out, const unsigned char* p, size_t n) {
            for (int i = 3; i >= 0; --i) {
                out.push_back((unsigned char)(n >> (8 * i)));
            }
            out.insert(out.end(), p, p + n);
        }

        void ssh_mpint(Bytes& out, const unsigned char* p, size_t n) {
            while (n != 0 && *p == 0) {
                ++p;
                --n;
            }
            Bytes v;
            if (n != 0 && (*p & 0x80)) {
                v.push_back(0);
            }
            v.insert(v.end(), p, p + n);
            ssh_string(out, v.data(), v.size());
        }

        bool WireReader::string(const unsigned char*& s, size_t& len) noexcept {
            if (n < 4) {
                return false;
            }
            len = size_t(p[0]) << 24 | size_t(p[1]) << 16 | size_t(p[2]) << 8 | p[3];
            if (len > n - 4) {
                return false;
            }
            s = p + 4;
            p += 4 + len;
            n -= 4 + len;
            return true;
        }

        Bytes wrap(const secret_bytes& key, const unsigned char* file_key) {
            chacha20_poly1305 aead(key.as_span());
            const unsigned char nonce[12] = {};
            Bytes body(32);
            aead.seal_to(span<byte>(reinterpret_cast<byte*>(body.data()), 32), view(nonce, 12), view(file_key, 16));
            return body;
        }

        bool unwrap(const secret_bytes& key, const Bytes& body, unsigned char* file_key) {
            if (body.size() != 32) {
                return false;
            }
            chacha20_poly1305 aead(key.as_span());
            const unsigned char nonce[12] = {};
            return aead.open_to(span<byte>(reinterpret_cast<byte*>(file_key), 16), view(nonce, 12), view(body.data(), 32)).has_value();
        }

        bool all_zero(const unsigned char* p, size_t n) noexcept {
            unsigned char x = 0;
            for (size_t i = 0; i < n; ++i) {
                x |= p[i];
            }
            return x == 0;
        }

        int work_factor(std::string_view s) noexcept {
            if (s.empty() || s.size() > 2 || s[0] == '0') {
                return -1;
            }
            int v = 0;
            for (char c : s) {
                if (c < '0' || c > '9') {
                    return -1;
                }
                v = v * 10 + (c - '0');
            }
            return v >= 1 && v <= 30 ? v : -1;
        }

        secret_bytes scrypt_key(span<const byte> passphrase, const unsigned char* salt, int factor) {
            unsigned char s[28 + 16];
            std::memcpy(s, scrypt_label.data(), 28);
            std::memcpy(s + 28, salt, 16);
            return scrypt::derive(passphrase, view(s, sizeof s), 32, {.cost = uint32_t(1) << factor, .block_size = 8, .parallelism = 1});
        }
    }

    recipient::recipient(_of_key, const ed25519::public_key& key)
    : _kind(kind::ssh_ed25519) {
        static constexpr char type[] = "ssh-ed25519";
        detail::ssh_string(_wire, reinterpret_cast<const unsigned char*>(type), 11);
        detail::ssh_string(_wire, reinterpret_cast<const unsigned char*>(key.bytes().data()), 32);
        detail::ed25519_to_x25519(reinterpret_cast<const unsigned char*>(key.bytes().data()), _key);
    }

    auto recipient::to_string() const -> string {
        if (_kind == kind::x25519) {
            return string(detail::bech32_encode("age", _key, 32, false));
        }
        const std::string type = _kind == kind::ssh_ed25519 ? "ssh-ed25519" : "ssh-rsa";
        return string(type + " " + detail::base64(_wire.data(), _wire.size(), true));
    }

    expected<recipient, error> recipient::_parse(std::string_view t) {
        while (!t.empty() && (t.back() == '\n' || t.back() == '\r' || t.back() == ' ')) {
            t.remove_suffix(1);
        }
        while (!t.empty() && t.front() == ' ') {
            t.remove_prefix(1);
        }
        if (t.rfind("age1", 0) == 0 || t.rfind("AGE1", 0) == 0) {
            std::string hrp;
            detail::Bytes key;
            if (!detail::bech32_decode(t, hrp, key) || hrp != "age" || key.size() != 32) {
                return unexpected(error(errc::invalid_key, string("age: not an X25519 recipient (age1…)")));
            }
            auto pub = x25519::public_key::from_bytes(detail::view(key.data(), 32));
            if (!pub) {
                return unexpected(pub.error());
            }
            return recipient(*pub);
        }
        const size_t sp = t.find(' ');
        if (sp == std::string_view::npos) {
            return unexpected(error(errc::invalid_key, string("age: not a recipient (age1… or an ssh public key)")));
        }
        const std::string_view type = t.substr(0, sp);
        std::string_view b64 = t.substr(sp + 1);
        b64 = b64.substr(0, b64.find(' '));
        detail::Bytes wire;
        if (!detail::unbase64(b64, wire, true)) {
            return unexpected(error(errc::invalid_key, string("age: an ssh public key that is not base64")));
        }
        detail::WireReader r{wire.data(), wire.size()};
        const unsigned char* s;
        size_t len;
        if (!r.string(s, len) || std::string_view(reinterpret_cast<const char*>(s), len) != type) {
            return unexpected(error(errc::invalid_key, string("age: an ssh public key whose type is not its line's")));
        }
        if (type == "ssh-ed25519") {
            if (!r.string(s, len) || len != 32 || r.n != 0) {
                return unexpected(error(errc::invalid_key, string("age: an ssh-ed25519 key of the wrong form")));
            }
            auto pub = ed25519::public_key::from_bytes(detail::view(s, 32));
            if (!pub) {
                return unexpected(pub.error());
            }
            return recipient(*pub);
        }
        if (type == "ssh-rsa") {
            const unsigned char *e, *n;
            size_t el, nl;
            if (!r.string(e, el) || !r.string(n, nl) || r.n != 0 || el > 8 || el == 0) {
                return unexpected(error(errc::invalid_key, string("age: an ssh-rsa key of the wrong form")));
            }
            uint64_t ev = 0;
            for (size_t i = 0; i < el; ++i) {
                ev = ev << 8 | e[i];
            }
            auto pub = rsa::public_key::from_modulus(detail::view(n, nl), ev);
            if (!pub) {
                return unexpected(pub.error());
            }
            return from_rsa(*pub);
        }
        return unexpected(error(errc::unsupported, string("age: a recipient of a type it does not take: ") + string(std::string(type))));
    }

    expected<recipient, error> recipient::from_rsa(const rsa::public_key& key) {
        if (key.bits() < 2048) {
            return unexpected(error(errc::unsupported, string("age: an ssh-rsa key of fewer than 2048 bits")));
        }
        recipient r;
        r._kind = kind::ssh_rsa;
        static constexpr char type[] = "ssh-rsa";
        detail::ssh_string(r._wire, reinterpret_cast<const unsigned char*>(type), 7);
        unsigned char e[8];
        const uint64_t ev = key.exponent();
        for (int i = 0; i < 8; ++i) {
            e[i] = (unsigned char)(ev >> (8 * (7 - i)));
        }
        detail::ssh_mpint(r._wire, e, 8);
        const auto n = key.modulus();
        detail::ssh_mpint(r._wire, reinterpret_cast<const unsigned char*>(n.data()), n.size());
        r._rsa = key;
        return r;
    }

    recipient recipient::_parse_or_throw(string_view text) {
        auto r = parse(text);
        if (!r) {
            throw invalid_argument("sgcl::crypto::age::recipient: " + std::string(r.error().message().as_string_view()));
        }
        return std::move(*r);
    }

    recipient recipient::_rsa_or_throw(const rsa::public_key& key) {
        auto r = from_rsa(key);
        if (!r) {
            throw invalid_argument("sgcl::crypto::age::recipient: an ssh-rsa key of fewer than 2048 bits");
        }
        return std::move(*r);
    }

    auto recipient::_stanza(const unsigned char* file_key) const -> detail::Stanza {
        detail::Stanza s;
        if (_kind == kind::ssh_rsa) {
            auto ct = _rsa->encrypt_oaep(hash_id::sha256, detail::view(file_key, 16), detail::view(detail::rsa_label));
            s.args = {"ssh-rsa", detail::ssh_tag(_wire)};
            s.body.assign(reinterpret_cast<const unsigned char*>(ct.data()), reinterpret_cast<const unsigned char*>(ct.data()) + ct.size());
            return s;
        }
        auto e = x25519::private_key::generate();
        const auto share = e.public_key();
        auto pub = x25519::public_key::from_bytes(detail::view(_key, 32));
        auto shared = e.shared_secret(*pub);
        unsigned char z[32] = {};   // a low-order key's zeros: the other side refuses it, as age's
        if (shared) {
            std::memcpy(z, shared->bytes().data(), 32);
        }
        unsigned char salt[64];
        std::memcpy(salt, share.bytes().data(), 32);
        std::memcpy(salt + 32, _key, 32);
        if (_kind == kind::ssh_ed25519) {
            auto tweak = detail::derive(_wire.data(), _wire.size(), nullptr, 0, detail::ed25519_label);
            unsigned char t[32];
            x25519::detail::scalarmult(t, reinterpret_cast<const unsigned char*>(tweak.as_span().data()), z);
            std::memcpy(z, t, 32);
            detail::secure_zero(t, sizeof t);
            // rules-lint: ok K6: the ephemeral share's public half, sent in the stanza
            s.args = {"ssh-ed25519", detail::ssh_tag(_wire), detail::base64(reinterpret_cast<const unsigned char*>(share.bytes().data()), 32)};
            s.body = detail::wrap(detail::derive(salt, 64, z, 32, detail::ed25519_label), file_key);
        } else {
            // rules-lint: ok K6: the ephemeral share's public half, sent in the stanza
            s.args = {"X25519", detail::base64(reinterpret_cast<const unsigned char*>(share.bytes().data()), 32)};
            s.body = detail::wrap(detail::derive(salt, 64, z, 32, detail::x25519_label), file_key);
        }
        detail::secure_zero(z, sizeof z);
        return s;
    }

    expected<identity, error> identity::parse(span<const byte> text) {
        std::string_view t(reinterpret_cast<const char*>(text.data()), text.size());
        while (!t.empty()) {
            const size_t nl = t.find('\n');
            std::string_view line = t.substr(0, nl);
            t = nl == std::string_view::npos ? std::string_view() : t.substr(nl + 1);
            while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) {
                line.remove_suffix(1);
            }
            if (line.empty() || line[0] == '#') {
                continue;
            }
            std::string hrp;
            detail::Bytes key;
            const bool ok = detail::bech32_decode(line, hrp, key) && hrp == "age-secret-key-" && key.size() == 32;
            expected<identity, error> r = unexpected(error(errc::invalid_key, string("age: not an X25519 identity (AGE-SECRET-KEY-1…)")));
            if (ok) {
                r = identity(x25519::private_key::from_bytes(detail::view(key.data(), 32)).value());
            }
            if (!key.empty()) {
                detail::secure_zero(key.data(), key.size());
            }
            return r;
        }
        return unexpected(error(errc::invalid_key, string("age: no identity in the text")));
    }

    auto identity::to_recipient() const -> recipient {
        if (_ed) {
            return recipient(_ed->public_key());
        }
        if (_rsa) {
            return recipient(_rsa->public_key());
        }
        return recipient(_x.public_key());
    }

    auto identity::to_secret_text() const -> secret_text {
        if (_kind != recipient::kind::x25519) {
            throw logic_error("sgcl::crypto::age::identity::to_secret_text: an SSH key has no age text");
        }
        auto k = _x.bytes();
        constexpr std::string_view hrp = "age-secret-key-";
        secret_bytes out(detail::bech32_size(hrp, 32));
        detail::bech32_encode_to(reinterpret_cast<char*>(out.as_span().data()), hrp, reinterpret_cast<const unsigned char*>(k.bytes().data()), 32, true);
        return secret_text(std::move(out));
    }

    auto identity::_scalar_of(const ed25519::private_key& key) -> x25519::private_key {
        // the seed in the hasher's buffer, its digest in the words: neither
        // left on the frame (DESIGN 1484)
        auto seed = key.seed();
        unsigned char h[sha512::digest_size];
        crypto::detail::of_secret<sha512>(seed.bytes(), h);
        auto x = x25519::private_key::from_bytes(span<const byte>(reinterpret_cast<const byte*>(h), 32)).value();
        detail::secure_zero(h, sizeof h);
        return x;
    }

    namespace detail {
        int Unwrapper::with_identity(const identity& id, const unsigned char* header, span<const StanzaAt> stanzas, unsigned char* file_key,
                                     error& why) {
            Bytes body;
            for (const auto& at : stanzas) {
                const StanzaView s(header, at);
                const std::string_view type = s[0];
                if (type == "scrypt") {
                    why = error(errc::authentication, string("age: the file is encrypted with a passphrase"));
                    return -1;
                }
                if (id._kind == recipient::kind::ssh_rsa && type == "ssh-rsa") {
                    if (s.size() != 2) {
                        why = malformed("age: an ssh-rsa stanza's arguments");
                        return -1;
                    }
                    const recipient me = id.to_recipient();
                    if (s[1] != ssh_tag(me._wire)) {
                        continue;
                    }
                    // decrypt_oaep_to takes a buffer of at least the key's largest
                    // message; the file key is copied out of it and it is
                    // cleared
                    s.body(body);
                    Bytes out(id._rsa->size());   // more than size() - 66
                    auto r = id._rsa->decrypt_oaep_to(span<byte>(reinterpret_cast<byte*>(out.data()), out.size()), hash_id::sha256,
                                                      view(body.data(), body.size()), view(rsa_label));
                    const bool got = r && *r == 16;
                    if (got) {
                        std::memcpy(file_key, out.data(), 16);
                    }
                    secure_zero(out.data(), out.size());
                    if (got) {
                        return 1;
                    }
                    continue;
                }
                const bool x = id._kind == recipient::kind::x25519 && type == "X25519";
                const bool ed = id._kind == recipient::kind::ssh_ed25519 && type == "ssh-ed25519";
                if (!x && !ed) {
                    continue;   // another recipient's, or grease
                }
                const size_t args = s.size();
                if (args != (x ? 2u : 3u) || s.body_size() != 32) {
                    why = malformed(x ? "age: an X25519 stanza's arguments or body" : "age: an ssh-ed25519 stanza's arguments or body");
                    return -1;
                }
                const recipient me = id.to_recipient();
                if (ed && s[1] != ssh_tag(me._wire)) {
                    continue;
                }
                Bytes share;
                if (!unbase64(s[args - 1], share) || share.size() != 32) {
                    why = malformed("age: a stanza's ephemeral share");
                    return -1;
                }
                auto peer = x25519::public_key::from_bytes(view(share.data(), 32));
                if (!peer) {
                    continue;
                }
                auto shared = id._x.shared_secret(*peer);
                if (!shared) {
                    continue;   // a low-order share: not for this identity
                }
                unsigned char z[32];
                std::memcpy(z, shared->bytes().data(), 32);
                if (ed) {
                    auto tweak = derive(me._wire.data(), me._wire.size(), nullptr, 0, ed25519_label);
                    unsigned char t[32];
                    x25519::detail::scalarmult(t, reinterpret_cast<const unsigned char*>(tweak.as_span().data()), z);
                    std::memcpy(z, t, 32);
                    secure_zero(t, sizeof t);
                }
                unsigned char salt[64];
                std::memcpy(salt, share.data(), 32);
                std::memcpy(salt + 32, me._key, 32);
                s.body(body);
                const bool ok = !all_zero(z, 32) && unwrap(derive(salt, 64, z, 32, ed ? ed25519_label : x25519_label), body, file_key);
                secure_zero(z, sizeof z);
                if (ok) {
                    return 1;
                }
            }
            return 0;
        }

        int Unwrapper::with_passphrase(span<const byte> passphrase, int max_factor, const unsigned char* header, span<const StanzaAt> stanzas,
                                       unsigned char* file_key, error& why) {
            for (const auto& at : stanzas) {
                const StanzaView s(header, at);
                if (s[0] != "scrypt") {
                    continue;
                }
                if (stanzas.size() != 1) {
                    why = malformed("age: an scrypt stanza beside others");
                    return -1;
                }
                Bytes salt;
                const size_t args = s.size();
                const int factor = args == 3 ? work_factor(s[2]) : -1;
                if (args != 3 || !unbase64(s[1], salt) || salt.size() != 16 || factor < 0 || s.body_size() != 32) {
                    why = malformed("age: an scrypt stanza's arguments or body");
                    return -1;
                }
                if (factor > max_factor) {
                    why = error(errc::unsupported, string("age: an scrypt work factor of " + std::to_string(factor) + ", past the most allowed, " +
                                                          std::to_string(max_factor) + " (max_work_factor)"));
                    return -1;
                }
                Bytes body;
                s.body(body);
                return unwrap(scrypt_key(passphrase, salt.data(), factor), body, file_key) ? 1 : 0;
            }
            why = error(errc::authentication, string("age: the file is not encrypted with a passphrase"));
            return -1;
        }

        Stanza passphrase_stanza(span<const byte> passphrase, int factor, const unsigned char* file_key) {
            if (factor < 1 || factor > 30) {
                throw invalid_argument("sgcl::crypto::age: an scrypt work factor outside 1..30");
            }
            unsigned char salt[16];
            random::fill(span<byte>(reinterpret_cast<byte*>(salt), 16));
            Stanza s;
            // rules-lint: ok K6: scrypt's salt, public in the stanza
            s.args = {"scrypt", base64(salt, 16), std::to_string(factor)};
            s.body = wrap(scrypt_key(passphrase, salt, factor), file_key);
            return s;
        }

        vector<byte> encrypt_all(span<const byte> plaintext, const std::vector<Stanza>& stanzas, NewFile& f, bool armored) {
            begin(f, stanzas);
            const size_t n = plaintext.size();
            const size_t chunks = n == 0 ? 1 : (n + chunk_size - 1) / chunk_size;
            const size_t head = f.header.size() + 16;
            const size_t total = head + n + chunks * tag_size;
            const auto key = payload_key(f.file_key, f.nonce);
            // sealed in place into the result (or, armored, into the bytes
            // the armor is made of)
            auto seal = [&](unsigned char* out) {
                sgcl::detail::copy_bytes(out, f.header.data(), f.header.size());
                std::memcpy(out + f.header.size(), f.nonce, 16);
                seal_payload(key, bytes(plaintext.data()), n, out + head);
            };
            if (armored) {
                Bytes raw(total);
                seal(raw.data());
                const std::string a = armor(raw.data(), raw.size());
                vector<byte> out;
                sgcl::detail::VectorOverwrite::resize(out, a.size());
                sgcl::detail::copy_bytes(out.data(), a.data(), a.size());
                return out;
            }
            vector<byte> out;
            sgcl::detail::VectorOverwrite::resize(out, total);
            seal(reinterpret_cast<unsigned char*>(out.data()));
            return out;
        }

        std::vector<Stanza> fitting(std::vector<Stanza> stanzas) {
            if (header_bytes(stanzas) > max_header) {
                throw invalid_argument("sgcl::crypto::age: a header past a mebibyte (too many recipients), which no reader takes");
            }
            return stanzas;
        }

        std::vector<Stanza> stanzas_of(const vector<recipient>& to, const unsigned char* file_key) {
            if (to.empty()) {
                throw invalid_argument("sgcl::crypto::age: no recipient");
            }
            std::vector<Stanza> s;
            for (const auto& r : to) {
                s.push_back(Unwrapper::stanza(r, file_key));
            }
            return s;
        }
    }

    vector<byte> encrypt_with_passphrase(span<const byte> plaintext, span<const byte> passphrase, const options& o) {
        detail::NewFile f;
        std::vector<detail::Stanza> s;
        s.push_back(detail::passphrase_stanza(passphrase, o.work_factor, f.file_key));
        return detail::encrypt_all(plaintext, s, f, o.armor);
    }

    // --- the writer: a handle on WriterState (DESIGN 866) ------------------------------------------

    namespace detail {
        void WriterState::start(NewFile& f, const std::vector<Stanza>& s) {
            begin(f, s);
            pending.reserve(f.header.size() + 16);
            stream_append(pending, reinterpret_cast<const unsigned char*>(f.header.data()), f.header.size());
            stream_append(pending, f.nonce, 16);
            sealer.emplace(payload_key(f.file_key, f.nonce));
        }

        auto WriterState::write(span<const byte> data) -> expected<size_t, io::error> {
            if (auto e = check("age write")) {
                return io::detail::fail(*e);
            }
            // in pieces of two chunks, each sealed and written before the
            // next: pending holds at most two sealed chunks (PieceRoom; the
            // header too before the first drain). Its block is reserved
            // exactly for what a piece seals when it does not fit, never
            // doubled: a piece of one chunk, then one of two, so a stream
            // makes it at most twice and keeps it for every later write,
            // whatever a write's length, until close (let_go_of_pending);
            // a write that seals nothing makes no block. A span is the
            // caller's only for the call, so out is done with pending when
            // its write returns
            constexpr size_t Piece = 2 * chunk_size;
            const unsigned char* p = bytes(data.data());
            size_t left = data.size();
            do {
                const size_t take = left < Piece ? left : Piece;
                const size_t room = pending.size() + sealer->sealed_by(take) * (chunk_size + tag_size);
                if (room > pending.capacity()) {
                    pending.reserve(room);   // exact: push finds its room and does not double
                }
                sealer->push(p, take, pending);
                if (auto e = drain()) {
                    return io::detail::fail(*e);
                }
                p += take;
                left -= take;
            } while (left != 0);
            return data.size();
        }

        auto WriterState::async_write(slice<const byte> data) noexcept -> async::task<expected<size_t, io::error>> {
            return co_write(tracked_ptr<WriterState>(this), std::move(data));   // held by a tracked_ptr: a handle's state
        }

        auto WriterState::close() -> expected<void, io::error> {
            if (failed) {
                closed = true;
                return io::detail::fail(*failed);   // out's first error, again
            }
            if (closed) {
                return {};
            }
            closed = true;
            sealer->finish(pending);
            sealer.reset();   // the payload key let go of: the stream's work ends here
            if (auto e = drain()) {
                return io::detail::fail(*e);
            }
            return {};
        }

        auto WriterState::async_close() noexcept -> async::task<expected<void, io::error>> {
            return co_close(tracked_ptr<WriterState>(this));
        }

        auto WriterState::co_write(tracked_ptr<WriterState> s, slice<const byte> data) noexcept -> async::task<expected<size_t, io::error>> {
            if (auto e = s->check("age write")) {
                co_return io::detail::fail(*e);
            }
            s->sealer->push(bytes(data.data()), data.size(), s->pending);
            if (auto e = co_await co_drain(s)) {
                co_return io::detail::fail(*e);
            }
            co_return data.size();
        }

        auto WriterState::co_close(tracked_ptr<WriterState> s) noexcept -> async::task<expected<void, io::error>> {
            if (s->failed) {
                s->closed = true;
                co_return io::detail::fail(*s->failed);   // out's first error, again
            }
            if (s->closed) {
                co_return expected<void, io::error>();
            }
            s->closed = true;
            s->sealer->finish(s->pending);
            s->sealer.reset();
            if (auto e = co_await co_drain(s)) {
                co_return io::detail::fail(*e);
            }
            co_return expected<void, io::error>();
        }

        auto WriterState::drain() -> optional<io::error> {
            if (pending.empty()) {
                return nullopt;
            }
            auto r = out.write(span<const byte>(pending.data(), pending.size()));
            if (!r) {
                fail(r.error());   // kept, the sealer let go of, pending freed
                return r.error();
            }
            let_go_of_pending();
            return nullopt;
        }

        auto WriterState::co_drain(tracked_ptr<WriterState> s) noexcept -> async::task<optional<io::error>> {
            if (s->pending.empty()) {
                co_return nullopt;
            }
            // the sealed bytes handed over whole, no copy: the write's slice
            // holds them across the wait, pending starts again empty
            StreamBytes chunk;
            chunk.swap(s->pending);
            auto r = co_await s->out.async_write(chunk);
            if (!r) {
                s->fail(r.error());   // kept, the sealer let go of
                co_return r.error();
            }
            co_return nullopt;
        }

        // The state of a new writer over out, its header and key from f and s
        tracked_ptr<WriterState> new_writer(const io::writer& out, NewFile& f, const std::vector<Stanza>& s) {
            tracked_ptr<WriterState> w = make_tracked<WriterState>(out);   // held before any call on it (RULES 3.3)
            w->start(f, s);
            return w;
        }
    }

    writer::writer(const io::writer& out, const vector<recipient>& to) {
        (void)io::detail::kept(out, "crypto::age::writer", "writer");
        detail::NewFile f;
        _s = detail::new_writer(out, f, detail::fitting(detail::stanzas_of(to, f.file_key)));
    }

    writer::writer(const io::writer& out, const recipient& to)
    : writer(out, vector<recipient>{to}) {
    }

    writer writer::with_passphrase(const io::writer& out, span<const byte> passphrase, int work_factor) {
        (void)io::detail::kept(out, "crypto::age::writer", "writer");   // before the passphrase's work
        detail::NewFile f;
        std::vector<detail::Stanza> s;
        s.push_back(detail::passphrase_stanza(passphrase, work_factor, f.file_key));
        return writer(sgcl::detail::FromWord{}, detail::new_writer(out, f, s));
    }

    auto writer::write(span<const byte> data) const -> expected<size_t, io::error> {
        return io::detail::held(_s, "crypto::age::writer")->write(data);
    }

    auto writer::async_write(slice<const byte> data) const -> async::task<expected<size_t, io::error>> {
        return detail::WriterState::co_write(io::detail::held(_s, "crypto::age::writer"), std::move(data));   // at the call, before the task
    }

    auto writer::close() const -> expected<void, io::error> {
        return io::detail::held(_s, "crypto::age::writer")->close();
    }

    auto writer::async_close() const -> async::task<expected<void, io::error>> {
        return detail::WriterState::co_close(io::detail::held(_s, "crypto::age::writer"));
    }

    auto writer::last_error() const -> const optional<io::error>& {
        return io::detail::held(_s, "crypto::age::writer")->failed;
    }

    // --- the reader: a handle on ReaderState (DESIGN 866) ------------------------------------------

    namespace detail {
        auto ReaderState::read(span<byte> out) -> expected<size_t, io::error> {
            for (;;) {
                if (closed) {
                    return io::detail::fail(io::error(io::errc::closed, "age read"));
                }
                if (size_t n = hand_out(out)) {
                    return n;
                }
                if (failed) {
                    drop_buffers();
                    return io::detail::fail(io_error(*failed, "age read"));
                }
                if (source_failed) {
                    drop_buffers();
                    return io::detail::fail(*source_failed);
                }
                if (ended) {
                    drop_buffers();
                    return 0;
                }
                if (out.empty()) {
                    return 0;
                }
                // a chunk at a time into the thread's lent buffer (RULES 3.6:
                // a working buffer of one synchronous call); its bytes are
                // plain memory reserved, never read before in.read wrote them
                sgcl::detail::Lent<sgcl::detail::ScratchVector<byte>> into;
                into->reserve(chunk_size + tag_size);
                auto r = in.read(span<byte>(into->data(), chunk_size + tag_size));
                if (!r) {
                    fail_source(r.error());   // kept, the secrets let go of: the loop's top answers it
                    continue;
                }
                if (*r == 0) {
                    finish();
                } else {
                    feed(bytes(into->data()), *r);
                }
            }
        }

        auto ReaderState::async_read(slice<byte> out) noexcept -> async::task<expected<size_t, io::error>> {
            return co_read(tracked_ptr<ReaderState>(this), std::move(out));   // held by a tracked_ptr: a handle's state
        }

        auto ReaderState::co_read(tracked_ptr<ReaderState> s, slice<byte> out) noexcept -> async::task<expected<size_t, io::error>> {
            for (;;) {
                if (s->closed) {
                    co_return io::detail::fail(io::error(io::errc::closed, "age read"));
                }
                if (size_t n = s->hand_out(out)) {
                    co_return n;
                }
                if (s->failed) {
                    s->drop_buffers();
                    co_return io::detail::fail(io_error(*s->failed, "age read"));
                }
                if (s->source_failed) {
                    s->drop_buffers();
                    co_return io::detail::fail(*s->source_failed);
                }
                if (s->ended) {
                    s->drop_buffers();
                    co_return 0;
                }
                if (out.empty()) {
                    co_return 0;
                }
                if (!s->block) {
                    s->block = make_tracked<array<byte, AsyncBlock>>();   // the stream's first async read
                }
                slice<byte> into(s->block, s->block->data(), s->block->size());   // the state's block: the slice holds it across the wait
                auto r = co_await s->in.async_read(into);
                if (s->closed) {
                    continue;   // closed while the read waited: what came is not fed, the loop's top answers
                }
                if (!r) {
                    s->fail_source(r.error());   // kept, the secrets let go of: the loop's top answers it
                    continue;
                }
                if (*r == 0) {
                    s->finish();
                } else {
                    s->feed(bytes(into.data()), *r);
                }
            }
        }
    }

    // the reader's close (DESIGN 871): the work ended by the program
    namespace detail {
        auto ReaderState::close() noexcept -> expected<void, io::error> {
            if (!closed) {
                closed = true;
                let_go();
                drop_all_buffers();
            }
            return {};
        }

        auto ReaderState::async_close() noexcept -> async::task<expected<void, io::error>> {
            return co_close(tracked_ptr<ReaderState>(this));   // held by a tracked_ptr: a handle's state
        }

        auto ReaderState::co_close(tracked_ptr<ReaderState> s) noexcept -> async::task<expected<void, io::error>> {
            co_return s->close();
        }
    }

    reader::reader(const io::reader& in, const identity& id)
    : _s(make_tracked<detail::ReaderState>(io::detail::kept(in, "crypto::age::reader", "reader"))) {
        _s->id.emplace(id.clone());
    }

    reader reader::with_passphrase(const io::reader& in, span<const byte> passphrase, int max_work_factor) {
        tracked_ptr<detail::ReaderState> s = make_tracked<detail::ReaderState>(io::detail::kept(in, "crypto::age::reader", "reader"));
        secret_bytes p(passphrase.size());
        if (passphrase.size() != 0) {
            sgcl::detail::copy_bytes(p.as_span().data(), passphrase.data(), passphrase.size());
        }
        s->passphrase.emplace(std::move(p));
        s->max_work_factor = max_work_factor;
        return reader(sgcl::detail::FromWord{}, s);
    }

    auto reader::read(span<byte> out) const -> expected<size_t, io::error> {
        return io::detail::held(_s, "crypto::age::reader")->read(out);
    }

    auto reader::async_read(slice<byte> out) const -> async::task<expected<size_t, io::error>> {
        return detail::ReaderState::co_read(io::detail::held(_s, "crypto::age::reader"), std::move(out));   // at the call, before the task
    }

    auto reader::close() const -> expected<void, io::error> {
        return io::detail::held(_s, "crypto::age::reader")->close();
    }

    auto reader::async_close() const -> async::task<expected<void, io::error>> {
        return detail::ReaderState::co_close(io::detail::held(_s, "crypto::age::reader"));
    }
}

namespace sgcl::inline v1::io::detail {
    template<>
    const WriterTable& writer_table<crypto::age::detail::WriterState>() noexcept {
        return make_writer_table<crypto::age::detail::WriterState>();
    }

    template<>
    const ReaderTable& reader_table<crypto::age::detail::ReaderState>() noexcept {
        return make_reader_table<crypto::age::detail::ReaderState>();
    }
}

namespace sgcl::inline v1::crypto::age {
    vector<byte> encrypt(span<const byte> plaintext, const vector<recipient>& to, const options& o) {
        detail::NewFile f;
        return detail::encrypt_all(plaintext, detail::fitting(detail::stanzas_of(to, f.file_key)), f, o.armor);
    }

    vector<byte> encrypt(span<const byte> plaintext, const recipient& to, const options& o) {
        return encrypt(plaintext, vector<recipient>{to}, o);
    }

    expected<vector<byte>, error> decrypt(span<const byte> file, const identity& id) {
        return detail::decrypt_all(file, [&](const unsigned char* header, span<const detail::StanzaAt> s, unsigned char* key, error& why) {
            return detail::Unwrapper::with_identity(id, header, s, key, why);
        });
    }

    expected<vector<byte>, error> decrypt_with_passphrase(span<const byte> file, span<const byte> passphrase, int max_work_factor) {
        return detail::decrypt_all(file, [&](const unsigned char* header, span<const detail::StanzaAt> s, unsigned char* key, error& why) {
            return detail::Unwrapper::with_passphrase(passphrase, max_work_factor, header, s, key, why);
        });
    }
}

namespace sgcl::inline v1::crypto::age {
    identity::identity(_of_key, rsa::private_key key)
    : _x(x25519::private_key::generate()), _rsa(std::move(key)), _kind(recipient::kind::ssh_rsa) {
        if (_rsa->bits() < 2048) {
            throw invalid_argument("sgcl::crypto::age::identity: an ssh-rsa key of fewer than 2048 bits");
        }
    }
}

namespace sgcl::inline v1::crypto::age {
    identity identity::clone() const {
        if (_ed) {
            return identity(_ed->clone());
        }
        if (_rsa) {
            return identity(_rsa->clone());
        }
        return identity(_x.clone());
    }
}

namespace sgcl::inline v1::crypto::age {
    recipient::recipient(string_view text)
    : recipient(_parse_or_throw(text)) {
    }

    recipient::recipient(_of_key, const x25519::public_key& key) noexcept
    : _kind(kind::x25519) {
        std::memcpy(_key, key.bytes().data(), 32);
    }

    recipient::recipient(_of_key, const rsa::public_key& key)
    : recipient(_rsa_or_throw(key)) {
    }
}
