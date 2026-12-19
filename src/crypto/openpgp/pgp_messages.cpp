//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// OpenPGP messages (sgcl/crypto/openpgp.h), written from RFC 9580: PKESK
// (§5.1) and SKESK (§5.3), SEIPD v2 (§5.13.2) and, read only, v1 (§5.13.1),
// literal data (§5.9), one-pass signatures (§5.4), the message grammar
// (§10.3), the cleartext signature framework (§7), and the forms of them
// over streams.
#include <src/crypto/detail/ct_text.h>
#include <src/crypto/openpgp/pgp.h>
#include <src/crypto/openpgp/hook.h>

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/constant_time.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/hkdf.h>
#include <sgcl/crypto/openpgp.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/crypto/secure_zero.h>
#include <sgcl/encoding/base64.h>
#include <sgcl/crypto/kw.h>
#include <sgcl/crypto/p256.h>
#include <sgcl/crypto/p384.h>
#include <sgcl/crypto/p521.h>
#include <sgcl/crypto/random.h>
#include <sgcl/crypto/sha256.h>
#include <sgcl/crypto/sha512.h>
#include <sgcl/crypto/x25519.h>
#include <sgcl/crypto/x448.h>
#include <sgcl/io/error.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/writer.h>
#include <sgcl/time/datetime.h>
#include <sgcl/time/zone.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace sgcl::inline v1::crypto::openpgp::detail {
    namespace {
        constinit std::atomic<Decompress> installed{nullptr};
    }

    void set_decompress(Decompress f) noexcept {
        installed.store(f, std::memory_order_release);
    }

    Decompress decompress() noexcept {
        return installed.load(std::memory_order_acquire);
    }

    namespace {
        constexpr U8 chunk_octet = 10;                 // chunks of 2^16 bytes written
        constexpr size_t max_depth = 8;                // packets inside packets
        constexpr size_t max_session_packets = 4096;   // PKESKs and SKESKs before the data

        error malformed(const std::string& what) {
            return error(errc::malformed, string("OpenPGP: " + what));
        }

        error unsupported(const std::string& what) {
            return error(errc::unsupported, string("OpenPGP: " + what));
        }

        span<const byte> view(const U8* p, size_t n) noexcept {
            return span<const byte>(reinterpret_cast<const byte*>(p), n);
        }

        span<byte> view_mut(U8* p, size_t n) noexcept {
            return span<byte>(reinterpret_cast<byte*>(p), n);
        }

        void be64(U8* p, uint64_t v) noexcept {
            for (int i = 0; i < 8; ++i) {
                p[i] = U8(v >> (56 - 8 * i));
            }
        }

        string fp_text(span<const U8> b) {
            static const char digits[] = "0123456789ABCDEF";
            std::string s;
            for (U8 c : b) {
                s += digits[c >> 4];
                s += digits[c & 15];
            }
            return string(s);
        }

        vector<byte> managed(const Bytes& b) {
            return vector<byte>(reinterpret_cast<const byte*>(b.data()), reinterpret_cast<const byte*>(b.data()) + b.size());
        }

        vector<byte> managed(const std::string& s) {
            return vector<byte>(reinterpret_cast<const byte*>(s.data()), reinterpret_cast<const byte*>(s.data()) + s.size());
        }

        // --- the signing key of a secret key ------------------------------------------

        struct Signer {
            const PublicKey* key = nullptr;
            const secret_bytes* secret = nullptr;
        };

        Signer signer_of(const KeyData& k) {
            const uint32_t now = now_s();
            if (k.d.revoked.revoked) {
                throw std::invalid_argument("sgcl::crypto::openpgp: the key is revoked");
            }
            if ((k.d.primary.flags & flag::sign) && k.primary.present && k.d.primary.key.version == 6 && alive(k.d, k.d.primary, now)) {
                return Signer{&k.d.primary.key, &k.primary.material};
            }
            for (size_t i = 0; i < k.d.subkeys.size(); ++i) {
                const auto& c = k.d.subkeys[i];
                if ((c.flags & flag::sign) && k.subkeys[i].present && c.key.version == 6 && !c.revoked.revoked && alive(k.d, c, now)) {
                    return Signer{&c.key, &k.subkeys[i].material};
                }
            }
            throw std::invalid_argument("sgcl::crypto::openpgp: the key has no v6 signing key that is valid now");
        }

        // --- literal data and one-pass signatures --------------------------------------

        void literal_head(Bytes& out, const string& name) {
            const size_t n = name.size() > 255 ? 255 : name.size();
            out.push_back('b');
            out.push_back(U8(n));
            out.insert(out.end(), reinterpret_cast<const U8*>(name.data()), reinterpret_cast<const U8*>(name.data()) + n);
            out.insert(out.end(), 4, 0);   // no date: none leaked
        }

        Bytes one_pass(const Signer& s, U8 type, const Bytes& salt) {
            Bytes b;
            Writer w{b};
            w.put(6);
            w.put(type);
            w.put(hash::sha512);
            w.put(s.key->algorithm);
            w.put(U8(salt.size()));
            w.put(salt);
            w.put(s.key->fingerprint);
            w.put(1);   // not nested: the last one-pass signature
            return b;
        }

        // A signature of the data as a binary document, with this salt
        Bytes data_signature(const Signer& s, U8 type, const U8* data, size_t n, const Bytes& salt) {
            Bytes h = base_subpackets(*s.key, now_s());
            return sign_v6(*s.key, *s.secret, type, h, {}, [&](Hasher& hh) { hh.update(data, n); }, &salt);
        }

        // --- SEIPD v2 (§5.13.2) -----------------------------------------------------

        struct Seipd2Keys {
            secret_bytes key;
            U8 iv[16] = {};
            size_t iv_size = 0;
            U8 info[5] = {};
        };

        Seipd2Keys seipd2_keys(const secret_bytes& session, U8 c, U8 mode, U8 chunk, const U8* salt) {
            Seipd2Keys k;
            const size_t ks = key_size_of(c), ns = nonce_size_of(mode);
            k.info[0] = 0xd2;
            k.info[1] = 2;
            k.info[2] = c;
            k.info[3] = mode;
            k.info[4] = chunk;
            k.iv_size = ns - 8;
            secret_bytes out(ks + ns - 8);
            hkdf<sha256>::derive_to(view_mut(ptr(out), out.size()), view(salt, 32), view(ptr(session), session.size()), view(k.info, 5));
            k.key = secret_bytes(ks);
            sgcl::detail::copy_bytes(ptr(k.key), ptr(out), ks);
            sgcl::detail::copy_bytes(k.iv, ptr(out) + ks, ns - 8);
            return k;
        }

        void chunk_nonce(const Seipd2Keys& k, uint64_t i, U8* nonce) noexcept {
            sgcl::detail::copy_bytes(nonce, k.iv, k.iv_size);
            be64(nonce + k.iv_size, i);
        }

        // The SEIPD v2 body of a plaintext: the fields, the chunks, the final tag
        Bytes seipd2_seal(const secret_bytes& session, U8 c, U8 mode, const U8* pt, size_t n) {
            Bytes body;
            Writer w{body};
            w.put(2);
            w.put(c);
            w.put(mode);
            w.put(chunk_octet);
            U8 salt[32];
            random::fill(view_mut(salt, 32));
            w.put(salt, 32);
            const auto k = seipd2_keys(session, c, mode, chunk_octet, salt);
            const size_t cs = size_t(1) << (chunk_octet + 6);
            const size_t chunks = (n + cs - 1) / cs;
            body.reserve(body.size() + n + 16 * (chunks + 1));
            U8 nonce[16];
            uint64_t i = 0;
            for (size_t at = 0; at < n; at += cs, ++i) {
                const size_t m = n - at < cs ? n - at : cs;
                chunk_nonce(k, i, nonce);
                const size_t o = body.size();
                body.resize(o + m + 16);
                aead_seal(c, mode, ptr(k.key), nonce, k.info, 5, pt + at, m, body.data() + o);
            }
            chunk_nonce(k, i, nonce);
            U8 ad[13];
            std::memcpy(ad, k.info, 5);
            be64(ad + 5, n);
            const size_t o = body.size();
            body.resize(o + 16);
            aead_seal(c, mode, ptr(k.key), nonce, ad, 13, nullptr, 0, body.data() + o);
            return body;
        }

        expected<secret_bytes, error> seipd2_open(const secret_bytes& session, const U8* body, size_t n) {
            Reader r(body, n);
            const U8 version = r.get(), c = r.get(), mode = r.get(), chunk = r.get();
            const U8* salt = r.take(32);
            if (!r.ok || version != 2) {
                return unexpected<error>(malformed("a SEIPD v2 packet cut short"));
            }
            if (key_size_of(c) == 0 || nonce_size_of(mode) == 0) {
                return unexpected<error>(unsupported("SEIPD v2 of a cipher or a mode the module does not have"));
            }
            if (chunk > 16) {
                return unexpected<error>(malformed("a SEIPD v2 chunk size above 4 MiB (§5.13.2)"));
            }
            if (session.size() != key_size_of(c)) {
                return unexpected<error>(error(errc::authentication, string("OpenPGP: a session key of another size than the cipher's")));
            }
            const auto k = seipd2_keys(session, c, mode, chunk, salt);
            const size_t cs = size_t(1) << (chunk + 6);
            size_t left = r.left();
            if (left < 16) {
                return unexpected<error>(malformed("a SEIPD v2 packet without its final tag"));
            }
            const U8* p = r.take(left);
            left -= 16;   // the final tag
            secret_bytes out(left);   // at least the plaintext's size
            size_t produced = 0;
            U8 nonce[16];
            uint64_t i = 0;
            size_t at = 0;
            while (at < left) {
                const size_t m = left - at < cs + 16 ? left - at : cs + 16;
                if (m <= 16) {
                    return unexpected<error>(malformed("a SEIPD v2 chunk without data"));
                }
                chunk_nonce(k, i, nonce);
                if (!aead_open(c, mode, ptr(k.key), nonce, k.info, 5, p + at, m, ptr(out) + produced)) {
                    return unexpected<error>(error(errc::authentication, string("OpenPGP: a chunk of the message does not authenticate")));
                }
                produced += m - 16;
                at += m;
                ++i;
            }
            chunk_nonce(k, i, nonce);
            U8 ad[13];
            std::memcpy(ad, k.info, 5);
            be64(ad + 5, produced);
            U8 none[1];
            if (!aead_open(c, mode, ptr(k.key), nonce, ad, 13, p + left, 16, none)) {
                return unexpected<error>(error(errc::authentication, string("OpenPGP: the message's final tag does not authenticate (cut or changed)")));
            }
            out.resize(produced);
            return out;
        }

        // --- SEIPD v1, read only (§5.13.1) ------------------------------------------------

        expected<secret_bytes, error> seipd1_open(U8 c, const secret_bytes& session, const U8* body, size_t n) {
            if (n < 1 || body[0] != 1) {
                return unexpected<error>(malformed("a SEIPD packet of an unknown version"));
            }
            if (key_size_of(c) == 0 || session.size() != key_size_of(c)) {
                return unexpected<error>(unsupported("SEIPD v1 of a cipher other than AES"));
            }
            const size_t m = n - 1;
            if (m < 18 + 22) {
                return unexpected<error>(malformed("a SEIPD v1 packet too short for its prefix and MDC"));
            }
            secret_bytes plain(m);
            const U8 iv[16] = {};
            cfb_decrypt(c, ptr(session), iv, body + 1, m, ptr(plain));
            // the MDC: SHA-1 of the prefix, the data and its own two header bytes
            const U8* mdc = ptr(plain) + m - 22;
            Hasher h(hash::sha1);
            h.update(ptr(plain), m - 20);
            // the packet's header and the digest as it must read, D3 14 ||
            // SHA-1, against the decrypted 22 bytes in one comparison of
            // constant time: nothing unauthenticated (the two header bytes
            // included) chooses a branch before it (RFC 9580 §13.4, §13.5;
            // DESIGN 1484)
            U8 want[22] = {0xd3, 0x14};
            h.finish(want + 2);
            const bool ok = constant_time::equal(view(want, 22), view(mdc, 22));
            crypto::detail::secure_zero(want, sizeof want);
            if (!ok) {
                return unexpected<error>(error(errc::authentication, string("OpenPGP: the message's MDC does not match (changed, or another key)")));
            }
            secret_bytes out(m - 18 - 22);
            if (out.size()) {
                sgcl::detail::copy_bytes(ptr(out), ptr(plain) + 18, out.size());
            }
            return out;
        }

        // --- session keys (§5.1, §5.3) --------------------------------------------------

        // X25519 or X448's key-encryption key (§5.1.6, §5.1.7)
        secret_bytes kek_of(U8 a, const U8* eph, const U8* recipient, const U8* shared) {
            const size_t n = native_public_size(a);
            secret_bytes ikm(3 * n);
            sgcl::detail::copy_bytes(ptr(ikm), eph, n);
            sgcl::detail::copy_bytes(ptr(ikm) + n, recipient, n);
            sgcl::detail::copy_bytes(ptr(ikm) + 2 * n, shared, n);
            if (a == algo::x25519) {
                secret_bytes kek(16);
                hkdf<sha256>::derive_to(view_mut(ptr(kek), 16), slice<const byte>(), view(ptr(ikm), ikm.size()), view(reinterpret_cast<const U8*>("OpenPGP X25519"), 14));
                return kek;
            }
            secret_bytes kek(32);
            hkdf<sha512>::derive_to(view_mut(ptr(kek), 32), slice<const byte>(), view(ptr(ikm), ikm.size()), view(reinterpret_cast<const U8*>("OpenPGP X448"), 12));
            return kek;
        }

        expected<Bytes, error> pkesk_v6(const Component& c, const secret_bytes& session) {
            Bytes b;
            Writer w{b};
            w.put(6);
            w.put(U8(1 + c.key.fingerprint.size()));
            w.put(c.key.version);
            w.put(c.key.fingerprint);
            w.put(c.key.algorithm);
            const size_t n = native_public_size(c.key.algorithm);
            secret_bytes shared(n);
            Bytes eph(n);
            if (c.key.algorithm == algo::x25519) {
                auto k = x25519::private_key::generate();
                auto peer = x25519::public_key::from_bytes(view(c.key.native().data(), n));
                auto s = k.shared_secret(*peer);
                if (!s) {
                    return unexpected<error>(error(errc::invalid_key, string("OpenPGP: a recipient's X25519 key of small order")));
                }
                sgcl::detail::copy_bytes(ptr(shared), s->bytes().data(), n);
                sgcl::detail::copy_bytes(eph.data(), k.public_key().bytes().data(), n);
            } else {
                auto k = x448::private_key::generate();
                auto peer = x448::public_key::from_bytes(view(c.key.native().data(), n));
                auto s = k.shared_secret(*peer);
                if (!s) {
                    return unexpected<error>(error(errc::invalid_key, string("OpenPGP: a recipient's X448 key of small order")));
                }
                sgcl::detail::copy_bytes(ptr(shared), s->bytes().data(), n);
                sgcl::detail::copy_bytes(eph.data(), k.public_key().bytes().data(), n);
            }
            const secret_bytes kek = kek_of(c.key.algorithm, eph.data(), c.key.native().data(), ptr(shared));
            aes_kw kw(view(ptr(kek), kek.size()));
            const auto wrapped = kw.wrap(view(ptr(session), session.size()));
            w.put(eph);
            w.put(U8(wrapped.size()));
            w.put(reinterpret_cast<const U8*>(wrapped.data()), wrapped.size());
            return b;
        }

        // The X25519 or X448 shared secret of a secret key and an ephemeral key
        bool shared_of(U8 a, const secret_bytes& secret, const U8* eph, secret_bytes& out) {
            const size_t n = native_public_size(a);
            out = secret_bytes(n);
            if (a == algo::x25519) {
                auto k = x25519::private_key::from_bytes(view(ptr(secret), n));
                auto s = k->shared_secret(*x25519::public_key::from_bytes(view(eph, n)));
                if (!s) {
                    return false;
                }
                sgcl::detail::copy_bytes(ptr(out), s->bytes().data(), n);
                return true;
            }
            auto k = x448::private_key::from_bytes(view(ptr(secret), n));
            auto s = k->shared_secret(*x448::public_key::from_bytes(view(eph, n)));
            if (!s) {
                return false;
            }
            sgcl::detail::copy_bytes(ptr(out), s->bytes().data(), n);
            return true;
        }

        // ECDH's key-encryption key of a v4 key (§11.5, RFC 6637 §7): the
        // hash of 00000001 || Z || the parameters, cut to the cipher's key
        secret_bytes ecdh_kek(const PublicKey& k, const secret_bytes& z) {
            Bytes param;
            param.push_back(U8(k.oid().size()));
            param.insert(param.end(), k.oid().begin(), k.oid().end());
            param.push_back(algo::ecdh);
            param.push_back(3);
            param.push_back(1);
            param.push_back(k.kdf_hash);
            param.push_back(k.kdf_cipher);
            const char sender[] = "Anonymous Sender    ";
            param.insert(param.end(), sender, sender + 20);
            param.insert(param.end(), k.fingerprint.begin(), k.fingerprint.end());
            Hasher h(k.kdf_hash);
            const U8 one[4] = {0, 0, 0, 1};
            h.update(one, 4);
            h.update(ptr(z), z.size());
            h.update(param);
            secret_bytes d(64);
            h.finish(ptr(d));
            d.resize(key_size_of(k.kdf_cipher));
            return d;
        }

        struct Session {
            secret_bytes key;
            U8 cipher = 0;   // from a v3 PKESK; 0: the SEIPD v2 packet's
        };

        // A v3 PKESK's session key: algorithm || key || checksum (§5.1.3),
        // the checksum the sum of the key's bytes
        bool session_of_v3(const secret_bytes& m, Session& out) {
            if (m.size() < 1 + 16 + 2) {
                return false;
            }
            const size_t ks = key_size_of(ptr(m)[0]);
            if (ks == 0 || m.size() != 1 + ks + 2) {
                return false;
            }
            uint32_t sum = 0;
            for (size_t i = 0; i < ks; ++i) {
                sum += ptr(m)[1 + i];
            }
            if ((sum & 0xffff) != (uint32_t(ptr(m)[1 + ks]) << 8 | ptr(m)[2 + ks])) {
                return false;
            }
            out.cipher = ptr(m)[0];
            out.key = secret_bytes(ks);
            sgcl::detail::copy_bytes(ptr(out.key), ptr(m) + 1, ks);
            return true;
        }

        // A v6 PKESK's session key of ECDH: key || checksum
        bool session_of_v6(const secret_bytes& m, Session& out) {
            if (m.size() < 2) {
                return false;
            }
            const size_t ks = m.size() - 2;
            if (ks != 16 && ks != 24 && ks != 32) {
                return false;
            }
            uint32_t sum = 0;
            for (size_t i = 0; i < ks; ++i) {
                sum += ptr(m)[i];
            }
            if ((sum & 0xffff) != (uint32_t(ptr(m)[ks]) << 8 | ptr(m)[ks + 1])) {
                return false;
            }
            out.cipher = 0;
            out.key = secret_bytes(ks);
            sgcl::detail::copy_bytes(ptr(out.key), ptr(m), ks);
            return true;
        }

        // What a PKESK packet gave: nothing (no key of keys is its
        // recipient, or its key wrap did not open), a session key that
        // is the one (a key wrap opened, or an RSA key the packet names:
        // implicit rejection makes RSA's every answer one), or candidates
        // (an anonymous PKESK to RSA keys: which one is the recipient shows
        // only when the data opens)
        enum class Got : U8 { none, one, maybe };

        // RSA private operations one message may ask (anonymous PKESKs, each
        // tried with every RSA key): beyond, refused
        constexpr size_t max_rsa_tries = 16;

        // The session keys of a PKESK packet with the secret keys of keys
        // into out. v6_key_size: the key size of the v2 SEIPD packet's
        // cipher, what a v6 PKESK's RSA message must hold
        Got try_pkesk(const Packet& p, const vector<secret_key>& keys, size_t v6_key_size, std::vector<Session>& out, size_t& rsa_tries) {
            Reader r(p.body, p.size);
            const U8 version = r.get();
            Bytes fp;
            std::array<U8, 8> id{};
            bool anonymous = false;
            if (version == 6) {
                const U8 count = r.get();
                if (count == 0) {
                    anonymous = true;
                } else {
                    const U8 kv = r.get();
                    const U8* f = r.take(count - 1);
                    if (!f || (kv == 6 && count != 33) || (kv == 4 && count != 21)) {
                        return Got::none;
                    }
                    fp.assign(f, f + count - 1);
                }
            } else if (version == 3) {
                const U8* k = r.take(8);
                if (!k) {
                    return Got::none;
                }
                std::memcpy(id.data(), k, 8);
                anonymous = std::all_of(id.begin(), id.end(), [](U8 b) { return b == 0; });
            } else {
                return Got::none;
            }
            const U8 a = r.get();
            if (!r.ok) {
                return Got::none;
            }
            const size_t fields_at = r.at;
            Got got = Got::none;
            for (const auto& key : keys) {
                const KeyData& kd = OpenPgpAccess::state(key);
                for (size_t i = 0; i < kd.d.subkeys.size() + 1; ++i) {
                    const Component& c = i == 0 ? kd.d.primary : kd.d.subkeys[i - 1];
                    const SecretPart& sp = i == 0 ? kd.primary : kd.subkeys[i - 1];
                    // a key that encrypts: its algorithm, and its flags when it has any (§5.2.3.29)
                    if (!sp.present || c.key.algorithm != a || !c.key.can_encrypt() || (c.flags && !(c.flags & (flag::encrypt_comms | flag::encrypt_storage)))) {
                        continue;
                    }
                    if (!anonymous && (version == 6 ? !same_bytes(fp, c.key.fingerprint) : id != c.key.key_id())) {
                        continue;
                    }
                    r.at = fields_at;
                    r.ok = true;
                    Session s;
                    if (a == algo::x25519 || a == algo::x448) {
                        const size_t n = native_public_size(a);
                        const U8* eph = r.take(n);
                        const U8 len = r.get();
                        U8 cipher_algo = 0;
                        if (version == 3) {
                            cipher_algo = r.get();
                        }
                        const size_t wl = version == 3 ? size_t(len) - 1 : len;
                        const U8* wrapped = r.take(wl);
                        if (!eph || !wrapped || !r.empty() || len == 0) {
                            continue;
                        }
                        secret_bytes z;
                        if (!shared_of(a, sp.material, eph, z)) {
                            continue;
                        }
                        const secret_bytes kek = kek_of(a, eph, c.key.native().data(), ptr(z));
                        aes_kw kw(view(ptr(kek), kek.size()));
                        auto k = kw.unwrap(view(wrapped, wl));
                        if (!k) {
                            continue;
                        }
                        s.key = secret_bytes(k->size());
                        sgcl::detail::copy_bytes(ptr(s.key), k->as_span().data(), k->size());
                        s.cipher = cipher_algo;
                        if (version == 3 && key_size_of(cipher_algo) != s.key.size()) {
                            continue;
                        }
                        out.push_back(std::move(s));
                        return Got::one;
                    }
                    if (a == algo::rsa || a == algo::rsa_e) {
                        // m^e mod n (§5.1.3), decoded with implicit rejection
                        const U8* m;
                        size_t mn;
                        if (!r.mpi(m, mn, version == 6) || !r.empty() || !sp.rsa || (version == 6 && v6_key_size == 0)) {
                            continue;
                        }
                        if (rsa_tries >= max_rsa_tries) {
                            continue;
                        }
                        ++rsa_tries;
                        U8 msg[35];
                        size_t len = 0;
                        rsa_session(sp, m, mn, version == 6 ? v6_key_size : 0, msg, len);
                        secret_bytes plain(len);
                        sgcl::detail::copy_bytes(ptr(plain), msg, len);
                        crypto::detail::secure_zero(msg, sizeof msg);
                        // the form is right by construction (a failure's message has it too)
                        if (version == 3 ? !session_of_v3(plain, s) : !session_of_v6(plain, s)) {
                            continue;
                        }
                        out.push_back(std::move(s));
                        if (!anonymous) {
                            return Got::one;
                        }
                        got = Got::maybe;
                        continue;
                    }
                    if (a == algo::ecdh) {
                        const U8* pt;
                        size_t pn;
                        if (!r.mpi(pt, pn, version == 6)) {
                            continue;
                        }
                        const U8 len = r.get();
                        const U8* wrapped = r.take(len);
                        if (!wrapped || !r.empty() || len == 0xff) {
                            continue;
                        }
                        secret_bytes z;
                        if (c.key.curve == Curve::curve25519_legacy) {
                            if (pn != 33 || pt[0] != 0x40 || sp.material.size() > 32) {
                                continue;
                            }
                            // the scalar is the MPI's bytes reversed (§5.5.5.6)
                            secret_bytes scalar(32);
                            for (size_t j = 0; j < sp.material.size(); ++j) {
                                ptr(scalar)[j] = ptr(sp.material)[sp.material.size() - 1 - j];
                            }
                            if (!shared_of(algo::x25519, scalar, pt + 1, z)) {
                                continue;
                            }
                        } else {
                            auto agree = [&](auto ecdh_tag, auto pub_tag, size_t cs) -> bool {
                                using Ecdh = typename decltype(ecdh_tag)::type;
                                using Pub = typename decltype(pub_tag)::type;
                                secret_bytes scalar(cs);
                                if (sp.material.size() > cs) {
                                    return false;
                                }
                                sgcl::detail::copy_bytes(ptr(scalar) + cs - sp.material.size(), ptr(sp.material), sp.material.size());
                                auto k = Ecdh::from_bytes(view(ptr(scalar), cs));
                                auto peer = Pub::from_bytes(view(pt, pn));
                                if (!k || !peer) {
                                    return false;
                                }
                                auto sh = k->shared_secret(*peer);
                                if (!sh) {
                                    return false;
                                }
                                z = secret_bytes(cs);
                                sgcl::detail::copy_bytes(ptr(z), sh->bytes().data(), cs);
                                return true;
                            };
                            bool ok = false;
                            if (c.key.curve == Curve::p256) {
                                ok = agree(std::type_identity<p256::ecdh_key>(), std::type_identity<p256::public_key>(), 32);
                            } else if (c.key.curve == Curve::p384) {
                                ok = agree(std::type_identity<p384::ecdh_key>(), std::type_identity<p384::public_key>(), 48);
                            } else if (c.key.curve == Curve::p521) {
                                ok = agree(std::type_identity<p521::ecdh_key>(), std::type_identity<p521::public_key>(), 66);
                            }
                            if (!ok) {
                                continue;
                            }
                        }
                        const secret_bytes kek = ecdh_kek(c.key, z);
                        aes_kw kw(view(ptr(kek), kek.size()));
                        auto m = kw.unwrap(view(wrapped, len));
                        if (!m || m->size() < 8) {
                            continue;
                        }
                        // the PKCS #5 padding off (§11.5): every byte of it its
                        // count, which may hide the key's size (40 bytes in all
                        // for each AES), so up to what the key wrap holds
                        const U8* mp = reinterpret_cast<const U8*>(m->as_span().data());
                        const size_t mlen = m->size();
                        const U8 pad = mp[mlen - 1];
                        bool padded = pad != 0 && pad <= mlen;
                        for (size_t j = mlen - (padded ? pad : 0); padded && j < mlen; ++j) {
                            padded = mp[j] == pad;
                        }
                        if (!padded) {
                            continue;
                        }
                        secret_bytes unpadded(mlen - pad);
                        sgcl::detail::copy_bytes(ptr(unpadded), mp, unpadded.size());
                        // v3: the cipher, the key, its checksum; v6: the key and its checksum (§5.1.3)
                        if (version == 3 ? !session_of_v3(unpadded, s) : !session_of_v6(unpadded, s)) {
                            continue;
                        }
                        out.push_back(std::move(s));
                        return Got::one;
                    }
                }
            }
            return got;
        }

        Bytes skesk_v6(const secret_bytes& session, span<const byte> password) {
            const Bytes spec = s2k_argon2_spec();
            const U8 c = cipher::aes256, mode = aead::ocb;
            U8 nonce[15];
            random::fill(view_mut(nonce, 15));
            Bytes b;
            Writer w{b};
            w.put(6);
            w.put(U8(3 + spec.size() + 15));
            w.put(c);
            w.put(mode);
            w.put(U8(spec.size()));
            w.put(spec);
            w.put(nonce, 15);
            Budget budget(0, limits{});
            auto key = s2k_key(spec.data(), spec.size(), password, 32, limits{}, budget);
            const U8 info[4] = {0xc3, 6, c, mode};
            secret_bytes kek(32);
            hkdf<sha256>::derive_to(view_mut(ptr(kek), 32), slice<const byte>(), view(ptr(*key), key->size()), view(info, 4));
            const size_t at = b.size();
            b.resize(at + session.size() + 16);
            aead_seal(c, mode, ptr(kek), nonce, info, 4, ptr(session), session.size(), b.data() + at);
            return b;
        }

        // The session key of a SKESK packet and a password: true when it
        // opened. v6 (§5.3.2): the key by AEAD under HKDF of the S2K's;
        // v4 (§5.3.1, before SEIPD v1 alone): the S2K's key is the session
        // key, or decrypts it (CFB, a zero IV) with its cipher in front.
        // v4 has no check of its own: a wrong password shows as the data
        // that does not open (the MDC)
        expected<bool, error> try_skesk(const Packet& p, span<const byte> password, const limits& l, Budget& b, Session& out) {
            Reader r(p.body, p.size);
            const U8 version = r.get();
            if (version == 4) {
                const U8 c = r.get();
                const U8* rest = r.take(r.left());
                const size_t rn = rest ? p.size - 2 : 0;
                if (!r.ok || rn == 0) {
                    return unexpected<error>(malformed("a SKESK v4 packet that does not read"));
                }
                size_t slen = 0;
                switch (rest[0]) {
                    case 0: slen = 2; break;
                    case 1: slen = 10; break;
                    case 3: slen = 11; break;
                    case 4: slen = 20; break;
                    default: return unexpected<error>(unsupported("a SKESK v4 packet of S2K type " + std::to_string(rest[0])));
                }
                if (rn < slen) {
                    return unexpected<error>(malformed("a SKESK v4 packet's S2K cut short"));
                }
                if (key_size_of(c) == 0) {
                    return unexpected<error>(unsupported("a SKESK v4 packet of a cipher other than AES"));
                }
                auto key = s2k_key(rest, slen, password, key_size_of(c), l, b, false);
                if (!key) {
                    return unexpected<error>(key.error());
                }
                const size_t en = rn - slen;
                if (en == 0) {   // no encrypted session key: the S2K's key is it
                    out.key = std::move(*key);
                    out.cipher = c;
                    return true;
                }
                // the cipher and the key, decrypted with an IV of zeros
                if (en > 1 + 32) {
                    return unexpected<error>(malformed("a SKESK v4 session key longer than an AES key and its cipher"));
                }
                secret_bytes dec(en);
                const U8 iv[16] = {};
                cfb_decrypt(c, ptr(*key), iv, rest + slen, en, ptr(dec));
                const size_t ks = key_size_of(ptr(dec)[0]);
                if (ks == 0 || en != 1 + ks) {
                    return false;   // a wrong password, as a rule
                }
                out.cipher = ptr(dec)[0];
                out.key = secret_bytes(ks);
                sgcl::detail::copy_bytes(ptr(out.key), ptr(dec) + 1, ks);
                return true;
            }
            if (version != 6) {
                return unexpected<error>(unsupported("a SKESK packet of version " + std::to_string(version)));
            }
            const U8 count = r.get();
            const U8 c = r.get(), mode = r.get(), slen = r.get();
            const U8* spec = r.take(slen);
            const size_t ns = nonce_size_of(mode);
            const U8* nonce = r.take(ns);
            if (!r.ok || !spec || !nonce || ns == 0 || count != 3 + slen + ns || key_size_of(c) == 0) {
                return unexpected<error>(malformed("a SKESK v6 packet that does not read"));
            }
            const size_t n = r.left();
            if (n != key_size_of(c) + 16) {
                return unexpected<error>(malformed("a SKESK v6 session key of another size than its cipher's"));
            }
            auto key = s2k_key(spec, slen, password, key_size_of(c), l, b, true);
            if (!key) {
                return unexpected<error>(key.error());
            }
            const U8 info[4] = {0xc3, 6, c, mode};
            secret_bytes kek(key_size_of(c));
            hkdf<sha256>::derive_to(view_mut(ptr(kek), kek.size()), slice<const byte>(), view(ptr(*key), key->size()), view(info, 4));
            secret_bytes session(n - 16);
            if (!aead_open(c, mode, ptr(kek), nonce, info, 4, r.take(n), n, ptr(session))) {
                return false;
            }
            out.key = std::move(session);
            out.cipher = 0;
            return true;
        }

        // --- the plaintext's packets --------------------------------------------------

        struct Found {
            optional<Signature> sig;
            std::string why;   // a signature that does not read: why
        };

        struct Inner {
            secret_bytes data;
            bool literal = false;
            std::string file_name;
            U8 format = 'b';
            std::vector<Found> sigs;
        };

        // Whether a one-pass signature packet describes the signature
        // (§5.4: OPS v3 for v4 signatures, v6 for v6, the salt the same)
        bool one_pass_matches(const Packet& p, const Signature& s) {
            Reader r(p.body, p.size);
            const U8 version = r.get(), type = r.get(), h = r.get(), a = r.get();
            if (!r.ok || type != s.type || h != s.hash || a != s.algorithm) {
                return false;
            }
            if (version == 3) {
                const U8* id = r.take(8);
                r.get();
                if (!r.ok || !r.empty() || s.version != 4) {
                    return false;
                }
                return (!s.has_issuer_id || std::memcmp(id, s.issuer_id.data(), 8) == 0) &&
                       (s.issuer_fp.size() != 20 || std::memcmp(id, s.issuer_fp.data() + 12, 8) == 0);
            }
            if (version == 6) {
                const U8 sl = r.get();
                const U8* salt = r.take(sl);
                const U8* f = r.take(32);
                r.get();
                if (!r.ok || !r.empty() || s.version != 6 || sl != s.salt.size() || std::memcmp(salt, s.salt.data(), sl) != 0) {
                    return false;
                }
                return s.issuer_fp.size() != 32 || std::memcmp(f, s.issuer_fp.data(), 32) == 0;
            }
            return false;
        }

        // What decompression may give in one call: 64 times the message as
        // it came, and 16 MiB more, for all its layers together
        size_t decompression_budget(size_t input) noexcept {
            const size_t slack = size_t(16) << 20;
            return input > (SIZE_MAX - slack) / 64 ? SIZE_MAX : 64 * input + slack;
        }

        constexpr const char* not_decoded = "compressed data that does not decode";
        constexpr const char* over_budget = "compressed data that decodes to more than 64 times the message and 16 MiB";

        // A compressed packet of algorithm 0: its data as it is
        class Stored final : public Inflater {
        public:
            Status decode(const U8*& in, const U8* end, bool final, const U8*& out, size_t& n) noexcept override {
                out = in;
                n = size_t(end - in);
                in = end;
                return final ? Status::done : Status::need_input;
            }
        };

        // The decoder of a compressed packet's algorithm (§9.4): errc::
        // unsupported when the program links no decoder, malformed for an
        // algorithm not defined
        expected<std::unique_ptr<Inflater>, error> inflater_of(U8 a) {
            if (a == 0) {
                return std::unique_ptr<Inflater>(std::make_unique<Stored>());
            }
            auto f = decompress();
            if (!f) {
                return unexpected<error>(unsupported("compressed data: the program links no sgcl compress decoder (include sgcl/compress.h)"));
            }
            auto d = f(a);
            if (!d) {
                return unexpected<error>(malformed("compressed data of an algorithm not defined (" + std::to_string(a) + ")"));
            }
            return d;
        }

        // The packets of a message's plaintext (§10.3): one-pass signatures,
        // a literal data packet, signatures, a compressed packet holding
        // them; nesting followed by a list, not recursion. budget: the
        // bytes every layer's decompression may give together
        expected<Inner, error> read_inner(secret_bytes plain, size_t budget) {
            Inner in;
            std::vector<std::unique_ptr<secret_bytes>> layers;
            layers.push_back(std::make_unique<secret_bytes>(std::move(plain)));
            for (size_t depth = 0;; ++depth) {
                if (depth >= max_depth) {
                    return unexpected<error>(malformed("packets nested more than 8 deep"));
                }
                const secret_bytes& cur = *layers.back();
                auto ps = packets_of(ptr(cur), cur.size());
                if (!ps) {
                    return unexpected<error>(ps.error());
                }
                const Packet* compressed = nullptr;
                // the layer's one-pass signatures, and where its signatures
                // after the data begin: the first of them is the last
                // one-pass signature's (§5.4)
                std::vector<const Packet*> ops;
                size_t trailing = SIZE_MAX;
                for (const auto& p : *ps) {
                    switch (p.tag) {
                        case tag::one_pass:
                            // rules-lint: ok no secret bytes: ops keeps pointers to the layer's packets; the plaintext stays in the layers
                            // (secret_bytes) and in.data (secret_bytes)
                            ops.push_back(&p);
                            break;
                        case tag::marker:
                        case tag::padding:
                            break;
                        case tag::signature: {
                            auto s = signature_of(p.body, p.size);
                            if (s) {
                                in.sigs.push_back(Found{std::move(*s), {}});
                            } else {
                                in.sigs.push_back(Found{nullopt, p.size && p.body[0] == 3 ? "v3 signature" : std::string(s.error().message().as_string_view())});
                            }
                            break;
                        }
                        case tag::literal: {
                            if (in.literal) {
                                return unexpected<error>(malformed("a message of two literal data packets"));
                            }
                            Reader r(p.body, p.size);
                            in.format = r.get();
                            const U8 nl = r.get();
                            const U8* name = r.take(nl);
                            r.get32();   // the date
                            if (!r.ok) {
                                return unexpected<error>(malformed("a literal data packet cut short"));
                            }
                            in.file_name.assign(reinterpret_cast<const char*>(name), nl);
                            const size_t n = r.left();
                            in.data = secret_bytes(n);
                            if (n) {
                                sgcl::detail::copy_bytes(ptr(in.data), r.take(n), n);
                            }
                            in.literal = true;
                            trailing = in.sigs.size();
                            break;
                        }
                        case tag::compressed:
                            if (compressed || in.literal) {
                                return unexpected<error>(malformed("a compressed packet beside other data"));
                            }
                            compressed = &p;
                            trailing = in.sigs.size();
                            break;
                        default:
                            if (p.tag < 40) {   // a critical packet out of the grammar (§4.3, §10)
                                return unexpected<error>(malformed("a packet of type " + std::to_string(p.tag) + " in a message's plaintext"));
                            }
                            break;   // not critical: passed over
                    }
                }
                // each one-pass signature against its signature (§5.4,
                // §5.2.5): another version, type, algorithm, hash, salt or
                // signer makes that signature not valid
                for (size_t j = 0; trailing != SIZE_MAX && j < ops.size() && trailing + j < in.sigs.size(); ++j) {
                    Found& f = in.sigs[trailing + j];
                    if (f.sig && !one_pass_matches(*ops[ops.size() - 1 - j], *f.sig)) {
                        f.sig = nullopt;
                        f.why = "a one-pass signature that does not match its signature";
                    }
                }
                if (!compressed) {
                    break;
                }
                if (compressed->size < 1) {
                    return unexpected<error>(malformed("a compressed packet without its algorithm"));
                }
                const U8 a = compressed->body[0];
                auto next = std::make_unique<secret_bytes>();
                if (a == 0) {
                    append(*next, compressed->body + 1, compressed->size - 1);
                } else {
                    auto dec = inflater_of(a);
                    if (!dec) {
                        return unexpected<error>(dec.error());
                    }
                    // decoded a window at a time into the layer, which grows
                    // by doubling from 4 times the data (old blocks zeroed)
                    const size_t n = compressed->size - 1;
                    const size_t first = n < budget / 4 ? 4 * n : budget;
                    const U8* at = compressed->body + 1;
                    const U8* const end = compressed->body + compressed->size;
                    for (;;) {
                        const U8* out = nullptr;
                        size_t got = 0;
                        const auto st = (*dec)->decode(at, end, true, out, got);
                        if (st == Inflater::Status::failed) {
                            return unexpected<error>(malformed(not_decoded));
                        }
                        if (got > budget - next->size()) {
                            return unexpected<error>(malformed(over_budget));
                        }
                        if (got) {
                            append(*next, out, got, first, budget);
                        }
                        if (st == Inflater::Status::done) {
                            break;
                        }
                    }
                    budget -= next->size();
                }
                // rules-lint: ok no growth of the bytes: layers holds unique_ptr<secret_bytes>, its growth moves pointers; each layer's
                // plaintext lies in its own secret_bytes, zeroed when it goes
                layers.push_back(std::move(next));
            }
            if (!in.literal) {
                return unexpected<error>(malformed("a message without literal data"));
            }
            return in;
        }

        // --- verification -----------------------------------------------------------

        // The text of a text signature (§5.2.1.2): every line ending CRLF.
        // The document may be a decrypted message's plaintext, so the text
        // is a secret_bytes of its exact size, counted first and written
        // once: no growth frees a block holding it, and the block is zeroed
        // when the verifier goes (openpgp.md: every block that held the
        // plaintext on the way)
        secret_bytes canonical_text(const U8* p, size_t n) {
            size_t bare = 0;
            for (size_t i = 0; i < n; ++i) {
                bare += p[i] == '\n' && (i == 0 || p[i - 1] != '\r');
            }
            secret_bytes out(n + bare);
            U8* o = ptr(out);
            for (size_t i = 0; i < n; ++i) {
                if (p[i] == '\n' && (i == 0 || p[i - 1] != '\r')) {
                    *o++ = '\r';
                }
                *o++ = p[i];
            }
            return out;
        }

        constexpr size_t max_signatures = 1024;   // checked in one call; beyond: reported, not checked

        // The signatures over one document checked against keys. The data
        // is hashed once per distinct hash, salt and form (binary or text):
        // the state after it kept and finished for each signature with its
        // trailer (copies of one signature cost their trailers alone); the
        // call's hashing at most 16 times the data and 16 MiB (DESIGN 548
        // (c)). A signature naming no issuer is tried against every signing
        // key given; byte-identical copies are checked once (the first's
        // outcome kept, by the packet's bytes), and the call runs at most
        // 1024 public-key checks and one per signing key given. A signature
        // beyond either budget is reported "not checked"
        class Verifier {
        public:
            Verifier(const U8* data, size_t n, const vector<certificate>& keys)
            : _data(data)
            , _n(n)
            , _keys(keys)
            , _work(16 * uint64_t(n) + (uint64_t(16) << 20))
            , _checks(max_signatures) {
                for (const auto& cert : _keys) {
                    const CertData& cd = OpenPgpAccess::data(cert);
                    _checks += cd.primary.key.can_sign();
                    for (const auto& c : cd.subkeys) {
                        _checks += c.key.can_sign();
                    }
                }
            }

            verification one(const Found& f) {
                verification v;
                if (++_count > max_signatures) {
                    v.reason = string("not checked: more than 1024 signatures in one call");
                    return v;
                }
                if (!f.sig) {
                    v.reason = string(f.why.empty() ? "a signature that does not read" : f.why);
                    return v;
                }
                const Signature& s = *f.sig;
                v.created = time::datetime::from_unix(s.created, time::zone::utc());
                if (s.malformed) {
                    v.reason = string("a malformed signature (§5.2.5)");
                    return v;
                }
                if (s.type != sigtype::binary && s.type != sigtype::text) {
                    v.reason = string("not a signature of a document");
                    return v;
                }
                if (s.hash == hash::sha1 || s.hash == hash::md5 || digest_size_of(s.hash) == 0) {
                    v.reason = string("a hash too weak or unknown");
                    return v;
                }
                // a copy of a signature checked before: its outcome
                auto seen = _seen.find(s.raw);
                if (seen == _seen.end()) {
                    seen = _seen.emplace(s.raw, _search(s)).first;
                }
                const Outcome& o = seen->second;
                if (o.status == Outcome::hashing) {
                    v.reason = string("not checked: the call's work limit (16 times the data hashed and 16 MiB)");
                    return v;
                }
                if (o.status == Outcome::checks) {
                    v.reason = string("not checked: the call's work limit (1024 public-key checks and one per signing key given)");
                    return v;
                }
                if (o.status != Outcome::found) {
                    v.reason = string(o.status == Outcome::bad ? "bad signature" : "no key");
                    return v;
                }
                const CertData& cd = OpenPgpAccess::data(_keys[o.cert]);
                const size_t i = o.component;
                const Component& c = i == 0 ? cd.primary : cd.subkeys[i - 1];
                v.signer = fp_text(cd.primary.key.fingerprint);
                if (!cd.revoked.spares(s.created) || !c.revoked.spares(s.created)) {
                    v.reason = string("revoked key");
                } else if (cd.unusable) {
                    v.reason = string("a v6 key without a valid direct key signature");
                } else if (!(c.flags & flag::sign) && !(i == 0 && c.flags == 0)) {
                    v.reason = string("a key not for signing");
                } else if (!alive(cd, c, s.created)) {
                    v.reason = string("expired key");
                } else if (s.expires && uint64_t(s.created) + s.expires <= now_s()) {
                    v.reason = string("expired signature");
                } else {
                    v.valid = true;
                }
                return v;
            }

        private:
            // What the search of the keys found for a signature: the same
            // for each byte-identical copy (the data and the keys are the call's)
            struct Outcome {
                enum : U8 { found, bad, none, hashing, checks } status = none;
                size_t cert = 0;        // found: the certificate's index in keys
                size_t component = 0;   // found: 0 the primary, i the i-th subkey
            };

            const U8* _data;
            size_t _n;
            const vector<certificate>& _keys;
            uint64_t _work;
            size_t _checks;                                // public-key checks left in the call
            size_t _count = 0;
            std::map<Bytes, Outcome> _seen;                // by the signature packet's bytes: a tree, its keys from input (pitfall 23)
            secret_bytes _text;                            // the data with CRLF line ends, once a text signature asks: zeroed when it goes
            bool _have_text = false;
            std::map<Bytes, std::unique_ptr<Hasher>> _prefixes;   // by hash, form and salt: a tree, its keys from input (pitfall 23)

            // The signing key of the keys under which s's digest checks:
            // those its issuer names, or every one when it names none
            Outcome _search(const Signature& s) {
                Outcome o;
                const Hasher* prefix = _prefix(s);
                if (!prefix) {
                    o.status = Outcome::hashing;
                    return o;
                }
                Hasher h(*prefix);
                hash_trailer(h, s);
                U8 d[64];
                h.finish(d);
                for (size_t k = 0; k < _keys.size(); ++k) {
                    const CertData& cd = OpenPgpAccess::data(_keys[k]);
                    for (size_t i = 0; i < cd.subkeys.size() + 1; ++i) {
                        const Component& c = i == 0 ? cd.primary : cd.subkeys[i - 1];
                        if (!c.key.can_sign()) {
                            continue;
                        }
                        const bool by_fp = !s.issuer_fp.empty() && same_bytes(s.issuer_fp, c.key.fingerprint);
                        const bool by_id = s.has_issuer_id && s.issuer_id == c.key.key_id();
                        if (!by_fp && !by_id && (!s.issuer_fp.empty() || s.has_issuer_id)) {
                            continue;
                        }
                        if (_checks == 0) {
                            o.status = Outcome::checks;
                            return o;
                        }
                        --_checks;
                        if (check_digest(c.key, s, d)) {
                            o.status = Outcome::found;
                            o.cert = k;
                            o.component = i;
                            return o;
                        }
                        if (by_fp || by_id) {
                            o.status = Outcome::bad;
                        }
                    }
                }
                return o;
            }

            // The state after the salt and the document, s's hash and form
            const Hasher* _prefix(const Signature& s) {
                Bytes id;
                id.reserve(2 + s.salt.size());
                id.push_back(s.hash);
                id.push_back(s.type);
                id.insert(id.end(), s.salt.begin(), s.salt.end());
                if (auto it = _prefixes.find(id); it != _prefixes.end()) {
                    return it->second.get();
                }
                const U8* d = _data;
                size_t dn = _n;
                if (s.type == sigtype::text) {
                    if (!_have_text) {
                        _text = canonical_text(_data, _n);
                        _have_text = true;
                    }
                    d = ptr(_text);
                    dn = _text.size();
                }
                const uint64_t cost = dn + s.salt.size();
                if (cost > _work) {
                    return nullptr;
                }
                _work -= cost;
                auto h = std::make_unique<Hasher>(s.hash);
                h->update(s.salt);
                h->update(d, dn);
                return _prefixes.emplace(std::move(id), std::move(h)).first->second.get();
            }
        };

        // --- armored input of messages ----------------------------------------------------

        expected<secret_bytes, error> message_bytes(span<const byte> m) {
            return dearmor(reinterpret_cast<const U8*>(m.data()), m.size());
        }

        expected<decrypted, error> finish(Inner in, const vector<certificate>& verify_with) {
            decrypted out;
            Verifier check_all(ptr(in.data), in.data.size(), verify_with);
            for (const auto& f : in.sigs) {
                out.signatures.push_back(check_all.one(f));
            }
            out.file_name = string(in.file_name);
            out.data = secret_bytes(in.data.size());
            if (in.data.size()) {
                sgcl::detail::copy_bytes(out.data.as_span().data(), ptr(in.data), in.data.size());
            }
            return out;
        }

        // The encrypted data packet after the session packets, opened with the session key
        expected<secret_bytes, error> open_data(const Packet& p, const Session& s) {
            if (p.tag == tag::sed) {
                return unexpected<error>(unsupported("SED, data without integrity (legacy encryption is outside the RFC 9580 profile)"));
            }
            if (p.size < 1) {
                return unexpected<error>(malformed("an encrypted data packet without its version"));
            }
            if (p.body[0] == 2) {
                if (s.cipher != 0) {
                    return unexpected<error>(malformed("a v3 session key with SEIPD v2"));
                }
                return seipd2_open(s.key, p.body, p.size);
            }
            if (p.body[0] == 1) {
                if (s.cipher == 0) {
                    return unexpected<error>(malformed("SEIPD v1 without a v3 session key"));
                }
                return seipd1_open(s.cipher, s.key, p.body, p.size);
            }
            return unexpected<error>(unsupported("an encrypted data packet of version " + std::to_string(p.body[0])));
        }

        struct Envelope {
            std::vector<const Packet*> sessions;
            const Packet* data = nullptr;
        };

        expected<Envelope, error> envelope_of(const std::vector<Packet>& ps) {
            Envelope e;
            for (const auto& p : ps) {
                if (p.tag == tag::pkesk || p.tag == tag::skesk) {
                    if (e.data) {
                        return unexpected<error>(malformed("a session key packet after the encrypted data"));
                    }
                    if (e.sessions.size() >= max_session_packets) {
                        return unexpected<error>(malformed("more than 4096 session key packets"));
                    }
                    e.sessions.push_back(&p);
                } else if (p.tag == tag::sed) {
                    return unexpected<error>(unsupported("SED, data without integrity (legacy encryption is outside the RFC 9580 profile)"));
                } else if (p.tag == tag::seipd) {
                    if (e.data) {
                        return unexpected<error>(malformed("two encrypted data packets"));
                    }
                    e.data = &p;
                } else if (p.tag == 20) {
                    return unexpected<error>(unsupported("LibrePGP's OCB encrypted data (packet type 20; RFC 9580 reserves the type): GnuPG writes it to keys that announce it"));
                } else if (p.tag != tag::marker && p.tag != tag::padding && p.tag < 40) {   // 40 and up: not critical (§4.3)
                    return unexpected<error>(malformed("a packet of type " + std::to_string(p.tag) + " in an encrypted message"));
                }
            }
            if (!e.data) {
                return unexpected<error>(malformed("no encrypted data"));
            }
            return e;
        }

        // The recipients' encryption subkeys, v6 X25519 or X448, alive now
        expected<std::vector<const Component*>, error> recipients_of(const vector<certificate>& to) {
            std::vector<const Component*> out;
            if (to.empty()) {
                return unexpected<error>(error(errc::invalid_key, string("OpenPGP: no recipient")));
            }
            const uint32_t now = now_s();
            for (const auto& cert : to) {
                const CertData& d = OpenPgpAccess::data(cert);
                bool any = false;
                if (d.primary.key.version == 6 && !d.revoked.revoked && alive(d, d.primary, now)) {
                    for (const auto& c : d.subkeys) {
                        if ((c.flags & (flag::encrypt_comms | flag::encrypt_storage)) &&
                            (c.key.algorithm == algo::x25519 || c.key.algorithm == algo::x448) && !c.revoked.revoked && alive(d, c, now)) {
                            out.push_back(&c);
                            any = true;
                        }
                    }
                }
                if (!any) {
                    return unexpected<error>(error(errc::invalid_key, string("OpenPGP: certificate " + std::string(fp_text(d.primary.key.fingerprint).as_string_view()) +
                                                                             " has no v6 encryption key valid now (v4, revoked, expired or none)")));
                }
            }
            return out;
        }

        U8 mode_of(const encrypt_options& o) noexcept {
            return o.mode == encrypt_options::aead::gcm ? aead::gcm : aead::ocb;
        }

        // The plaintext packets: [OPS] literal [signature], written into one
        // block of their whole size, reserved once (module review C1/D6: a
        // buffer that grew past the literal packet already in it freed the
        // block that held the plaintext, unzeroed)
        secret_bytes plaintext_packets(span<const byte> data, const secret_key* signer, const string& name) {
            const U8* d = reinterpret_cast<const U8*>(data.data());
            Bytes head;   // the literal's format, name and date: no plaintext
            literal_head(head, name);
            const size_t lit = head.size() + data.size();
            Bytes ops, sig;
            if (signer) {
                const Signer s = signer_of(OpenPgpAccess::state(*signer));
                Bytes salt(salt_size_of(hash::sha512));
                random::fill(view_mut(salt.data(), salt.size()));
                ops = one_pass(s, sigtype::binary, salt);
                sig = data_signature(s, sigtype::binary, d, data.size(), salt);
            }
            // the literal packet in partial lengths past partial_above()
            // (2^32 - 1 bytes: DESIGN 1035), its parts written where the
            // reserve put them: the plaintext copied once
            const size_t above = partial_above();
            const size_t total = data_packet_size(lit, above) + (signer ? header_size(ops.size()) + ops.size() + header_size(sig.size()) + sig.size() : 0);
            secret_bytes out;
            reserve(out, total);
            auto put = [&](const U8* p, size_t n) {
                append(out, p, n);
            };
            auto put_header = [&](U8 t, size_t n) {
                U8 h[6];
                put(h, header_to(h, t, n));
            };
            if (signer) {
                put_header(tag::one_pass, ops.size());
                put(ops.data(), ops.size());
            }
            // the literal's body: its head (format, name, date), then the data
            data_packet_to(put, [&](size_t from, size_t k) {
                if (from < head.size()) {
                    const size_t h = head.size() - from < k ? head.size() - from : k;
                    put(head.data() + from, h);
                    from += h;
                    k -= h;
                }
                put(d + (from - head.size()), k);
            }, tag::literal, lit, above);
            if (signer) {
                put_header(tag::signature, sig.size());
                append(out, sig.data(), sig.size());
            }
            return out;
        }

        // The message of the plaintext's packets to the recipients: a
        // PKESK v6 each, SEIPD v2 of AES-256
        expected<vector<byte>, error> seal_to(const std::vector<const Component*>& rec, const secret_bytes& plain, const encrypt_options& o) {
            secret_bytes session(32);
            random::fill(view_mut(ptr(session), 32));
            Bytes msg;
            for (const Component* c : rec) {
                auto pk = pkesk_v6(*c, session);
                if (!pk) {
                    return unexpected<error>(pk.error());
                }
                // rules-lint: ok no secret: msg takes the PKESKs (the session key encrypted to each recipient) and the sealed SEIPD,
                // ciphertext alone; the session key stays in session and the plaintext in plain (secret_bytes)
                packet(msg, tag::pkesk, *pk);
            }
            const Bytes sealed = seipd2_seal(session, cipher::aes256, mode_of(o), ptr(plain), plain.size());
            data_packet(msg, tag::seipd, sealed.data(), sealed.size());
            if (o.armor) {
                return managed(armor("MESSAGE", msg.data(), msg.size()));
            }
            return managed(msg);
        }

        expected<vector<byte>, error> encrypt_to(span<const byte> data, const vector<certificate>& to, const secret_key* signer,
                                                 const encrypt_options& o) {
            auto rec = recipients_of(to);
            if (!rec) {
                return unexpected<error>(rec.error());
            }
            const secret_bytes plain = plaintext_packets(data, signer, o.file_name);
            return seal_to(*rec, plain, o);
        }
    }

    expected<vector<byte>, error> encrypt_packets(const U8* packets, size_t n, const vector<certificate>& to) {
        auto rec = recipients_of(to);
        if (!rec) {
            return unexpected<error>(rec.error());
        }
        secret_bytes plain(n);
        if (n) {
            sgcl::detail::copy_bytes(ptr(plain), packets, n);
        }
        encrypt_options o;
        o.armor = false;
        return seal_to(*rec, plain, o);
    }
}

namespace sgcl::inline v1::crypto::openpgp {
    using namespace detail;

    expected<vector<byte>, error> encrypt(span<const byte> data, const vector<certificate>& to, const encrypt_options& o) {
        return encrypt_to(data, to, nullptr, o);
    }

    expected<vector<byte>, error> encrypt(span<const byte> data, const vector<certificate>& to, const secret_key& signer, const encrypt_options& o) {
        OpenPgpAccess::Use use(OpenPgpAccess::full(signer));
        if (!use) {
            return unexpected<error>(error(errc::closed, string("OpenPGP: encrypt: the signer's key is closed")));
        }
        return encrypt_to(data, to, &signer, o);
    }

    expected<vector<byte>, error> encrypt_with_password(span<const byte> data, span<const byte> password, const encrypt_options& o) {
        secret_bytes session(32);
        random::fill(view_mut(ptr(session), 32));
        Bytes msg;
        packet(msg, tag::skesk, skesk_v6(session, password));
        const secret_bytes plain = plaintext_packets(data, nullptr, o.file_name);
        const Bytes sealed = seipd2_seal(session, cipher::aes256, mode_of(o), ptr(plain), plain.size());
        // rules-lint: ok no secret: msg takes the SKESK (the session key under the password's S2K) and the sealed SEIPD, ciphertext
        // alone; the session key stays in session and the plaintext in plain (secret_bytes), the password in password
        data_packet(msg, tag::seipd, sealed.data(), sealed.size());
        if (o.armor) {
            return managed(armor("MESSAGE", msg.data(), msg.size()));
        }
        return managed(msg);
    }

    namespace {
        // Whether an ESK packet goes with the encrypted data's version
        // (§10.3.2.1: v3 PKESK and v4 SKESK before SEIPD v1, v6 before
        // v2; the others are discarded)
        bool aligned(const Packet& esk, U8 data_version) noexcept {
            if (esk.size < 1) {
                return false;
            }
            const U8 v = esk.body[0];
            if (data_version == 1) {
                return esk.tag == tag::pkesk ? v == 3 : v == 4;
            }
            return v == 6;
        }

        // The version of the encrypted data and, v2, its cipher's key size
        U8 data_version(const Packet& p, size_t& v2_key_size) noexcept {
            v2_key_size = p.size >= 2 && p.body[0] == 2 ? key_size_of(p.body[1]) : 0;
            return p.size ? p.body[0] : 0;
        }

        // The data opened with the first of the sessions it opens with; the
        // first failure's error when none does
        expected<decrypted, error> open_with(const Envelope& e, std::vector<Session>& sessions, const vector<certificate>& verify_with, size_t received) {
            optional<error> first;
            for (const auto& s : sessions) {
                auto plain = open_data(*e.data, s);
                if (!plain) {
                    if (!first) {
                        first = plain.error();
                    }
                    continue;
                }
                auto in = read_inner(std::move(*plain), decompression_budget(received));
                if (!in) {
                    return unexpected<error>(in.error());
                }
                return finish(std::move(*in), verify_with);
            }
            return unexpected<error>(*first);
        }
    }

    expected<decrypted, error> decrypt(span<const byte> message, const vector<secret_key>& keys, const vector<certificate>& verify_with) {
        OpenPgpAccess::Uses uses;
        if (!OpenPgpAccess::use_all(uses, keys)) {
            return unexpected<error>(error(errc::closed, string("OpenPGP: decrypt: a key given is closed")));
        }
        auto raw = message_bytes(message);
        if (!raw) {
            return unexpected<error>(raw.error());
        }
        auto ps = packets_of(ptr(*raw), raw->size());
        if (!ps) {
            return unexpected<error>(ps.error());
        }
        auto e = envelope_of(*ps);
        if (!e) {
            return unexpected<error>(e.error());
        }
        size_t v2_key_size = 0;
        const U8 dv = data_version(*e->data, v2_key_size);
        std::vector<Session> sessions;
        size_t rsa_tries = 0;
        for (const Packet* p : e->sessions) {
            if (p->tag == tag::pkesk && aligned(*p, dv) && try_pkesk(*p, keys, v2_key_size, sessions, rsa_tries) == Got::one) {
                std::swap(sessions.front(), sessions.back());   // the one first
                break;
            }
        }
        // the keys are read no more: the data opens under the session key
        // (the message's own secret), so a close() from here on zeroes them
        // at once (review 1001 O2, DESIGN 1035)
        uses.release();
        if (sessions.empty()) {
            return unexpected<error>(error(errc::invalid_key, string("OpenPGP: the message is not encrypted to any of these keys (or its session key does not open)")));
        }
        return open_with(*e, sessions, verify_with, message.size());
    }

    expected<decrypted, error> decrypt_with_password(span<const byte> message, span<const byte> password,
                                                     const vector<certificate>& verify_with, const limits& l) {
        auto raw = message_bytes(message);
        if (!raw) {
            return unexpected<error>(raw.error());
        }
        auto ps = packets_of(ptr(*raw), raw->size());
        if (!ps) {
            return unexpected<error>(ps.error());
        }
        auto e = envelope_of(*ps);
        if (!e) {
            return unexpected<error>(e.error());
        }
        size_t v2_key_size = 0;
        const U8 dv = data_version(*e->data, v2_key_size);
        std::vector<Session> sessions;
        optional<error> first;
        Budget b(0, l);   // every SKESK's S2K together within the limits
        for (const Packet* p : e->sessions) {
            if (p->tag != tag::skesk || !aligned(*p, dv)) {
                continue;
            }
            Session s;
            auto r = try_skesk(*p, password, l, b, s);
            if (!r) {
                if (!first) {
                    first = r.error();
                }
                continue;
            }
            if (*r) {
                // v4 has no check of its own: each a candidate the data
                // decides, at most 16 (each costs a pass over the data)
                const bool same = std::any_of(sessions.begin(), sessions.end(), [&](const Session& o) {
                    return o.cipher == s.cipher && o.key.size() == s.key.size() && std::memcmp(ptr(o.key), ptr(s.key), s.key.size()) == 0;
                });
                if (!same) {
                    sessions.push_back(std::move(s));
                }
                if (dv == 2 || sessions.size() >= max_rsa_tries) {
                    break;   // v6: the AEAD said it is the one
                }
            }
        }
        if (sessions.empty()) {
            if (first) {
                return unexpected<error>(*first);
            }
            return unexpected<error>(error(errc::authentication, string("OpenPGP: the message does not open with this password")));
        }
        auto r = open_with(*e, sessions, verify_with, message.size());
        if (!r && dv == 1 && r.error().code() == errc::authentication) {
            // SKESK v4 has no check of its own: a wrong password shows here
            return unexpected<error>(error(errc::authentication, string("OpenPGP: the message does not open with this password")));
        }
        return r;
    }

    // --- signatures --------------------------------------------------------------------

    namespace {
        // The lines of a cleartext-signed text: split at LF (the CRs before
        // it dropped: a line written back ends in LF, and a CR left at its
        // end would read as part of its ending), the last empty line (after
        // a final LF) not one
        std::vector<std::string_view> lines_of(const U8* p, size_t n) {
            std::vector<std::string_view> out;
            size_t start = 0;
            for (size_t i = 0; i <= n; ++i) {
                if (i == n || p[i] == '\n') {
                    size_t end = i;
                    while (end > start && p[end - 1] == '\r') {
                        --end;
                    }
                    if (i < n || start < n) {
                        out.emplace_back(reinterpret_cast<const char*>(p + start), end - start);
                    }
                    start = i + 1;
                }
            }
            return out;
        }

        std::string_view trimmed(std::string_view l) noexcept {
            while (!l.empty() && (l.back() == ' ' || l.back() == '\t')) {
                l.remove_suffix(1);
            }
            return l;
        }

        // Whether a line is a well-formed Hash armor header (§6.2.2.3):
        // "Hash: " and a comma-separated list of the hashes' text names
        bool hash_header(std::string_view l) noexcept {
            static constexpr std::string_view key = "Hash: ";
            if (!l.starts_with(key)) {
                return false;
            }
            l.remove_prefix(key.size());
            static constexpr std::string_view names[] = {"MD5", "SHA1", "RIPEMD160", "SHA256", "SHA384", "SHA512", "SHA224", "SHA3-256", "SHA3-512"};
            for (;;) {
                const size_t comma = l.find(',');
                std::string_view name = l.substr(0, comma);
                while (!name.empty() && name.front() == ' ') {
                    name.remove_prefix(1);
                }
                name = trimmed(name);
                if (std::find(std::begin(names), std::end(names), name) == std::end(names)) {
                    return false;
                }
                if (comma == std::string_view::npos) {
                    return true;
                }
                l.remove_prefix(comma + 1);
            }
        }

        // The signed form of cleartext lines (§7.2): trailing spaces and
        // tabs dropped, lines joined by CRLF, no final line ending
        Bytes signed_text(const std::vector<std::string_view>& lines) {
            Bytes out;
            for (size_t i = 0; i < lines.size(); ++i) {
                std::string_view l = lines[i];
                while (!l.empty() && (l.back() == ' ' || l.back() == '\t')) {
                    l.remove_suffix(1);
                }
                if (i) {
                    out.push_back('\r');
                    out.push_back('\n');
                }
                out.insert(out.end(), l.begin(), l.end());
            }
            return out;
        }
    }

    vector<byte> sign(span<const byte> data, const secret_key& key, const sign_options& o) {
        OpenPgpAccess::Use use(OpenPgpAccess::full(key));
        if (!use) {
            throw std::logic_error("sgcl::crypto::openpgp::sign: the key is closed");
        }
        const Signer s = signer_of(OpenPgpAccess::state(key));
        const U8* d = reinterpret_cast<const U8*>(data.data());
        Bytes salt(salt_size_of(hash::sha512));
        random::fill(view_mut(salt.data(), salt.size()));
        switch (o.as) {
            case sign_options::form::detached: {
                Bytes out;
                packet(out, tag::signature, data_signature(s, sigtype::binary, d, data.size(), salt));
                return o.armor ? managed(armor("SIGNATURE", out.data(), out.size())) : managed(out);
            }
            case sign_options::form::inline_: {
                Bytes out;
                packet(out, tag::one_pass, one_pass(s, sigtype::binary, salt));
                Bytes lit;
                literal_head(lit, string());
                lit.insert(lit.end(), d, d + data.size());
                data_packet(out, tag::literal, lit.data(), lit.size());
                packet(out, tag::signature, data_signature(s, sigtype::binary, d, data.size(), salt));
                return o.armor ? managed(armor("MESSAGE", out.data(), out.size())) : managed(out);
            }
            case sign_options::form::cleartext: {
                const auto lines = lines_of(d, data.size());
                const Bytes text = signed_text(lines);
                Bytes sig;
                Bytes h = base_subpackets(*s.key, now_s());
                packet(sig, tag::signature, sign_v6(*s.key, *s.secret, sigtype::text, h, {}, [&](Hasher& hh) { hh.update(text); }, &salt));
                // no Hash header: a v6 signature names its hash itself (§7)
                std::string out = "-----BEGIN PGP SIGNED MESSAGE-----\n\n";
                for (auto l : lines) {
                    if (!l.empty() && l[0] == '-') {
                        out += "- ";   // dash-escaped (§7.1)
                    }
                    out.append(l);
                    out += '\n';
                }
                out += armor("SIGNATURE", sig.data(), sig.size());
                return managed(out);
            }
        }
        return {};
    }

    vector<verification> verify(span<const byte> data, span<const byte> signature, const vector<certificate>& keys) {
        vector<verification> out;
        auto fail = [&](const std::string& why) {
            out.clear();
            verification v;
            v.reason = string(why);
            out.push_back(v);
            return out;
        };
        if (signature.empty()) {
            return fail("no signature (a signed message is read by verify_message)");
        }
        auto raw = dearmor(reinterpret_cast<const U8*>(signature.data()), signature.size());
        if (!raw) {
            return fail(std::string(raw.error().message().as_string_view()));
        }
        auto ps = packets_of(ptr(*raw), raw->size());
        if (!ps) {
            return fail(std::string(ps.error().message().as_string_view()));
        }
        // signatures, markers and padding (§10.4); a critical packet of
        // another type makes the whole sequence not one (§10)
        for (const auto& p : *ps) {
            if (p.tag != tag::signature && p.tag != tag::marker && p.tag != tag::padding && p.tag < 40) {
                return fail("a packet of type " + std::to_string(p.tag) + " among detached signatures");
            }
        }
        Verifier check_all(reinterpret_cast<const U8*>(data.data()), data.size(), keys);
        for (const auto& p : *ps) {
            if (p.tag != tag::signature) {
                continue;
            }
            auto s = signature_of(p.body, p.size);
            Found f;
            if (s) {
                f.sig = std::move(*s);
            } else {
                f.why = p.size && p.body[0] == 3 ? "v3 signature" : std::string(s.error().message().as_string_view());
            }
            // rules-lint: ok no secret: out takes each signature's outcome (key, validity, reason), no byte of the data or of
            // raw (the dearmored detached signatures, public; dearmor gives a secret_bytes since an armor may hold a key);
            // the data's text form lies in check_all's secret_bytes (Verifier::_text)
            out.push_back(check_all.one(f));
        }
        if (out.empty()) {
            return fail("no signature");
        }
        return out;
    }

    expected<verified, error> verify_message(span<const byte> message, const vector<certificate>& keys) {
        const U8* d = reinterpret_cast<const U8*>(message.data());
        verified out;
        auto signatures = [&](const std::vector<Found>& found, const U8* data, size_t n) {
            Verifier check_all(data, n, keys);
            for (const auto& f : found) {
                out.signatures.push_back(check_all.one(f));
            }
            out.data = vector<byte>(reinterpret_cast<const byte*>(data), reinterpret_cast<const byte*>(data) + n);
        };
        // cleartext signed (§7)
        static constexpr std::string_view head = "-----BEGIN PGP SIGNED MESSAGE-----";
        size_t i = 0;
        while (i < message.size() && (d[i] == ' ' || d[i] == '\t' || d[i] == '\r' || d[i] == '\n')) {
            ++i;
        }
        if (message.size() - i >= head.size() && std::memcmp(d + i, head.data(), head.size()) == 0) {
            const auto all = lines_of(d + i, message.size() - i);
            // the header line whole (§6.2.1: nothing after it but white space)
            if (trimmed(all[0]) != head) {
                return unexpected<error>(malformed("a cleartext signed message whose header line is not one"));
            }
            // between it and the empty line, well-formed Hash headers alone
            // (§7.1, §6.2.2.3: anything else declines every signature)
            size_t l = 1;
            bool headers_ok = true;
            while (l < all.size() && !trimmed(all[l]).empty()) {
                headers_ok = headers_ok && hash_header(trimmed(all[l]));
                ++l;
            }
            ++l;
            std::vector<std::string_view> text;
            size_t sig_line = l;
            for (; sig_line < all.size(); ++sig_line) {
                std::string_view t = all[sig_line];
                if (t.starts_with("-----BEGIN PGP SIGNATURE-----")) {
                    break;
                }
                if (t.starts_with("- ")) {
                    t.remove_prefix(2);
                }
                text.push_back(t);
            }
            if (sig_line >= all.size()) {
                return unexpected<error>(malformed("a cleartext signed message without its signature"));
            }
            const Bytes signed_bytes = signed_text(text);
            const U8* sig_at = reinterpret_cast<const U8*>(all[sig_line].data());
            auto raw = dearmor(sig_at, size_t(d + message.size() - sig_at));
            if (!raw) {
                return unexpected<error>(raw.error());
            }
            auto ps = packets_of(ptr(*raw), raw->size());
            if (!ps) {
                return unexpected<error>(ps.error());
            }
            std::vector<Found> found;
            for (const auto& p : *ps) {
                if (p.tag != tag::signature) {
                    continue;
                }
                auto s = signature_of(p.body, p.size);
                Found f;
                if (s) {
                    f.sig = std::move(*s);
                } else {
                    f.why = std::string(s.error().message().as_string_view());
                }
                if (!headers_ok) {
                    f.sig = nullopt;
                    f.why = "a cleartext signed message with an armor header other than a well-formed Hash (§7.1)";
                }
                found.push_back(std::move(f));
            }
            if (found.empty()) {
                return unexpected<error>(malformed("a cleartext signed message without a signature packet"));
            }
            signatures(found, signed_bytes.data(), signed_bytes.size());
            return out;
        }
        // an inline signed message
        auto raw = dearmor(d, message.size());
        if (!raw) {
            return unexpected<error>(raw.error());
        }
        const size_t received = message.size();
        auto in = read_inner(std::move(*raw), decompression_budget(received));
        if (!in) {
            return unexpected<error>(in.error());
        }
        signatures(in->sigs, ptr(in->data), in->data.size());
        out.file_name = string(in->file_name);
        return out;
    }
}

// --- streams ---------------------------------------------------------------------------

namespace sgcl::inline v1::crypto::openpgp::detail {
    namespace {
        constexpr size_t part_size = 65536;            // partial-length parts written
        constexpr size_t max_session_packet = 1u << 16;   // a PKESK or SKESK read from a stream
        constexpr size_t max_stream_v1 = size_t(64) << 20;      // SEIPD v1 held whole in a stream

        io::error io_fail(const error& e, const char* op) {
            return io::error(make_error_code(e.code()), string(op), e.message());
        }

        io::error io_fail(errc c, const char* op, const char* what) {
            return io::error(make_error_code(c), string(op), string(what));
        }

        struct WriterSink {
            const io::writer& w;

            expected<void, io::error> write(const U8* p, size_t n) {
                if (n == 0) {
                    return {};
                }
                auto r = w.write(view(p, n));
                if (!r) {
                    return unexpected<io::error>(r.error());
                }
                return {};
            }
        };

        // A packet of unknown length written to Sink in partial-length parts
        // of 64 KiB (§4.2.1.4), the last one of a definite length
        template<class Sink>
        struct PartialOut {
            Sink& sink;
            U8 tag;
            secret_bytes buf;
            bool started = false;

            PartialOut(Sink& s, U8 t) : sink(s), tag(t) {
                reserve(buf, part_size);
            }

            expected<void, io::error> write(const U8* p, size_t n) {
                while (n) {
                    const size_t take = part_size - buf.size() < n ? part_size - buf.size() : n;
                    append(buf, p, take);
                    p += take;
                    n -= take;
                    if (buf.size() == part_size && n) {   // more follows: a partial part
                        U8 head[2] = {U8(0xc0 | tag), U8(224 + 16)};
                        if (auto r = sink.write(started ? head + 1 : head, started ? 1 : 2); !r) {
                            return r;
                        }
                        started = true;
                        if (auto r = sink.write(ptr(buf), buf.size()); !r) {
                            return r;
                        }
                        buf.resize(0);   // the bytes zeroed, the room kept
                    }
                }
                return {};
            }

            expected<void, io::error> finish() {
                Bytes head;
                if (!started) {
                    head.push_back(U8(0xc0 | tag));
                }
                const size_t n = buf.size();
                if (n < 192) {
                    head.push_back(U8(n));
                } else if (n < 8384) {
                    head.push_back(U8(((n - 192) >> 8) + 192));
                    head.push_back(U8(n - 192));
                } else {
                    head.push_back(255);
                    head.push_back(U8(n >> 24));
                    head.push_back(U8(n >> 16));
                    head.push_back(U8(n >> 8));
                    head.push_back(U8(n));
                }
                if (auto r = sink.write(head.data(), head.size()); !r) {
                    return r;
                }
                return sink.write(ptr(buf), buf.size());
            }
        };

        // SEIPD v2's chunks of a plaintext written as it comes
        // The binary form, or armor written as it comes (§6: lines of 64
        // characters, no CRC)
        struct ArmorOut {
            const io::writer& w;
            bool armor;
            U8 pending[48];
            size_t have = 0;

            expected<void, io::error> raw(const char* p, size_t n) {
                auto r = w.write(view(reinterpret_cast<const U8*>(p), n));
                if (!r) {
                    return unexpected<io::error>(r.error());
                }
                return {};
            }

            expected<void, io::error> begin() {
                return armor ? raw("-----BEGIN PGP MESSAGE-----\n\n", 29) : expected<void, io::error>();
            }

            expected<void, io::error> line(size_t n) {
                const auto& codec = encoding::base64::standard;
                char out[66];
                const size_t k = codec.encode_to(span<char>(out, 64), view(pending, n));
                out[k] = '\n';
                have = 0;
                return raw(out, k + 1);
            }

            expected<void, io::error> write(const U8* p, size_t n) {
                if (!armor) {
                    return n ? raw(reinterpret_cast<const char*>(p), n) : expected<void, io::error>();
                }
                while (n) {
                    const size_t take = 48 - have < n ? 48 - have : n;
                    sgcl::detail::copy_bytes(pending + have, p, take);
                    have += take;
                    p += take;
                    n -= take;
                    if (have == 48) {
                        if (auto r = line(48); !r) {
                            return r;
                        }
                    }
                }
                return {};
            }

            expected<void, io::error> end() {
                if (!armor) {
                    return {};
                }
                if (have) {
                    if (auto r = line(have); !r) {
                        return r;
                    }
                }
                return raw("-----END PGP MESSAGE-----\n", 26);
            }
        };

        struct ChunkSeal {
            PartialOut<ArmorOut>& out;
            Seipd2Keys keys;
            U8 c, mode;
            size_t cs;
            secret_bytes buf;
            Bytes sealed;
            uint64_t index = 0;
            uint64_t total = 0;

            ChunkSeal(PartialOut<ArmorOut>& o, Seipd2Keys k, U8 cipher_algo, U8 m, size_t chunk)
            : out(o), keys(std::move(k)), c(cipher_algo), mode(m), cs(chunk), buf(chunk), sealed(chunk + 16) {
                buf.resize(0);   // the room of a chunk kept
            }

            expected<void, io::error> seal() {
                U8 nonce[16];
                chunk_nonce(keys, index, nonce);
                aead_seal(c, mode, ptr(keys.key), nonce, keys.info, 5, ptr(buf), buf.size(), sealed.data());
                total += buf.size();
                ++index;
                auto r = out.write(sealed.data(), buf.size() + 16);
                buf.resize(0);   // the bytes zeroed, the room kept
                return r;
            }

            expected<void, io::error> write(const U8* p, size_t n) {
                while (n) {
                    const size_t take = cs - buf.size() < n ? cs - buf.size() : n;
                    append(buf, p, take);
                    p += take;
                    n -= take;
                    if (buf.size() == cs) {
                        if (auto r = seal(); !r) {
                            return r;
                        }
                    }
                }
                return {};
            }

            expected<void, io::error> finish() {
                if (!buf.empty()) {
                    if (auto r = seal(); !r) {
                        return r;
                    }
                }
                U8 nonce[16];
                chunk_nonce(keys, index, nonce);
                U8 ad[13];
                std::memcpy(ad, keys.info, 5);
                be64(ad + 5, total);
                U8 tag_bytes[16];
                aead_seal(c, mode, ptr(keys.key), nonce, ad, 13, nullptr, 0, tag_bytes);
                return out.write(tag_bytes, 16);
            }
        };

        // --- reading a stream ------------------------------------------------------

        // The input's bytes, armor decoded as it comes when the input is armored
        class Source {
        public:
            explicit Source(const io::reader& in) : _in(in) {}

            // up to n bytes into p; 0 at the end
            expected<size_t, io::error> read(U8* p, size_t n) {
                if (!_sniffed) {
                    if (auto r = _sniff(); !r) {
                        return unexpected<io::error>(r.error());
                    }
                }
                if (!_armored) {
                    if (_head_at < _head.size()) {
                        const size_t k = _head.size() - _head_at < n ? _head.size() - _head_at : n;
                        sgcl::detail::copy_bytes(p, _head.data() + _head_at, k);
                        _head_at += k;
                        return k;
                    }
                    auto r = _in.read(view_mut(p, n));
                    if (!r) {
                        return unexpected<io::error>(r.error());
                    }
                    return *r;
                }
                while (_out_at == _out.size()) {
                    if (_done) {
                        return size_t(0);
                    }
                    if (auto r = _decode_more(); !r) {
                        return unexpected<io::error>(r.error());
                    }
                }
                const size_t k = _out.size() - _out_at < n ? _out.size() - _out_at : n;
                sgcl::detail::copy_bytes(p, ptr(_out) + _out_at, k);
                _out_at += k;
                return k;
            }

            // exactly n bytes, or an error (cut short: errc::malformed)
            expected<void, io::error> read_exact(U8* p, size_t n, const char* what) {
                size_t got = 0;
                while (got < n) {
                    auto r = read(p + got, n - got);
                    if (!r) {
                        return unexpected<io::error>(r.error());
                    }
                    if (*r == 0) {
                        return unexpected<io::error>(io_fail(errc::malformed, "sgcl::crypto::openpgp::decrypt_stream", what));
                    }
                    got += *r;
                }
                return {};
            }

            // The armor read on to its tail line once the message's
            // packets are read, as decrypt reads it: the decoded bytes
            // between them let go of, no tail line decrypt's error. A
            // binary message needs nothing
            expected<void, io::error> armor_end() {
                while (_armored && !_done) {
                    if (auto r = _decode_more(); !r) {
                        return r;
                    }
                }
                if (_armored && !_in_end) {
                    return unexpected<io::error>(io_fail(errc::malformed, "sgcl::crypto::openpgp::decrypt_stream", "armor without its end line"));
                }
                return {};
            }

            // as many as there are up to n (fewer only at the end)
            expected<size_t, io::error> read_most(U8* p, size_t n) {
                size_t got = 0;
                while (got < n) {
                    auto r = read(p + got, n - got);
                    if (!r) {
                        return unexpected<io::error>(r.error());
                    }
                    if (*r == 0) {
                        break;
                    }
                    got += *r;
                }
                return got;
            }

        private:
            const io::reader& _in;
            bool _sniffed = false, _armored = false, _done = false, _in_body = false, _in_end = false;
            bool _crc = false;         // a CRC line read: the tail line comes next
            bool _padded = false;      // the data's padding read: a CRC line or the tail line comes next
            bool _line_data = false;   // base64 of the current line went straight through
            bool _line_lead = false;   // the current line began with white space, which went through
            Bytes _head;
            size_t _head_at = 0;
            std::string _line;          // the raw line being read
            std::string _tail;          // the tail line the header line asks for (an armor line: 4 KiB at most)
            std::string _chars;         // base64 characters not yet decoded (fewer than 4)
            secret_bytes _out;                // decoded bytes not yet given
            size_t _out_at = 0;
            bool _headers = false;

            expected<void, io::error> _sniff() {
                _sniffed = true;
                _head.resize(64);
                size_t got = 0;
                while (got < _head.size()) {
                    auto r = _in.read(view_mut(_head.data() + got, _head.size() - got));
                    if (!r) {
                        return unexpected<io::error>(r.error());
                    }
                    if (*r == 0) {
                        break;
                    }
                    got += *r;
                }
                _head.resize(got);
                _armored = armored(_head.data(), _head.size());
                return {};
            }

            // one raw block more, its lines through the armor's states
            expected<void, io::error> _decode_more() {
                U8 block[16384];
                size_t n;
                if (_head_at < _head.size()) {
                    n = _head.size() - _head_at;
                    sgcl::detail::copy_bytes(block, _head.data() + _head_at, n);
                    _head_at = _head.size();
                } else {
                    auto r = _in.read(view_mut(block, sizeof block));
                    if (!r) {
                        return unexpected<io::error>(r.error());
                    }
                    n = *r;
                }
                _out.resize(0);   // the bytes zeroed, the room kept
                _out_at = 0;
                if (n == 0) {
                    if (!_line.empty() && !_done) {
                        // the last line without its line feed, read as a
                        // line (decrypt reads it so)
                        if (auto r = _end_line(); !r) {
                            _done = true;
                            return r;
                        }
                    }
                    _done = true;
                    if (!_in_end) {
                        return unexpected<io::error>(io_fail(errc::malformed, "sgcl::crypto::openpgp::decrypt_stream", "armor without its end line"));
                    }
                    return {};
                }
                for (size_t i = 0; i < n && !_done; ++i) {
                    const char ch = char(block[i]);
                    if (ch != '\n') {
                        // What a line holds that did not go straight through
                        // is bounded in every part of the armor, as the head's
                        // lines are: 4 KiB, where RFC 9580 6 wraps the data at
                        // 76 characters; past it the input is refused, never
                        // held (the memory of one block, also for a line after
                        // the message's data, which armor_end reads). An
                        // Armor Header has no limit (6.2.2) and is ignored:
                        // past 4 KiB only that it is one is kept
                        if (_line.size() > 4096) {
                            if (_in_body && !_headers && _line.find(": ") != std::string::npos) {
                                _line.assign("-: ");
                            } else {
                                return unexpected<io::error>(io_fail(errc::malformed, "sgcl::crypto::openpgp::decrypt_stream", "an armor line above 4 KiB"));
                            }
                        }
                        if (_in_body && _headers && _line.empty()) {
                            // base64 characters go straight through, and so
                            // does white space before and between them (RFC
                            // 9580 6: ignored), as decrypt drops it; a line
                            // that starts with white space is no CRC line and
                            // no tail line (6.1, 6.2.1)
                            if (base64_char(block[i])) {
                                // the run of base64 characters from here, its
                                // whole groups decoded straight into _out by
                                // crypto's constant-time coder (no table a
                                // character indexes, no branch on a value;
                                // RULES 3.17), which takes every run whole:
                                // its characters are all of the alphabet, its
                                // length whole groups, no padding
                                size_t j = i;
                                while (j < n && base64_char(block[j])) {
                                    ++j;
                                }
                                _line_data = true;
                                size_t at = i;
                                while (!_chars.empty() && at < j) {
                                    _chars += char(block[at++]);
                                    if (_chars.size() == 4) {
                                        _flush_chars();
                                    }
                                }
                                if (const size_t groups = (j - at) / 4; groups > 0) {
                                    const size_t old = _out.size();
                                    grow(_out, old + 3 * groups);
                                    size_t written = 0;
                                    (void)crypto::detail::ct_text::base64_decode_strict(reinterpret_cast<const char*>(block + at), 4 * groups, ptr(_out) + old, &written);
                                    at += 4 * groups;
                                }
                                while (at < j) {
                                    _chars += char(block[at++]);
                                }
                                i = j - 1;
                                continue;
                            }
                            if (ch == ' ' || ch == '\t') {
                                _line_lead |= !_line_data;
                                continue;
                            }
                        }
                        _line += ch;
                        continue;
                    }
                    if (auto r = _end_line(); !r) {
                        return r;
                    }
                }
                return {};
            }

            // Whether c is a character of base64's alphabet (RFC 4648 4), by
            // crypto's constant-time coder: what a line holds is the armor's
            // structure, its values never chosen by a branch or a table
            static bool base64_char(U8 c) noexcept {
                uint32_t bad = 0;
                (void)crypto::detail::ct_text::base64_value(c, bad);
                return bad == 0;
            }

            void _flush_chars() {
                uint32_t bad = 0;   // the characters are the alphabet's: base64_char took them
                auto value = [&bad](char c) -> uint32_t {
                    return crypto::detail::ct_text::base64_value(U8(c), bad);
                };
                const uint32_t v = value(_chars[0]) << 18 | value(_chars[1]) << 12 | value(_chars[2]) << 6 | value(_chars[3]);
                const U8 three[3] = {U8(v >> 16), U8(v >> 8), U8(v)};
                append(_out, three, 3);
                _chars.clear();
            }

            expected<void, io::error> _end_line() {
                std::string l = std::move(_line);
                _line.clear();
                const bool data = _line_data;   // base64 went straight through before l
                const bool lead = _line_lead;   // white space went through before l
                _line_data = false;
                _line_lead = false;
                while (!l.empty() && (l.back() == '\r' || l.back() == ' ' || l.back() == '\t')) {
                    l.pop_back();
                }
                if (!_in_body) {
                    // -----BEGIN PGP <label>----- (the white space before it
                    // skipped, as armored() skips it), read as decrypt reads
                    // it; the tail line is it with END for BEGIN (RFC 9580 6.2)
                    std::string_view h(l);
                    while (!h.empty() && (h.front() == ' ' || h.front() == '\t')) {
                        h.remove_prefix(1);
                    }
                    if (h.starts_with("-----BEGIN PGP ")) {
                        if (h.size() < 20 || !h.ends_with("-----")) {
                            return unexpected<io::error>(io_fail(errc::malformed, "sgcl::crypto::openpgp::decrypt_stream", "an armor line that is not one"));
                        }
                        const std::string_view label = h.substr(15, h.size() - 20);
                        _tail.reserve(label.size() + 18);
                        _tail.assign("-----END PGP ").append(label).append("-----");
                        _in_body = true;
                    }
                    return {};
                }
                if (!_headers) {
                    if (l.empty()) {
                        _headers = true;
                    } else if (l.find(": ") == std::string::npos) {
                        _headers = true;   // no header lines and no blank line
                        return _data_line(l, data, lead);
                    }
                    return {};
                }
                return _data_line(l, data, lead);
            }

            // A line of the armor's body: l is what did not go straight
            // through, after `data` base64 characters or `lead` white space
            // that did
            expected<void, io::error> _data_line(const std::string& l, bool data, bool lead) {
                if (_crc) {
                    // the line after the CRC: the tail line, as decrypt
                    // requires it
                    if (lead || l != _tail) {
                        return unexpected<io::error>(io_fail(errc::malformed, "sgcl::crypto::openpgp::decrypt_stream", "armor without its end line"));
                    }
                    _in_end = true;
                    _done = true;
                    return {};
                }
                // the tail line; a CRC line as decrypt tells it, '=' and four
                // characters alone on their line (not checked, §6.1), the
                // tail line after it; padding, '=' after the data's last
                // characters, then nothing but a CRC line or the tail line:
                // no base64 either, which went straight through (`data`)
                const bool tail = !data && !lead && l == _tail;
                if (!data && !lead && !tail && l.starts_with("-----END PGP ")) {
                    // a tail line cut, of another label or without its
                    // dashes: no end line, as decrypt says it
                    return unexpected<io::error>(io_fail(errc::malformed, "sgcl::crypto::openpgp::decrypt_stream", "armor without its end line"));
                }
                const bool crc = !data && !lead && l.size() == 5 && l[0] == '=';
                const bool padding = !tail && !crc && !l.empty() && l[0] == '=';
                if (_padded && !tail && !crc && (data || !l.empty())) {
                    return unexpected<io::error>(io_fail(errc::malformed, "sgcl::crypto::openpgp::decrypt_stream", "armor whose data is not base64"));
                }
                if (tail || crc || padding) {
                    if (!_chars.empty()) {
                        auto bad = [] {
                            return unexpected<io::error>(io_fail(errc::malformed, "sgcl::crypto::openpgp::decrypt_stream", "armor whose data is not base64"));
                        };
                        // a last group with its padding: "xx==" or "xxx="
                        std::string c = _chars;
                        size_t pad = 0;
                        for (char ch : l) {
                            if (ch == '=') {
                                ++pad;
                            }
                        }
                        (void)pad;
                        if (c.size() == 1) {
                            return bad();
                        }
                        while (c.size() < 4) {
                            c += 'A';
                        }
                        const size_t keep = _chars.size() - 1;
                        _chars = c;
                        _flush_chars();
                        _out.resize(_out.size() - (3 - keep));
                    }
                    if (tail) {
                        _in_end = true;
                        _done = true;
                    } else if (crc) {
                        _crc = true;
                    } else if (l.find_first_not_of('=') != std::string::npos) {
                        return unexpected<io::error>(io_fail(errc::malformed, "sgcl::crypto::openpgp::decrypt_stream", "armor whose data is not base64"));
                    } else {
                        _padded = true;
                    }
                    return {};
                }
                if (l.starts_with('-')) {
                    // a tail line cut or misspelt: no tail line, as decrypt
                    // says it
                    return unexpected<io::error>(io_fail(errc::malformed, "sgcl::crypto::openpgp::decrypt_stream", "armor without its end line"));
                }
                for (char ch : l) {
                    if (ch == '=' || ch == ' ' || ch == '\t' || ch == '\r') {
                        continue;   // padding; white space (§6: ignored)
                    }
                    if (!base64_char(U8(ch))) {
                        return unexpected<io::error>(io_fail(errc::malformed, "sgcl::crypto::openpgp::decrypt_stream", "armor whose data is not base64"));
                    }
                    _chars += ch;
                    if (_chars.size() == 4) {
                        _flush_chars();
                    }
                }
                return {};
            }
        };

        // A packet's header from the source: its tag and its first length
        struct Head {
            U8 tag = 0;
            bool partial = false;
            size_t len = 0;   // of this part
        };

        expected<bool, io::error> length_of(Source& s, Head& h, bool first) {
            U8 o;
            auto r = s.read_most(&o, 1);
            if (!r) {
                return unexpected<io::error>(r.error());
            }
            if (*r == 0) {
                return false;
            }
            if (o < 192) {
                h.len = o;
                h.partial = false;
            } else if (o < 224) {
                U8 o2;
                if (auto e = s.read_exact(&o2, 1, "a packet length cut short"); !e) {
                    return unexpected<io::error>(e.error());
                }
                h.len = (size_t(o - 192) << 8) + o2 + 192;
                h.partial = false;
            } else if (o == 255) {
                U8 b[4];
                if (auto e = s.read_exact(b, 4, "a packet length cut short"); !e) {
                    return unexpected<io::error>(e.error());
                }
                h.len = size_t(b[0]) << 24 | size_t(b[1]) << 16 | size_t(b[2]) << 8 | b[3];
                h.partial = false;
            } else {
                h.len = size_t(1) << (o & 0x1f);
                h.partial = true;
                if (first && h.len < 512) {
                    return unexpected<io::error>(io_fail(errc::malformed, "sgcl::crypto::openpgp::decrypt_stream", "a first partial length under 512 bytes"));
                }
            }
            return true;
        }

        // the next packet's header; false at the end
        expected<bool, io::error> head_of(Source& s, Head& h) {
            U8 b;
            auto r = s.read_most(&b, 1);
            if (!r) {
                return unexpected<io::error>(r.error());
            }
            if (*r == 0) {
                return false;
            }
            if (!(b & 0x80)) {
                return unexpected<io::error>(io_fail(errc::malformed, "sgcl::crypto::openpgp::decrypt_stream", "a packet header without its top bit"));
            }
            if (b & 0x40) {
                h.tag = b & 0x3f;
                auto l = length_of(s, h, true);
                if (!l) {
                    return unexpected<io::error>(l.error());
                }
                if (!*l) {
                    return unexpected<io::error>(io_fail(errc::malformed, "sgcl::crypto::openpgp::decrypt_stream", "a packet header cut short"));
                }
                if (h.partial && h.tag != tag::seipd && h.tag != tag::sed && h.tag != tag::literal && h.tag != tag::compressed) {
                    return unexpected<io::error>(io_fail(errc::malformed, "sgcl::crypto::openpgp::decrypt_stream", "a partial length on a packet that cannot have one"));
                }
                return true;
            }
            h.tag = (b >> 2) & 0x0f;
            h.partial = false;
            const int t = b & 3;
            if (t == 3) {
                return unexpected<io::error>(io_fail(errc::unsupported, "sgcl::crypto::openpgp::decrypt_stream", "a legacy packet of indeterminate length"));
            }
            const size_t k = size_t(1) << t;
            U8 l[4];
            if (auto e = s.read_exact(l, k, "a packet header cut short"); !e) {
                return unexpected<io::error>(e.error());
            }
            h.len = 0;
            for (size_t i = 0; i < k; ++i) {
                h.len = h.len << 8 | l[i];
            }
            return true;
        }

        // The body of a packet as it comes, its parts joined
        struct Body {
            Source& s;
            Head h;
            size_t left;

            Body(Source& src, const Head& head) : s(src), h(head), left(head.len) {}

            // up to n bytes; 0 at the body's end
            expected<size_t, io::error> read(U8* p, size_t n) {
                while (left == 0) {
                    if (!h.partial) {
                        return size_t(0);
                    }
                    auto l = length_of(s, h, false);
                    if (!l) {
                        return unexpected<io::error>(l.error());
                    }
                    if (!*l) {
                        return unexpected<io::error>(io_fail(errc::malformed, "sgcl::crypto::openpgp::decrypt_stream", "a partial body without its last part"));
                    }
                    left = h.len;
                }
                const size_t k = left < n ? left : n;
                auto r = s.read(p, k);
                if (!r) {
                    return unexpected<io::error>(r.error());
                }
                if (*r == 0) {
                    return unexpected<io::error>(io_fail(errc::malformed, "sgcl::crypto::openpgp::decrypt_stream", "a packet body cut short"));
                }
                left -= *r;
                return *r;
            }

            expected<size_t, io::error> read_most(U8* p, size_t n) {
                size_t got = 0;
                while (got < n) {
                    auto r = read(p + got, n - got);
                    if (!r) {
                        return unexpected<io::error>(r.error());
                    }
                    if (*r == 0) {
                        break;
                    }
                    got += *r;
                }
                return got;
            }
        };

        // The plaintext's packets parsed as they come, in layers: a literal
        // data packet's data written out; one-pass signatures, signatures,
        // padding passed over; a compressed packet's data decoded as it
        // arrives (the hook's Inflater, a window at a time) and the packets
        // it holds parsed the same way one layer down, at most 8 layers
        // (iteratively: a layer's input is the window of the one above).
        // Nothing of the data is gathered, so a stream holds the decoders'
        // windows and a packet header whatever the message's size; the
        // decompression of all layers gives at most 64 times the plaintext
        // received so far and 16 MiB. Every window is zeroed before it goes
        // (the Inflaters')
        class InnerStream {
        public:
            explicit InnerStream(const io::writer& out) : _out{out} {}

            expected<void, io::error> feed(const U8* p, size_t n) {
                _received += n;
                _layers[0].in = p;
                _layers[0].end = p + n;
                return _run();
            }

            expected<void, io::error> finish() {
                _layers[0].ended = true;
                if (auto r = _run(); !r) {
                    return r;
                }
                if (!_literal_seen) {
                    return _fail(errc::malformed, "a message without literal data");
                }
                return {};
            }

        private:
            static constexpr const char* op = "sgcl::crypto::openpgp::decrypt_stream";

            enum class State : U8 { header, part_length, body };

            // A compressed packet of the layer: none; its header read, its
            // algorithm (the first byte) not yet; its data being decoded;
            // decoded whole, the layer below closing; the layer below
            // closed, the packet's bytes after its data passed over
            enum class Comp : U8 { none, algorithm, decoding, closing, closed };

            struct Layer {
                const U8* in = nullptr;   // the input not read yet
                const U8* end = nullptr;
                bool ended = false;       // nothing follows end
                // the packet being read
                State state = State::header;
                U8 hdr[6] = {};           // its header or partial length so far
                U8 hdr_n = 0;
                U8 tag = 0;
                bool partial = false;
                bool indeterminate = false;   // a legacy packet to the layer's end
                size_t left = 0;
                size_t lit_field = 0;   // literal: bytes of its head seen (format, name length, name, date)
                size_t lit_head = 6;    // the head's length, known after its second byte
                bool had_compressed = false;
                // its compressed packet
                Comp comp = Comp::none;
                bool counted = false;      // its output counts against the budget (not algorithm 0)
                std::unique_ptr<Inflater> dec;
                const U8* din = nullptr;   // the packet's data given to dec, not taken yet
                const U8* dend = nullptr;
                bool dec_more = false;     // dec holds more to give
                bool dec_final = false;    // the packet ended: dec has all its data
                bool dec_done = false;     // dec's data ended
            };

            WriterSink _out;
            Layer _layers[max_depth];
            bool _literal_seen = false;
            size_t _received = 0;   // the plaintext fed
            size_t _produced = 0;   // what the layers' decompression gave

            unexpected<io::error> _fail(errc c, const char* what) const {
                return unexpected<io::error>(io_fail(c, op, what));
            }

            expected<void, io::error> _run() {
                size_t i = 0;
                for (;;) {
                    Layer& l = _layers[i];
                    if (l.comp == Comp::decoding) {
                        if (l.dec_done) {
                            // the layer below ends with the data
                            l.comp = Comp::closing;
                            Layer& c = _layers[i + 1];
                            c.in = c.end = nullptr;
                            c.ended = true;
                            ++i;
                            continue;
                        }
                        if (l.din != l.dend || l.dec_more || l.dec_final) {
                            const U8* out = nullptr;
                            size_t n = 0;
                            const auto st = l.dec->decode(l.din, l.dend, l.dec_final, out, n);
                            if (st == Inflater::Status::failed || (st == Inflater::Status::need_input && l.dec_final) ||
                                (st == Inflater::Status::more && n == 0)) {
                                return _fail(errc::malformed, not_decoded);
                            }
                            if (l.counted) {
                                _produced += n;
                                if (_produced > decompression_budget(_received)) {
                                    return _fail(errc::malformed, over_budget);
                                }
                            }
                            l.dec_more = st == Inflater::Status::more;
                            if (st == Inflater::Status::done) {
                                l.dec_done = true;
                                l.din = l.dend;   // bytes after the data: passed over
                            }
                            if (n) {
                                Layer& c = _layers[i + 1];
                                c.in = out;
                                c.end = out + n;
                                ++i;
                            }
                            continue;
                        }
                    }
                    if (l.in != l.end) {
                        if (auto r = _parse(i); !r) {
                            return r;
                        }
                        continue;
                    }
                    if (!l.ended) {
                        if (i == 0) {
                            return {};   // more of the plaintext needed
                        }
                        --i;   // more of the layer above
                        continue;
                    }
                    // the layer's input ended: a packet to its end ends with it
                    if (l.state == State::body && l.indeterminate) {
                        l.indeterminate = false;
                        l.left = 0;
                        if (auto r = _packet_end(i); !r) {
                            return r;
                        }
                        continue;
                    }
                    if (l.state != State::header || l.hdr_n != 0) {
                        return _fail(errc::malformed, "the plaintext ends inside a packet");
                    }
                    if (i == 0) {
                        return {};
                    }
                    // closed: the layer above lets its decoder go (zeroed)
                    // and reads on
                    --i;
                    Layer& p = _layers[i];
                    p.dec.reset();
                    p.comp = p.dec_final ? Comp::none : Comp::closed;
                    p.din = p.dend = nullptr;
                    p.dec_more = p.dec_final = p.dec_done = false;
                }
            }

            // Layer i's input read until it ends, or until data waits for
            // the decoder of its compressed packet, or that packet ends
            expected<void, io::error> _parse(size_t i) {
                Layer& l = _layers[i];
                while (l.in != l.end) {
                    switch (l.state) {
                        case State::header: {
                            l.hdr[l.hdr_n++] = *l.in++;
                            if (auto r = _header_done(i); !r) {
                                return r;
                            }
                            break;
                        }
                        case State::part_length: {
                            l.hdr[l.hdr_n++] = *l.in++;
                            if (auto r = _part_done(i); !r) {
                                return r;
                            }
                            break;
                        }
                        case State::body: {
                            const size_t have = size_t(l.end - l.in);
                            const size_t k = l.left < have ? l.left : have;
                            const U8* p = l.in;
                            l.in += k;
                            l.left -= k;
                            if (auto r = _body(i, p, k); !r) {
                                return r;
                            }
                            if (l.left == 0) {
                                if (l.partial) {
                                    l.state = State::part_length;
                                    l.hdr_n = 0;
                                } else if (auto r = _packet_end(i); !r) {
                                    return r;
                                }
                            }
                            break;
                        }
                    }
                    if (l.comp == Comp::decoding && (l.din != l.dend || l.dec_final)) {
                        return {};   // the decoder first
                    }
                }
                return {};
            }

            // the length octets in hdr from at: the part's length, or nullopt for more octets needed
            static optional<size_t> _length(const Layer& l, size_t at, bool& partial) {
                if (l.hdr_n <= at) {
                    return nullopt;
                }
                const U8 o = l.hdr[at];
                partial = false;
                if (o < 192) {
                    return size_t(o);
                }
                if (o < 224) {
                    if (l.hdr_n < at + 2) {
                        return nullopt;
                    }
                    return (size_t(o - 192) << 8) + l.hdr[at + 1] + 192;
                }
                if (o == 255) {
                    if (l.hdr_n < at + 5) {
                        return nullopt;
                    }
                    return size_t(l.hdr[at + 1]) << 24 | size_t(l.hdr[at + 2]) << 16 | size_t(l.hdr[at + 3]) << 8 | l.hdr[at + 4];
                }
                partial = true;
                return size_t(1) << (o & 0x1f);
            }

            // A packet of layer i begins: the grammar of §10.3 (one literal
            // data packet, a compressed packet beside nothing else)
            expected<void, io::error> _begin(size_t i) {
                Layer& l = _layers[i];
                if (l.tag == tag::literal) {
                    if (_literal_seen) {
                        return _fail(errc::malformed, "a message of two literal data packets");
                    }
                    _literal_seen = true;
                    l.lit_field = 0;
                    l.lit_head = 6;
                } else if (l.tag == tag::compressed) {
                    if (_literal_seen || l.had_compressed) {
                        return _fail(errc::malformed, "a compressed packet beside literal data");
                    }
                    l.had_compressed = true;
                    l.comp = Comp::algorithm;
                } else if (l.tag != tag::one_pass && l.tag != tag::signature && l.tag != tag::padding && l.tag != tag::marker && l.tag < 40) {
                    char what[64];
                    std::snprintf(what, sizeof what, "a packet of type %u in a message's plaintext", unsigned(l.tag));
                    return _fail(errc::malformed, what);
                }
                l.hdr_n = 0;
                l.state = State::body;
                if (l.left == 0 && !l.partial) {
                    return _packet_end(i);
                }
                if (l.left == 0) {
                    l.state = State::part_length;
                }
                return {};
            }

            expected<void, io::error> _header_done(size_t i) {
                Layer& l = _layers[i];
                const U8 b = l.hdr[0];
                if (!(b & 0x80)) {
                    return _fail(errc::malformed, "a packet header without its top bit in the plaintext");
                }
                if (!(b & 0x40)) {
                    const int t = b & 3;
                    if (t == 3) {
                        // indeterminate (§4.2.2): to the layer's end, as
                        // GnuPG writes its compressed packets
                        l.tag = (b >> 2) & 0x0f;
                        if (l.tag != tag::literal && l.tag != tag::compressed) {
                            return _fail(errc::malformed, "a legacy packet of indeterminate length that is not data");
                        }
                        l.partial = false;
                        l.indeterminate = true;
                        l.left = SIZE_MAX;
                        return _begin(i);
                    }
                    const size_t k = size_t(1) << t;
                    if (l.hdr_n < 1 + k) {
                        return {};
                    }
                    l.tag = (b >> 2) & 0x0f;
                    l.partial = false;
                    l.left = 0;
                    for (size_t j = 0; j < k; ++j) {
                        l.left = l.left << 8 | l.hdr[1 + j];
                    }
                    return _begin(i);
                }
                bool partial = false;
                auto n = _length(l, 1, partial);
                if (!n) {
                    return {};
                }
                l.tag = b & 0x3f;
                l.partial = partial;
                l.left = *n;
                if (partial && l.tag != tag::literal && l.tag != tag::compressed) {
                    return _fail(errc::malformed, "a partial length on a packet that cannot have one");
                }
                return _begin(i);
            }

            expected<void, io::error> _part_done(size_t i) {
                Layer& l = _layers[i];
                bool partial = false;
                auto n = _length(l, 0, partial);
                if (!n) {
                    return {};
                }
                l.partial = partial;
                l.left = *n;
                l.hdr_n = 0;
                l.state = State::body;
                if (l.left == 0 && !l.partial) {
                    return _packet_end(i);
                }
                if (l.left == 0) {
                    l.state = State::part_length;
                }
                return {};
            }

            expected<void, io::error> _body(size_t i, const U8* p, size_t n) {
                Layer& l = _layers[i];
                if (l.tag == tag::literal) {
                    while (n && l.lit_field < l.lit_head) {
                        if (l.lit_field == 1) {
                            l.lit_head = 2 + size_t(*p) + 4;
                        }
                        ++l.lit_field;
                        ++p;
                        --n;
                    }
                    return _out.write(p, n);
                }
                if (l.tag != tag::compressed) {
                    return {};
                }
                if (l.comp == Comp::algorithm && n) {
                    // the algorithm (§5.6): the layer below begins
                    if (i + 1 >= max_depth) {
                        return _fail(errc::malformed, "packets nested more than 8 deep");
                    }
                    auto dec = inflater_of(*p);
                    if (!dec) {
                        return unexpected<io::error>(io_fail(dec.error(), op));
                    }
                    l.counted = *p != 0;
                    ++p;
                    --n;
                    l.dec = std::move(*dec);
                    l.comp = Comp::decoding;
                    l.dec_more = l.dec_final = l.dec_done = false;
                    _layers[i + 1] = Layer();
                }
                if (l.comp == Comp::decoding && !l.dec_done) {
                    l.din = p;
                    l.dend = p + n;
                }
                return {};   // closed: bytes after the data, passed over
            }

            expected<void, io::error> _packet_end(size_t i) {
                Layer& l = _layers[i];
                l.state = State::header;
                l.hdr_n = 0;
                if (l.tag == tag::literal && l.lit_field < l.lit_head) {
                    return _fail(errc::malformed, "a literal data packet cut short");
                }
                if (l.tag == tag::compressed) {
                    switch (l.comp) {
                        case Comp::algorithm:
                            return _fail(errc::malformed, "a compressed packet without its algorithm");
                        case Comp::decoding:
                            l.dec_final = true;   // what the decoder holds, then the layer below closes
                            break;
                        default:
                            l.comp = Comp::none;
                            break;
                    }
                }
                return {};
            }
        };
    }
}

namespace sgcl::inline v1::crypto::openpgp {
    using namespace detail;

    expected<void, io::error> encrypt_stream(const io::reader& in, const io::writer& out, const vector<certificate>& to, const encrypt_options& o) {
        static constexpr const char* op = "sgcl::crypto::openpgp::encrypt_stream";
        auto rec = recipients_of(to);
        if (!rec) {
            return unexpected<io::error>(io_fail(rec.error(), op));
        }
        secret_bytes session(32);
        random::fill(view_mut(ptr(session), 32));
        ArmorOut sink{out, o.armor};
        if (auto r = sink.begin(); !r) {
            return r;
        }
        for (const Component* c : *rec) {
            auto pk = pkesk_v6(*c, session);
            if (!pk) {
                return unexpected<io::error>(io_fail(pk.error(), op));
            }
            Bytes p;
            // rules-lint: ok no secret: p takes one PKESK, the session key encrypted to a recipient; the session key stays in
            // session (secret_bytes)
            packet(p, tag::pkesk, *pk);
            if (auto r = sink.write(p.data(), p.size()); !r) {
                return r;
            }
        }
        const U8 c = cipher::aes256, mode = mode_of(o);
        PartialOut<ArmorOut> outer(sink, tag::seipd);
        U8 fields[36];
        fields[0] = 2;
        fields[1] = c;
        fields[2] = mode;
        fields[3] = chunk_octet;
        random::fill(view_mut(fields + 4, 32));
        if (auto r = outer.write(fields, 36); !r) {
            return r;
        }
        ChunkSeal seal(outer, seipd2_keys(session, c, mode, chunk_octet, fields + 4), c, mode, size_t(1) << (chunk_octet + 6));
        PartialOut<ChunkSeal> lit(seal, tag::literal);
        Bytes head;
        literal_head(head, o.file_name);
        if (auto r = lit.write(head.data(), head.size()); !r) {
            return r;
        }
        secret_bytes block(part_size);
        for (;;) {
            auto r = in.read(view_mut(ptr(block), block.size()));
            if (!r) {
                return unexpected<io::error>(r.error());
            }
            if (*r == 0) {
                break;
            }
            if (auto w = lit.write(ptr(block), *r); !w) {
                return w;
            }
        }
        if (auto r = lit.finish(); !r) {
            return r;
        }
        if (auto r = seal.finish(); !r) {
            return r;
        }
        if (auto r = outer.finish(); !r) {
            return r;
        }
        return sink.end();
    }

    expected<void, io::error> decrypt_stream(const io::reader& in, const io::writer& out, const vector<secret_key>& keys) {
        static constexpr const char* op = "sgcl::crypto::openpgp::decrypt_stream";
        // the keys are used only while the session key packets are tried
        // (review 1001 O2, DESIGN 1035): a closed one answers at once, and
        // no use is held while the program's reader is waited on, before
        // the trial (the packets read) or after it (the data)
        {
            OpenPgpAccess::Uses uses;
            if (!OpenPgpAccess::use_all(uses, keys)) {
                return unexpected<io::error>(io::error(io::errc::closed, string(op), string("a key given is closed")));
            }
        }
        Source src(in);
        std::vector<Bytes> sessions;
        Head h;
        for (;;) {
            auto r = head_of(src, h);
            if (!r) {
                return unexpected<io::error>(r.error());
            }
            if (!*r) {
                return unexpected<io::error>(io_fail(errc::malformed, op, "no encrypted data"));
            }
            if (h.tag == tag::seipd) {
                break;
            }
            if (h.tag == tag::sed) {
                return unexpected<io::error>(io_fail(errc::unsupported, op, "SED, data without integrity (legacy encryption is outside the RFC 9580 profile)"));
            }
            const bool critical = h.tag != tag::pkesk && h.tag != tag::skesk && h.tag != tag::marker && h.tag != tag::padding;
            if (h.tag == 20) {
                return unexpected<io::error>(io_fail(errc::unsupported, op, "LibrePGP's OCB encrypted data (packet type 20; RFC 9580 reserves the type)"));
            }
            if (critical && h.tag < 40) {
                return unexpected<io::error>(io_fail(errc::malformed, op, "a packet of another type in an encrypted message"));
            }
            if (h.tag != tag::pkesk) {   // passed over (40 and up: not critical, §4.3)
                U8 skip[512];
                for (size_t left = h.len; left;) {
                    const size_t k = left < sizeof skip ? left : sizeof skip;
                    // rules-lint: ok no secret: src reads the encrypted message (ciphertext, its armor decoded); the plaintext goes to
                    // plain and buf (secret_bytes) and the session keys to found
                    if (auto e = src.read_exact(skip, k, "a packet cut short"); !e) {
                        return unexpected<io::error>(e.error());
                    }
                    left -= k;
                }
                continue;
            }
            if (h.len > max_session_packet || sessions.size() >= max_session_packets) {
                return unexpected<io::error>(io_fail(errc::malformed, op, "a session key packet above 64 KiB, or more than 4096 of them"));
            }
            Bytes body(h.len);
            if (auto e = src.read_exact(body.data(), h.len, "a packet cut short"); !e) {
                return unexpected<io::error>(e.error());
            }
            sessions.push_back(std::move(body));
        }
        Body body(src, h);
        InnerStream inner(out);
        U8 version;
        if (auto r = body.read_most(&version, 1); !r || *r != 1) {
            return r ? unexpected<io::error>(io_fail(errc::malformed, op, "an empty encrypted data packet")) : unexpected<io::error>(r.error());
        }
        U8 f[35];
        if (version == 2) {
            auto r = body.read_most(f, 35);
            if (!r) {
                return unexpected<io::error>(r.error());
            }
            if (*r != 35) {
                return unexpected<io::error>(io_fail(errc::malformed, op, "a SEIPD v2 packet cut short"));
            }
        }
        // the session keys of the PKESKs that go with the data's version
        // (§10.3.2.1): the one, or candidates (anonymous ones to RSA keys:
        // v2 takes the one that opens the first chunk, v1 the first)
        std::vector<Session> found;
        {
            OpenPgpAccess::Uses uses;
            if (!OpenPgpAccess::use_all(uses, keys)) {
                return unexpected<io::error>(io::error(io::errc::closed, string(op), string("a key given is closed")));
            }
            size_t rsa_tries = 0;
            const size_t v2_key_size = version == 2 ? key_size_of(f[0]) : 0;
            for (const auto& b : sessions) {
                Packet p;
                p.tag = tag::pkesk;
                p.body = b.data();
                p.size = b.size();
                if (aligned(p, version) && try_pkesk(p, keys, v2_key_size, found, rsa_tries) == Got::one) {
                    std::swap(found.front(), found.back());
                    break;
                }
            }
        }
        if (found.empty()) {
            return unexpected<io::error>(io_fail(errc::invalid_key, op, "the message is not encrypted to any of these keys"));
        }
        Session& s = found.front();
        if (version == 2) {
            const U8 c = f[0], mode = f[1], chunk = f[2];
            if (key_size_of(c) == 0 || nonce_size_of(mode) == 0 || chunk > 16) {
                return unexpected<io::error>(io_fail(errc::unsupported, op, "SEIPD v2 of a cipher, mode or chunk size not read here"));
            }
            auto k = s.key.size() == key_size_of(c) ? seipd2_keys(s.key, c, mode, chunk, f + 3) : Seipd2Keys{};
            const size_t cs = size_t(1) << (chunk + 6);
            // a chunk with its tag and the 16 bytes after it: what follows a
            // chunk tells whether it is the last one
            secret_bytes buf(cs + 16 + 16);
            secret_bytes plain(cs);
            size_t have = 0;
            uint64_t index = 0, total = 0;
            for (;;) {
                auto got = body.read_most(ptr(buf) + have, buf.size() - have);
                if (!got) {
                    return unexpected<io::error>(got.error());
                }
                have += *got;
                const bool end = have < buf.size();
                if (have < 16) {
                    return unexpected<io::error>(io_fail(errc::malformed, op, "a SEIPD v2 packet without its final tag"));
                }
                const size_t m = end ? have - 16 : cs + 16;   // the chunk with its tag
                U8 nonce[16];
                if (index == 0 && found.size() > 1) {
                    // candidates: the first whose key opens what comes first
                    // (the first chunk, or the final tag of an empty message)
                    bool opened = false;
                    for (size_t pick = 0; pick < found.size() && !opened; ++pick) {
                        if (found[pick].key.size() != key_size_of(c)) {
                            continue;
                        }
                        k = seipd2_keys(found[pick].key, c, mode, chunk, f + 3);
                        chunk_nonce(k, 0, nonce);
                        if (m > 16) {
                            opened = aead_open(c, mode, ptr(k.key), nonce, k.info, 5, ptr(buf), m, ptr(plain));
                        } else if (m == 0) {
                            U8 ad[13];
                            std::memcpy(ad, k.info, 5);
                            be64(ad + 5, 0);
                            U8 none[1];
                            opened = aead_open(c, mode, ptr(k.key), nonce, ad, 13, ptr(buf), 16, none);
                        }
                    }
                    if (!opened) {
                        return unexpected<io::error>(io_fail(errc::authentication, op, "a chunk of the message does not authenticate"));
                    }
                }
                if (k.key.size() == 0) {
                    return unexpected<io::error>(io_fail(errc::authentication, op, "a session key of another size than the cipher's"));
                }
                if (m > 0) {
                    if (m <= 16) {
                        return unexpected<io::error>(io_fail(errc::malformed, op, "a SEIPD v2 chunk without data"));
                    }
                    chunk_nonce(k, index, nonce);
                    if (!aead_open(c, mode, ptr(k.key), nonce, k.info, 5, ptr(buf), m, ptr(plain))) {
                        return unexpected<io::error>(io_fail(errc::authentication, op, "a chunk of the message does not authenticate"));
                    }
                    if (auto w = inner.feed(ptr(plain), m - 16); !w) {
                        return w;
                    }
                    total += m - 16;
                    ++index;
                }
                if (end) {
                    chunk_nonce(k, index, nonce);
                    U8 ad[13];
                    std::memcpy(ad, k.info, 5);
                    be64(ad + 5, total);
                    U8 none[1];
                    if (!aead_open(c, mode, ptr(k.key), nonce, ad, 13, ptr(buf) + m, 16, none)) {
                        return unexpected<io::error>(io_fail(errc::authentication, op, "the message's final tag does not authenticate (cut or changed)"));
                    }
                    if (auto e = src.armor_end(); !e) {
                        return e;
                    }
                    return inner.finish();
                }
                sgcl::detail::move_bytes(ptr(buf), ptr(buf) + m, have - m);
                have -= m;
            }
        }
        if (version == 1) {
            // SEIPD v1, read only: CFB with the MDC's SHA-1 over the
            // plaintext at its end
            if (s.cipher == 0 || key_size_of(s.cipher) != s.key.size()) {
                return unexpected<io::error>(io_fail(errc::malformed, op, "SEIPD v1 without a v3 session key"));
            }
            // the ciphertext held whole (one MDC at its end: nothing is
            // parsed or written before it is checked, RFC 9580 §13.7)
            secret_bytes ct;
            push(ct, 1);   // the version, read: seipd1_open takes the body whole
            for (;;) {
                const size_t at = ct.size();
                if (at > 1 + max_stream_v1 + 18 + 22) {
                    return unexpected<io::error>(io_fail(errc::unsupported, op, "SEIPD v1 above 64 MiB in a stream (its one check is at its end): decrypt reads it"));
                }
                grow(ct, at + part_size);
                auto got = body.read_most(ptr(ct) + at, part_size);
                if (!got) {
                    return unexpected<io::error>(got.error());
                }
                ct.resize(at + *got);
                if (*got < part_size) {
                    break;
                }
            }
            // the session keys in turn (candidates: anonymous RSA recipients)
            expected<secret_bytes, error> plain = unexpected<error>(error(errc::authentication));
            for (const auto& candidate : found) {
                if (candidate.cipher == 0 || key_size_of(candidate.cipher) != candidate.key.size()) {
                    continue;
                }
                auto p = seipd1_open(candidate.cipher, candidate.key, ptr(ct), ct.size());
                if (p || &candidate == &found.front()) {
                    plain = std::move(p);
                }
                if (plain) {
                    break;
                }
            }
            if (!plain) {
                return unexpected<io::error>(io_fail(plain.error(), op));
            }
            if (auto w = inner.feed(ptr(*plain), plain->size()); !w) {
                return w;
            }
            if (auto e = src.armor_end(); !e) {
                return e;
            }
            return inner.finish();
        }
        return unexpected<io::error>(io_fail(errc::unsupported, op, "an encrypted data packet of an unknown version"));
    }
}
