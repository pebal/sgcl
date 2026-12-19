//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// OpenPGP certificates and secret keys (sgcl/crypto/openpgp.h), written from
// RFC 9580: transferable keys (§10.1), their self-signatures (§5.2.1,
// §5.2.4), secret key packets and their protection (§5.5.3), generation of
// v6 keys.
#include <src/crypto/openpgp/pgp.h>

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/constant_time.h>
#include <sgcl/crypto/ed25519.h>
#include <sgcl/crypto/ed448.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/hkdf.h>
#include <sgcl/crypto/openpgp.h>
#include <sgcl/crypto/random.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/crypto/sha256.h>
#include <sgcl/crypto/x25519.h>
#include <sgcl/crypto/x448.h>
#include <sgcl/time/datetime.h>
#include <sgcl/time/zone.h>
#include <src/crypto/detail/key_gate.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::crypto::openpgp::detail {
    namespace {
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

        std::string hex_upper(span<const U8> b) {
            static const char digits[] = "0123456789ABCDEF";
            std::string s;
            s.reserve(2 * b.size());
            for (U8 c : b) {
                s += digits[c >> 4];
                s += digits[c & 15];
            }
            return s;
        }
    }

    uint32_t now_s() noexcept {
        const int64_t t = time::now().unix_seconds();
        return t < 0 ? 0 : t > int64_t(UINT32_MAX) ? UINT32_MAX : uint32_t(t);
    }

    void hash_uid(Hasher& h, std::string_view uid) {
        const size_t n = uid.size();
        U8 head[5] = {0xb4, U8(n >> 24), U8(n >> 16), U8(n >> 8), U8(n)};
        h.update(head, 5);
        h.update(reinterpret_cast<const U8*>(uid.data()), n);
    }

    namespace {
        // check's rules before any hashing
        bool checkable(const PublicKey& k, const Signature& s) noexcept {
            if (s.version != k.version || s.unknown_critical || s.malformed || !s.has_created || digest_size_of(s.hash) == 0) {
                return false;
            }
            return s.version != 6 || s.salt.size() == salt_size_of(s.hash);
        }
    }

    bool check_digest(const PublicKey& k, const Signature& s, const U8* digest) {
        return checkable(k, s) && verify_digest(k, s, digest, digest_size_of(s.hash));
    }

    bool check(const PublicKey& k, const Signature& s, const Feed& feed) {
        if (!checkable(k, s)) {
            return false;
        }
        Hasher h(s.hash);
        if (s.version == 6) {
            h.update(s.salt);
        }
        feed(h);
        hash_trailer(h, s);
        U8 d[64];
        h.finish(d);
        return verify_digest(k, s, d, digest_size_of(s.hash));
    }

    bool check(const PublicKey& k, const Signature& s, const Feed& feed, uint64_t cost, Budget& b) {
        if (!checkable(k, s) || !b.take_hashing(cost + s.salt.size() + s.hashed.size() + 6)) {
            return false;
        }
        return check(k, s, feed);
    }

    Bytes base_subpackets(const PublicKey& signer, uint32_t created) {
        Bytes out;
        const U8 t[4] = {U8(created >> 24), U8(created >> 16), U8(created >> 8), U8(created)};
        subpacket(out, sub::created, t, 4);
        Bytes fp;
        fp.push_back(signer.version);
        fp.insert(fp.end(), signer.fingerprint.begin(), signer.fingerprint.end());
        subpacket(out, sub::issuer_fp, fp.data(), fp.size());
        return out;
    }

    Bytes sign_v6(const PublicKey& signer, const secret_bytes& secret, U8 type, const Bytes& hashed_subs, const Bytes& unhashed_subs, const Feed& feed,
                  const Bytes* fixed_salt) {
        const U8 h = hash::sha512;
        Bytes body;
        Writer w{body};
        w.put(6);
        w.put(type);
        w.put(signer.algorithm);
        w.put(h);
        w.put32(uint32_t(hashed_subs.size()));
        w.put(hashed_subs);
        const size_t hashed_end = body.size();
        Bytes salt(salt_size_of(h));
        if (fixed_salt && fixed_salt->size() == salt.size()) {
            salt = *fixed_salt;
        } else {
            random::fill(view_mut(salt.data(), salt.size()));
        }
        Hasher hh(h);
        hh.update(salt);
        feed(hh);
        hh.update(body.data(), hashed_end);
        const U8 t[6] = {6, 0xff, U8(hashed_end >> 24), U8(hashed_end >> 16), U8(hashed_end >> 8), U8(hashed_end)};
        hh.update(t, 6);
        U8 d[64];
        hh.finish(d);
        w.put32(uint32_t(unhashed_subs.size()));
        w.put(unhashed_subs);
        w.put(d[0]);
        w.put(d[1]);
        w.put(U8(salt.size()));
        w.put(salt);
        if (signer.algorithm == algo::ed25519) {
            auto k = ed25519::private_key::from_seed(view(ptr(secret), 32));
            auto s = k->sign(view(d, 64));
            w.put(reinterpret_cast<const U8*>(s.data()), s.size());
        } else if (signer.algorithm == algo::ed448) {
            auto k = ed448::private_key::from_seed(view(ptr(secret), 57));
            auto s = k->sign(view(d, 64));
            w.put(reinterpret_cast<const U8*>(s.data()), s.size());
        } else {
            throw std::invalid_argument("sgcl::crypto::openpgp: a key that signs nothing here (only v6 Ed25519 and Ed448 sign)");
        }
        return body;
    }

    // --- secret key packets (§5.5.3) --------------------------------------------------

    namespace {
        // The length of a v4 S2K specifier (it has no length field)
        size_t s2k_length(const U8* p, size_t n) noexcept {
            if (n == 0) {
                return 0;
            }
            switch (p[0]) {
                case 0: return 2;
                case 1: return 10;
                case 3: return 11;
                case 4: return 20;
                default: return 0;
            }
        }

        // The secret part of a key packet: the bytes after the public part.
        // The material checked against the algorithm and kept in a
        // secret_bytes (up to 64 bytes inline in the key's state, longer in
        // plain memory of its own)
        expected<void, error> read_secret(const PublicKey& k, U8 packet_tag, const U8* body, size_t size, SecretPart& out,
                                          span<const byte> passphrase, const limits& l, Budget& b) {
            Reader r(body + k.material_end, size - k.material_end);
            const U8 usage = r.get();
            if (!r.ok) {
                return unexpected<error>(malformed("a secret key packet without its secret part"));
            }
            secret_bytes plain;
            if (usage == 0) {
                const size_t n = r.left();
                plain = secret_bytes(n);
                if (n) {
                    sgcl::detail::copy_bytes(ptr(plain), r.take(n), n);
                }
                if (k.version == 4) {   // a two-byte checksum of the material (§5.5.3)
                    if (n < 2) {
                        return unexpected<error>(malformed("a v4 secret key without its checksum"));
                    }
                    uint32_t sum = 0;
                    for (size_t i = 0; i < n - 2; ++i) {
                        sum += ptr(plain)[i];
                    }
                    if ((sum & 0xffff) != (uint32_t(ptr(plain)[n - 2]) << 8 | ptr(plain)[n - 1])) {
                        return unexpected<error>(malformed("a v4 secret key whose checksum does not match"));
                    }
                    plain.resize(n - 2);
                }
            } else if (usage == 253 || usage == 254) {
                size_t count = 0, fields_at = 0;
                if (k.version == 6) {
                    count = r.get();
                    fields_at = r.at;
                    if (!r.ok || count > r.left()) {
                        return unexpected<error>(malformed("a secret key's S2K fields longer than its packet"));
                    }
                }
                const U8 c = r.get();
                const U8 mode = usage == 253 ? r.get() : 0;
                size_t slen;
                if (k.version == 6) {
                    slen = r.get();
                } else {
                    slen = s2k_length(r.p + r.at, r.left());
                }
                const U8* spec = r.take(slen);
                if (!r.ok || !spec || slen == 0) {
                    return unexpected<error>(malformed("a secret key's S2K cut short"));
                }
                if (spec[0] == 101) {   // GNU's stubs: no secret here
                    out.present = false;
                    return {};
                }
                // Argon2 only with AEAD (§3.7.2.1: malformed otherwise)
                if (spec[0] == 4 && usage != 253) {
                    return unexpected<error>(malformed("a secret key of Argon2 S2K not protected by AEAD (§3.7.2.1)"));
                }
                if (key_size_of(c) == 0) {
                    return unexpected<error>(unsupported("a secret key protected by a cipher other than AES"));
                }
                const size_t ivn = usage == 253 ? nonce_size_of(mode) : 16;
                const U8* iv = r.take(ivn);
                if (!iv || (usage == 253 && ivn == 0)) {
                    return unexpected<error>(malformed("a secret key's IV cut short, or an unknown AEAD mode"));
                }
                // v6: the count is the fields' (§5.5.3)
                if (k.version == 6 && r.at - fields_at != count) {
                    return unexpected<error>(malformed("a v6 secret key's S2K fields of another length than their count"));
                }
                const size_t n = r.left();
                const U8* enc = r.take(n);
                auto key = s2k_key(spec, slen, passphrase, key_size_of(c), l, b, k.version == 6);
                if (!key) {
                    return unexpected<error>(key.error());
                }
                if (usage == 253) {
                    if (n < 16) {
                        return unexpected<error>(malformed("a secret key's ciphertext shorter than its tag"));
                    }
                    // the key: HKDF-SHA256 of the S2K's, info the packet's type,
                    // version, cipher and mode; the additional data the
                    // packet's type and its public part (§5.5.3)
                    const U8 info[4] = {U8(0xc0 | packet_tag), k.version, c, mode};
                    secret_bytes kek(key_size_of(c));
                    hkdf<sha256>::derive_to(view_mut(ptr(kek), kek.size()), slice<const byte>(), view(ptr(*key), key->size()), view(info, 4));
                    Bytes ad;
                    ad.push_back(U8(0xc0 | packet_tag));
                    ad.insert(ad.end(), k.body.begin(), k.body.end());
                    plain = secret_bytes(n - 16);
                    if (!aead_open(c, mode, ptr(kek), iv, ad.data(), ad.size(), enc, n, ptr(plain))) {
                        return unexpected<error>(error(errc::authentication, string("OpenPGP: the secret key does not open with this passphrase")));
                    }
                } else {
                    // CFB with a SHA-1 of the material after it (§5.5.3)
                    if (n < 20) {
                        return unexpected<error>(malformed("a secret key's ciphertext shorter than its check"));
                    }
                    secret_bytes dec(n);
                    cfb_decrypt(c, ptr(*key), iv, enc, n, ptr(dec));
                    Hasher h(hash::sha1);
                    h.update(ptr(dec), n - 20);
                    U8 d[20];
                    h.finish(d);
                    if (!constant_time::equal(view(d, 20), view(ptr(dec) + n - 20, 20))) {
                        return unexpected<error>(error(errc::authentication, string("OpenPGP: the secret key does not open with this passphrase")));
                    }
                    dec.resize(n - 20);
                    plain = std::move(dec);
                }
            } else {
                return unexpected<error>(unsupported("a secret key protected in a way RFC 9580 retired (S2K usage " + std::to_string(usage) + ")"));
            }
            // the material
            const size_t native = native_secret_size(k.algorithm);
            if (native) {
                if (plain.size() != native) {
                    return unexpected<error>(malformed("a secret key's material of another length than its algorithm's"));
                }
                out.material = std::move(plain);
            } else if (k.algorithm == algo::ecdh || k.algorithm == algo::ecdsa || k.algorithm == algo::eddsa_legacy) {
                Reader m(ptr(plain), plain.size());
                const U8* p;
                size_t pn;
                if (!m.mpi(p, pn, k.version == 6) || !m.empty()) {
                    return unexpected<error>(malformed("an EC secret key that is not one MPI"));
                }
                out.material = secret_bytes(pn);
                if (pn) {
                    sgcl::detail::copy_bytes(ptr(out.material), p, pn);
                }
            } else if (k.algorithm == algo::rsa || k.algorithm == algo::rsa_e) {
                // d, p, q, u (§5.5.5.1), the key checked whole
                Reader m(ptr(plain), plain.size());
                const U8 *d, *p, *q, *u;
                size_t dn, pn, qn, un;
                const bool strict = k.version == 6;
                if (!m.mpi(d, dn, strict) || !m.mpi(p, pn, strict) || !m.mpi(q, qn, strict) || !m.mpi(u, un, strict) || !m.empty()) {
                    return unexpected<error>(malformed("an RSA secret key that is not four MPIs"));
                }
                out.rsa = rsa_key_of(k, d, dn, p, pn, q, qn, u, un, out.rejection);
                if (!out.rsa) {
                    return unexpected<error>(error(errc::invalid_key, string("OpenPGP: an RSA secret key whose numbers do not agree with its public key")));
                }
                out.present = true;
                return {};
            } else {
                // RSA sign-only: kept for nothing (signing is v6 Ed25519/Ed448 here)
                out.present = false;
                return {};
            }
            // the secret matches the public key, for the native ones
            if (k.algorithm == algo::ed25519) {
                auto sk = ed25519::private_key::from_seed(view(ptr(out.material), 32));
                if (!sk || std::memcmp(sk->public_key().bytes().data(), k.native().data(), 32) != 0) {
                    return unexpected<error>(error(errc::invalid_key, string("OpenPGP: the secret key is not the public key's")));
                }
            } else if (k.algorithm == algo::ed448) {
                auto sk = ed448::private_key::from_seed(view(ptr(out.material), 57));
                if (!sk || std::memcmp(sk->public_key().bytes().data(), k.native().data(), 57) != 0) {
                    return unexpected<error>(error(errc::invalid_key, string("OpenPGP: the secret key is not the public key's")));
                }
            } else if (k.algorithm == algo::x25519) {
                auto sk = x25519::private_key::from_bytes(view(ptr(out.material), 32));
                if (!sk || std::memcmp(sk->public_key().bytes().data(), k.native().data(), 32) != 0) {
                    return unexpected<error>(error(errc::invalid_key, string("OpenPGP: the secret key is not the public key's")));
                }
            } else if (k.algorithm == algo::x448) {
                auto sk = x448::private_key::from_bytes(view(ptr(out.material), 56));
                if (!sk || std::memcmp(sk->public_key().bytes().data(), k.native().data(), 56) != 0) {
                    return unexpected<error>(error(errc::invalid_key, string("OpenPGP: the secret key is not the public key's")));
                }
            }
            out.present = true;
            return {};
        }

        // The protection of one to_armor call: one Argon2 specifier (one
        // salt) and the key it derived, shared by every key packet the call
        // writes, so a key costs one derivation however many subkeys it
        // has, and a reader pays for it once (its call's cache is keyed by
        // the specifier; DESIGN 1000: a specifier a packet put the default
        // limits' 1 GiB a call at five key packets). Each packet keeps its
        // own nonce, and the HKDF info its packet's type (§5.5.3)
        struct Protection {
            Bytes spec;
            secret_bytes key;   // the S2K's 32 bytes
        };

        Protection protection_of(span<const byte> passphrase) {
            Protection p;
            p.spec = s2k_argon2_spec();
            Budget b(0, limits{});
            auto key = s2k_key(p.spec.data(), p.spec.size(), passphrase, 32, limits{}, b);
            if (!key) {
                throw std::logic_error("sgcl::crypto::openpgp::secret_key::to_armor: the module's own Argon2 specifier refused by its limits");
            }
            p.key = std::move(*key);
            return p;
        }

        // The secret part written: unprotected (usage 0, v6: no checksum),
        // or Argon2 and AES-256-OCB (usage 253) under the call's protection
        void write_secret(secret_bytes& body, const PublicKey& k, U8 packet_tag, const SecretPart& s, const Protection* p) {
            if (!p) {
                push(body, 0);
                append(body, ptr(s.material), s.material.size());
                return;
            }
            const Bytes& spec = p->spec;
            const U8 c = cipher::aes256, mode = aead::ocb;
            U8 nonce[15];
            random::fill(view_mut(nonce, 15));
            const U8 fields[5] = {253, U8(3 + spec.size() + 15), c, mode, U8(spec.size())};
            append(body, fields, 5);
            append(body, spec.data(), spec.size());
            append(body, nonce, 15);
            const U8 info[4] = {U8(0xc0 | packet_tag), k.version, c, mode};
            secret_bytes kek(32);
            hkdf<sha256>::derive_to(view_mut(ptr(kek), 32), slice<const byte>(), view(ptr(p->key), p->key.size()), view(info, 4));
            Bytes ad;
            ad.push_back(U8(0xc0 | packet_tag));
            ad.insert(ad.end(), k.body.begin(), k.body.end());
            const size_t at = body.size();
            body.resize(at + s.material.size() + 16);
            aead_seal(c, mode, ptr(kek), nonce, ad.data(), ad.size(), ptr(s.material), s.material.size(), ptr(body) + at);
        }
    }

    // --- certificates (§10.1) --------------------------------------------------------

    namespace {
        struct Pending {
            const Packet* p;
            Signature s;
            bool parsed;
        };

        // The signatures after a component's packet, parsed (one that does
        // not parse is named in problems and dropped)
        size_t collect(const std::vector<Packet>& ps, size_t i, std::vector<Pending>& out, vector<string>& problems) {
            while (i < ps.size()) {
                const U8 t = ps[i].tag;
                if (t == tag::signature) {
                    auto s = signature_of(ps[i].body, ps[i].size);
                    if (s) {
                        out.push_back(Pending{&ps[i], std::move(*s), true});
                    } else {
                        problems.push_back("a signature that does not read: " + std::string(s.error().message().as_string_view()));
                    }
                } else if (t != tag::trust && t != tag::marker && t != tag::padding && t < 40) {
                    break;   // packets of 40 and up are not critical (§4.3): passed over
                }
                ++i;
            }
            return i;
        }

        // A packet as a certificate keeps it: its header (§4.2: one, two or
        // five octets of length) and body, one managed block of its size
        KeptBytes packet_bytes(U8 t, const U8* body, size_t n) {
            U8 head[6];
            const size_t h = header_to(head, t, n);
            KeptBytes out;
            out.reserve(h + n);
            out.insert(out.end(), head, head + h);
            out.insert(out.end(), body, body + n);
            return out;
        }

        bool newer(const Signature* a, const Signature& b) noexcept {
            return !a || b.created >= a->created;
        }

        // Whether a signature made at t is current (not expired) now
        bool sig_alive(const Signature& s, uint32_t now) noexcept {
            return s.created <= now + 60 && (s.expires == 0 || uint64_t(s.created) + s.expires > now);
        }
    }

    bool alive(const CertData& d, const Component& c, uint32_t t) noexcept {
        auto live = [&](const Component& x) {
            return x.revoked.spares(t) && x.key.created <= t && (x.expires == 0 || uint64_t(x.key.created) + x.expires > t);
        };
        return !d.unusable && d.revoked.spares(t) && live(d.primary) && live(c);
    }

    namespace {
        // Whether a signature names a key other than k as its issuer: not
        // a self-signature, so passed over before any hashing
        bool other_issuer(const PublicKey& k, const Signature& s) noexcept {
            return (!s.issuer_fp.empty() && !same_bytes(s.issuer_fp, k.fingerprint)) || (s.has_issuer_id && s.issuer_id != k.key_id());
        }
    }

    expected<CertData, error> read_cert(const std::vector<Packet>& ps, size_t& i, KeyData* out, Budget& b, span<const byte> passphrase,
                                        const limits& l) {
        if (i >= ps.size() || (ps[i].tag != tag::public_key && ps[i].tag != tag::secret_key)) {
            return unexpected<error>(malformed("a certificate that does not start with a primary key"));
        }
        CertData d;
        const uint32_t now = now_s();
        {
            auto k = public_key_of(ps[i].body, ps[i].size);
            if (!k) {
                return unexpected<error>(k.error());
            }
            d.primary.key = std::move(*k);
            // the primary key one that signs (§10.1.5: it makes the self-signatures)
            if (!d.primary.key.can_sign()) {
                return unexpected<error>(malformed("a certificate whose primary key cannot sign (§10.1.5)"));
            }
            if (out) {
                if (ps[i].tag != tag::secret_key) {
                    return unexpected<error>(malformed("a secret key whose primary key packet is public"));
                }
                auto r = read_secret(d.primary.key, tag::secret_key, ps[i].body, ps[i].size, out->primary, passphrase, l, b);
                if (!r) {
                    return unexpected<error>(r.error());
                }
            }
        }
        const PublicKey& pk = d.primary.key;
        auto feed_key = [&](Hasher& h) {
            hash_key(h, pk);
        };
        ++i;
        // direct key signatures
        std::vector<Pending> sigs;
        i = collect(ps, i, sigs, d.problems);
        const Signature* direct = nullptr;
        for (auto& p : sigs) {
            if (p.s.type == sigtype::direct_key || p.s.type == sigtype::key_revocation) {
                if (other_issuer(pk, p.s) || !check(pk, p.s, feed_key, pk.body.size() + 5, b)) {
                    continue;   // third parties' or broken: not the key's
                }
                d.direct.push_back(packet_bytes(tag::signature, p.p->body, p.p->size));
                if (p.s.type == sigtype::key_revocation) {
                    d.revoked.add(p.s);
                } else if (sig_alive(p.s, now) && newer(direct, p.s)) {
                    direct = &p.s;
                }
            }
        }
        Signature direct_copy;
        if (direct) {
            direct_copy = *direct;
            direct = &direct_copy;
        }
        // user IDs and user attributes
        const Signature* primary_uid_sig = nullptr;
        Signature uid_copy;
        std::vector<Pending> uid_sigs;
        while (i < ps.size() && (ps[i].tag == tag::user_id || ps[i].tag == tag::user_attribute)) {
            const Packet& up = ps[i];
            uid_sigs.clear();
            i = collect(ps, i + 1, uid_sigs, d.problems);
            if (up.tag == tag::user_attribute) {
                continue;   // photos: not kept
            }
            UserId u;
            u.id = string(std::string_view(reinterpret_cast<const char*>(up.body), up.size));
            auto feed = [&](Hasher& h) {
                hash_key(h, pk);
                hash_uid(h, u.id);
            };
            const Signature* best = nullptr;
            bool revoked = false;
            std::vector<Signature> kept;
            kept.reserve(uid_sigs.size());
            for (auto& p : uid_sigs) {
                const bool cert = p.s.type >= sigtype::generic_cert && p.s.type <= sigtype::positive_cert;
                if (!cert && p.s.type != sigtype::cert_revocation) {
                    continue;
                }
                if (other_issuer(pk, p.s) || !check(pk, p.s, feed, pk.body.size() + 5 + u.id.size() + 5, b)) {
                    continue;   // a third party's certification, or broken
                }
                u.sigs.push_back(packet_bytes(tag::signature, p.p->body, p.p->size));
                if (p.s.type == sigtype::cert_revocation) {
                    revoked = true;
                } else if (sig_alive(p.s, now)) {
                    kept.push_back(p.s);
                    if (newer(best, kept.back())) {
                        best = &kept.back();
                    }
                }
            }
            if (revoked) {
                d.problems.push_back("user ID \"" + std::string(u.id.as_string_view()) + "\" is revoked");
                continue;
            }
            if (!best) {
                d.problems.push_back("user ID \"" + std::string(u.id.as_string_view()) + "\" has no valid self-signature: dropped");
                continue;
            }
            u.primary = best->primary_uid;
            u.created = best->created;
            if (!primary_uid_sig || (best->primary_uid && !primary_uid_sig->primary_uid) ||
                (best->primary_uid == primary_uid_sig->primary_uid && best->created > primary_uid_sig->created)) {
                uid_copy = *best;
                primary_uid_sig = &uid_copy;
            }
            d.uids.push_back(std::move(u));
        }
        // the primary key's properties: v6 from its direct key signature,
        // which must be there (§5.2.3.10: else the key is not used), v4
        // from its primary user ID's (or a direct one)
        const Signature* props = pk.version == 6 ? direct : (primary_uid_sig ? primary_uid_sig : direct);
        if (pk.version == 6 && !direct) {
            // (a revocation certificate, §10.1.2, has none: the key is revoked)
            d.unusable = true;
            if (!d.revoked.revoked) {
                d.problems.push_back("the v6 primary key has no valid direct key signature (§5.2.3.10): not used");
            }
        } else if (!props) {
            d.problems.push_back("the primary key has no valid self-signature");
        }
        if (props) {
            d.primary.flags = props->has_key_flags ? props->key_flags : U8(flag::certify | flag::sign);
            d.primary.expires = props->key_expires;
        }
        // subkeys
        while (i < ps.size() && (ps[i].tag == tag::public_subkey || ps[i].tag == tag::secret_subkey)) {
            const Packet& kp = ps[i];
            std::vector<Pending> ks;
            i = collect(ps, i + 1, ks, d.problems);
            auto sk = public_key_of(kp.body, kp.size);
            if (!sk) {
                d.problems.push_back("a subkey that does not read: " + std::string(sk.error().message().as_string_view()));
                continue;
            }
            Component c;
            c.key = std::move(*sk);
            // a subkey of the primary key's version (§10.1.1, §10.1.3)
            if (c.key.version != pk.version) {
                d.problems.push_back("a v" + std::to_string(c.key.version) + " subkey " + hex_upper(c.key.fingerprint) + " of a v" +
                                     std::to_string(pk.version) + " primary key: dropped");
                continue;
            }
            auto feed = [&](Hasher& h) {
                hash_key(h, pk);
                hash_key(h, c.key);
            };
            const Signature* best = nullptr;
            std::vector<Signature> kept;
            kept.reserve(ks.size());
            for (auto& p : ks) {
                if (p.s.type != sigtype::subkey_binding && p.s.type != sigtype::subkey_revocation) {
                    continue;
                }
                if (other_issuer(pk, p.s) || !check(pk, p.s, feed, pk.body.size() + c.key.body.size() + 10, b)) {
                    continue;
                }
                if (p.s.type == sigtype::subkey_revocation) {
                    c.revoked.add(p.s);
                    c.sigs.push_back(packet_bytes(tag::signature, p.p->body, p.p->size));
                    continue;
                }
                // a signing subkey's binding holds its own back-signature (§5.2.1)
                if (p.s.has_key_flags && (p.s.key_flags & flag::sign)) {
                    auto back = signature_of(p.s.embedded.data(), p.s.embedded.size());
                    if (p.s.embedded.empty() || !back || back->type != sigtype::primary_binding ||
                        !check(c.key, *back, feed, pk.body.size() + c.key.body.size() + 10, b)) {
                        d.problems.push_back("a signing subkey " + hex_upper(c.key.fingerprint) + " without a valid back-signature");
                        continue;
                    }
                }
                c.sigs.push_back(packet_bytes(tag::signature, p.p->body, p.p->size));
                if (sig_alive(p.s, now)) {
                    kept.push_back(p.s);
                    if (newer(best, kept.back())) {
                        best = &kept.back();
                    }
                }
            }
            if (!best) {
                d.problems.push_back("subkey " + hex_upper(c.key.fingerprint) + " has no valid binding signature: dropped");
                continue;
            }
            c.flags = best->has_key_flags ? best->key_flags : 0;
            c.expires = best->key_expires;
            if (out) {
                SecretPart sp;
                if (kp.tag == tag::secret_subkey) {
                    auto r = read_secret(c.key, tag::secret_subkey, kp.body, kp.size, sp, passphrase, l, b);
                    if (!r) {
                        return unexpected<error>(r.error());
                    }
                }
                out->subkeys.push_back(std::move(sp));
            }
            d.subkeys.push_back(std::move(c));
        }
        if (b.hashing_spent) {
            d.problems.push_back("signatures not checked: the call's work limit (16 times the input's bytes hashed and 1 MiB)");
        }
        return d;
    }

    Bytes cert_bytes(const CertData& d) {
        // the key and user ID packets' headers made here (a certificate
        // keeps their bodies alone), the whole sized once
        auto packet_size = [](size_t n) {
            return header_size(n) + n;
        };
        auto sigs_size = [](const vector<KeptBytes>& sigs) {
            size_t n = 0;
            for (const auto& s : sigs) {
                n += s.size();
            }
            return n;
        };
        size_t total = packet_size(d.primary.key.body.size()) + sigs_size(d.direct);
        for (const auto& u : d.uids) {
            total += packet_size(u.id.size()) + sigs_size(u.sigs);
        }
        for (const auto& c : d.subkeys) {
            total += packet_size(c.key.body.size()) + sigs_size(c.sigs);
        }
        Bytes out;
        out.reserve(total);
        auto put = [&](U8 t, const U8* body, size_t n) {
            header(out, t, n);
            out.insert(out.end(), body, body + n);
        };
        auto put_sigs = [&](const vector<KeptBytes>& sigs) {
            for (const auto& s : sigs) {
                out.insert(out.end(), s.begin(), s.end());
            }
        };
        put(tag::public_key, d.primary.key.body.data(), d.primary.key.body.size());
        put_sigs(d.direct);
        for (const auto& u : d.uids) {
            put(tag::user_id, reinterpret_cast<const U8*>(u.id.data()), u.id.size());
            put_sigs(u.sigs);
        }
        for (const auto& c : d.subkeys) {
            put(tag::public_subkey, c.key.body.data(), c.key.body.size());
            put_sigs(c.sigs);
        }
        return out;
    }
}

// --- the handles ------------------------------------------------------------------

namespace sgcl::inline v1::crypto::openpgp {
    using namespace detail;

    namespace {
        constexpr size_t max_keyring = 10000;
        constexpr size_t max_keyring_size = size_t(64) << 20;

        string fp_text(span<const U8> b) {
            static const char digits[] = "0123456789ABCDEF";
            std::string s;
            for (U8 c : b) {
                s += digits[c >> 4];
                s += digits[c & 15];
            }
            return string(s);
        }
    }

    certificate detail::OpenPgpAccess::make(CertData d) {
        auto s = make_tracked<certificate::State>();
        s->d = std::move(d);
        return certificate(std::move(s));
    }

    secret_key detail::OpenPgpAccess::make_secret(KeyData k) {
        auto s = make_tracked<secret_key::State>();
        static_cast<KeyData&>(*s) = std::move(k);
        return secret_key(std::move(s));
    }

    certificate::certificate(tracked_ptr<State> s) noexcept
    : _s(std::move(s)) {
    }

    secret_key::secret_key(tracked_ptr<State> s) noexcept
    : _s(std::move(s)) {
    }

    void secret_key::State::wipe() const noexcept {
        // the state is made non-const (make_tracked); the gate makes this the
        // one access to its secrets at the time
        auto& self = const_cast<State&>(*this);
        {
            SecretPart gone = std::move(self.primary);
        }
        self.primary.present = false;
        std::vector<SecretPart>().swap(self.subkeys);
    }

    void secret_key::close() noexcept {
        crypto::detail::close_keys(*sgcl::detail::nonnull(_s));
    }

    namespace {
        [[noreturn]] SGCL_NOINLINE void closed_key(const char* who) {
            throw std::logic_error(std::string("sgcl::crypto::openpgp::secret_key::") + who + ": the key is closed");
        }
    }

    expected<certificate, error> certificate::parse(span<const byte> data) {
        auto all = parse_all(data);
        if (!all) {
            return unexpected<error>(all.error());
        }
        if (all->size() != 1) {
            return unexpected<error>(error(errc::malformed, string(all->empty() ? "OpenPGP: no certificate" : "OpenPGP: more than one certificate (parse_all)")));
        }
        return (*all)[0];
    }

    expected<vector<certificate>, error> certificate::parse_all(span<const byte> data) {
        if (data.size() > max_keyring_size) {
            return unexpected<error>(error(errc::malformed, string("OpenPGP: a keyring above 64 MiB")));
        }
        auto raw = dearmor(reinterpret_cast<const U8*>(data.data()), data.size());
        if (!raw) {
            return unexpected<error>(raw.error());
        }
        auto ps = packets_of(ptr(*raw), raw->size());
        if (!ps) {
            return unexpected<error>(ps.error());
        }
        vector<certificate> out;
        size_t i = 0;
        Budget b(hashing_budget(data.size()), limits{});
        while (i < ps->size()) {
            if (out.size() >= max_keyring) {
                return unexpected<error>(error(errc::malformed, string("OpenPGP: more than 10 000 certificates")));
            }
            b.hashing_spent = false;
            auto d = read_cert(*ps, i, nullptr, b, {}, limits{});
            if (!d) {
                return unexpected<error>(d.error());
            }
            out.push_back(OpenPgpAccess::make(std::move(*d)));
        }
        return out;
    }

    int certificate::version() const noexcept {
        return _s->d.primary.key.version;
    }

    string certificate::fingerprint() const {
        return fp_text(_s->d.primary.key.fingerprint);
    }

    vector<string> certificate::user_ids() const {
        vector<string> out;
        // the primary user ID first
        for (int pass = 0; pass < 2; ++pass) {
            for (const auto& u : _s->d.uids) {
                if (u.primary == (pass == 0)) {
                    out.push_back(string(u.id));
                }
            }
        }
        return out;
    }

    time::datetime certificate::created() const {
        return time::datetime::from_unix(_s->d.primary.key.created, time::zone::utc());
    }

    optional<time::datetime> certificate::expires() const {
        const auto& p = _s->d.primary;
        if (p.expires == 0) {
            return nullopt;
        }
        return time::datetime::from_unix(int64_t(p.key.created) + p.expires, time::zone::utc());
    }

    bool certificate::revoked() const noexcept {
        return _s->d.revoked.revoked;
    }

    namespace {
        uint32_t seconds(const time::datetime& t) noexcept {
            const int64_t s = t.unix_seconds();
            return s < 0 ? 0 : s > int64_t(UINT32_MAX) ? UINT32_MAX : uint32_t(s);
        }
    }

    bool certificate::usable_for_encryption(const time::datetime& at) const {
        const auto& d = _s->d;
        const uint32_t t = seconds(at);
        if (d.primary.key.version != 6 || d.revoked.revoked || !alive(d, d.primary, t)) {
            return false;
        }
        for (const auto& c : d.subkeys) {
            if ((c.flags & (flag::encrypt_comms | flag::encrypt_storage)) && (c.key.algorithm == algo::x25519 || c.key.algorithm == algo::x448) &&
                !c.revoked.revoked && alive(d, c, t)) {
                return true;
            }
        }
        return false;
    }

    bool certificate::usable_for_signing(const time::datetime& at) const {
        const auto& d = _s->d;
        const uint32_t t = seconds(at);
        if (!alive(d, d.primary, t)) {
            return false;
        }
        if ((d.primary.flags & flag::sign) && d.primary.key.can_sign()) {
            return true;
        }
        for (const auto& c : d.subkeys) {
            if ((c.flags & flag::sign) && c.key.can_sign() && alive(d, c, t)) {
                return true;
            }
        }
        return false;
    }

    vector<string> certificate::problems() const {
        vector<string> out;
        for (const auto& p : _s->d.problems) {
            out.push_back(string(p));
        }
        return out;
    }

    vector<byte> certificate::to_bytes() const {
        const Bytes b = cert_bytes(_s->d);
        return vector<byte>(reinterpret_cast<const byte*>(b.data()), reinterpret_cast<const byte*>(b.data()) + b.size());
    }

    string certificate::to_armor() const {
        const Bytes b = cert_bytes(_s->d);
        return string(armor("PUBLIC KEY BLOCK", b.data(), b.size()));
    }

    // --- secret keys ------------------------------------------------------------------

    namespace {
        // A v6 public key body of a native key
        PublicKey v6_key(U8 algorithm, const U8* pub, uint32_t created) {
            Bytes body;
            Writer w{body};
            w.put(6);
            w.put32(created);
            w.put(algorithm);
            const size_t n = native_public_size(algorithm);
            w.put32(uint32_t(n));
            w.put(pub, n);
            return *public_key_of(body.data(), body.size());
        }

        void put_u32_sub(Bytes& out, U8 type, uint32_t v) {
            const U8 t[4] = {U8(v >> 24), U8(v >> 16), U8(v >> 8), U8(v)};
            subpacket(out, type, t, 4);
        }
    }

    secret_key secret_key::generate(const key_options& o) {
        const bool c448 = o.algorithms == key_options::suite::curve448;
        KeyData key;
        KeyData* s = &key;
        CertData& d = s->d;
        const uint32_t created = now_s();
        uint32_t expiry = 0;
        if (o.expires_in) {
            const int64_t secs = o.expires_in->milliseconds() / 1000;
            if (secs <= 0) {
                throw std::invalid_argument("sgcl::crypto::openpgp::secret_key::generate: an expiry that is not in the future");
            }
            expiry = secs > int64_t(UINT32_MAX) ? UINT32_MAX : uint32_t(secs);
        }
        // a user ID packet cannot be partial (§4.2.1.4) and its hash takes
        // a four-octet length (§5.2.4): past 2^32 - 1 bytes both would be
        // cut (DESIGN 1035)
        for (const auto& u : o.user_ids) {
            if (u.size() > max_definite) {
                throw std::invalid_argument("sgcl::crypto::openpgp::secret_key::generate: a user ID longer than 2^32 - 1 bytes (no OpenPGP length says it)");
            }
        }
        // the primary key: Ed25519 or Ed448
        {
            const U8 a = c448 ? algo::ed448 : algo::ed25519;
            const size_t n = native_secret_size(a);
            s->primary.material = secret_bytes(n);
            random::fill(view_mut(ptr(s->primary.material), n));
            s->primary.present = true;
            Bytes pub;
            if (c448) {
                const auto p = ed448::private_key::from_seed(view(ptr(s->primary.material), n))->public_key();
                pub.assign(reinterpret_cast<const U8*>(p.bytes().data()), reinterpret_cast<const U8*>(p.bytes().data()) + 57);
            } else {
                const auto p = ed25519::private_key::from_seed(view(ptr(s->primary.material), n))->public_key();
                // rules-lint: ok no secret: pub takes the public key's bytes (ed25519/ed448 public_key().bytes()); the seed stays in
                // s->primary.material (secret_bytes)
                pub.assign(reinterpret_cast<const U8*>(p.bytes().data()), reinterpret_cast<const U8*>(p.bytes().data()) + 32);
            }
            d.primary.key = v6_key(a, pub.data(), created);
            d.primary.flags = flag::certify | flag::sign;
            d.primary.expires = expiry;
        }
        const PublicKey& pk = d.primary.key;
        // the direct key signature: the key's flags, features and preferences
        {
            Bytes h = base_subpackets(pk, created);
            const U8 flags = flag::certify | flag::sign;
            subpacket(h, sub::key_flags, &flags, 1);
            if (expiry) {
                put_u32_sub(h, sub::key_expires, expiry);
            }
            const U8 features = 0x08 | 0x01;   // SEIPD v2, and v1 read
            subpacket(h, sub::features, &features, 1);
            const U8 sym[] = {cipher::aes256, cipher::aes128};
            subpacket(h, sub::pref_symmetric, sym, 2);
            const U8 aeads[] = {cipher::aes256, aead::ocb, cipher::aes128, aead::ocb, cipher::aes256, aead::gcm};
            subpacket(h, sub::pref_aead, aeads, 6);
            const U8 hashes[] = {hash::sha512, hash::sha256};
            subpacket(h, sub::pref_hash, hashes, 2);
            const U8 comp[] = {0};
            subpacket(h, sub::pref_compression, comp, 1);
            auto body = sign_v6(pk, s->primary.material, sigtype::direct_key, h, {}, [&](Hasher& hh) { hash_key(hh, pk); });
            d.direct.push_back(packet_bytes(tag::signature, body.data(), body.size()));
        }
        // the user IDs: positive certifications, the first the primary one
        for (size_t i = 0; i < o.user_ids.size(); ++i) {
            UserId u;
            u.id = std::string(o.user_ids[i].as_string_view());
            u.primary = i == 0;
            u.created = created;
            Bytes h = base_subpackets(pk, created);
            if (i == 0) {
                const U8 one = 1;
                subpacket(h, sub::primary_uid, &one, 1);
            }
            auto body = sign_v6(pk, s->primary.material, sigtype::positive_cert, h, {}, [&](Hasher& hh) {
                hash_key(hh, pk);
                hash_uid(hh, u.id);
            });
            u.sigs.push_back(packet_bytes(tag::signature, body.data(), body.size()));
            d.uids.push_back(std::move(u));
        }
        // the encryption subkey: X25519 or X448
        {
            const U8 a = c448 ? algo::x448 : algo::x25519;
            const size_t n = native_secret_size(a);
            SecretPart sp;
            sp.material = secret_bytes(n);
            random::fill(view_mut(ptr(sp.material), n));
            sp.present = true;
            Bytes pub;
            if (c448) {
                const auto p = x448::private_key::from_bytes(view(ptr(sp.material), n))->public_key();
                pub.assign(reinterpret_cast<const U8*>(p.bytes().data()), reinterpret_cast<const U8*>(p.bytes().data()) + 56);
            } else {
                const auto p = x25519::private_key::from_bytes(view(ptr(sp.material), n))->public_key();
                // rules-lint: ok no secret: pub takes the public key's bytes (x25519/x448 public_key().bytes()); the secret material stays
                // in sp.material (secret_bytes), moved into the key's SecretPart
                pub.assign(reinterpret_cast<const U8*>(p.bytes().data()), reinterpret_cast<const U8*>(p.bytes().data()) + 32);
            }
            Component c;
            c.key = v6_key(a, pub.data(), created);
            c.flags = flag::encrypt_comms | flag::encrypt_storage;
            c.expires = expiry;
            Bytes h = base_subpackets(pk, created);
            subpacket(h, sub::key_flags, &c.flags, 1);
            if (expiry) {
                put_u32_sub(h, sub::key_expires, expiry);
            }
            auto body = sign_v6(pk, s->primary.material, sigtype::subkey_binding, h, {}, [&](Hasher& hh) {
                hash_key(hh, pk);
                hash_key(hh, c.key);
            });
            c.sigs.push_back(packet_bytes(tag::signature, body.data(), body.size()));
            d.subkeys.push_back(std::move(c));
            s->subkeys.push_back(std::move(sp));
        }
        return OpenPgpAccess::make_secret(std::move(key));
    }

    expected<secret_key, error> secret_key::parse(span<const byte> data, span<const byte> passphrase, const limits& l) {
        auto raw = dearmor(reinterpret_cast<const U8*>(data.data()), data.size());
        if (!raw) {
            return unexpected<error>(raw.error());
        }
        auto ps = packets_of(ptr(*raw), raw->size());
        if (!ps) {
            return unexpected<error>(ps.error());
        }
        KeyData key;
        size_t i = 0;
        Budget b(hashing_budget(data.size()), l);
        auto d = read_cert(*ps, i, &key, b, passphrase, l);
        if (!d) {
            return unexpected<error>(d.error());
        }
        if (i != ps->size()) {
            return unexpected<error>(error(errc::malformed, string("OpenPGP: data after the secret key")));
        }
        key.d = std::move(*d);
        return OpenPgpAccess::make_secret(std::move(key));
    }

    certificate secret_key::public_certificate() const {
        crypto::detail::KeyUse<const State> use(*sgcl::detail::nonnull(_s));
        if (!use) {
            closed_key("public_certificate");
        }
        return OpenPgpAccess::make(_s->d);
    }

    namespace {
        // The transferable secret key (§10.2) in binary, every secret part
        // under passphrase or, with none, as it is. Each key packet's body is
        // made in a block of its exact size, the whole in one block of its
        // exact size: no growth leaves a copy of a secret behind
        secret_bytes transferable(const KeyData& s, span<const byte> passphrase) {
            const CertData& d = s.d;
            if (d.primary.key.version != 6) {
                throw std::invalid_argument("sgcl::crypto::openpgp::secret_key::to_armor: a v4 key is not written (RFC 9580 profile)");
            }
            std::vector<secret_bytes> bodies;   // the key packets' bodies, the primary first
            bodies.reserve(1 + d.subkeys.size());
            std::optional<Protection> protection;
            if (!passphrase.empty()) {
                protection.emplace(protection_of(passphrase));
            }
            const Protection* p = protection ? &*protection : nullptr;
            size_t total = 0;
            auto body_of = [&](U8 t, const PublicKey& k, const SecretPart& sp) {
                secret_bytes b;
                // unprotected: usage 0 and the material; protected: usage,
                // count, cipher, mode, spec length, the Argon2 spec (20), the
                // nonce (15) and the tag (16) besides, 56 in all
                reserve(b, k.body.size() + 1 + sp.material.size() + (passphrase.empty() ? 0 : 55));
                append(b, k.body.data(), k.body.size());
                write_secret(b, k, t, sp, p);
                total += header_size(b.size()) + b.size();
                bodies.push_back(std::move(b));
            };
            body_of(tag::secret_key, d.primary.key, s.primary);
            for (size_t i = 0; i < d.subkeys.size(); ++i) {
                body_of(tag::secret_subkey, d.subkeys[i].key, s.subkeys[i]);
            }
            for (const auto& g : d.direct) {
                total += g.size();
            }
            for (const auto& u : d.uids) {
                total += header_size(u.id.size()) + u.id.size();
                for (const auto& g : u.sigs) {
                    total += g.size();
                }
            }
            for (const auto& c : d.subkeys) {
                for (const auto& g : c.sigs) {
                    total += g.size();
                }
            }
            secret_bytes out;
            reserve(out, total);
            auto head = [&](U8 t, size_t n) {
                U8 h[6];
                append(out, h, header_to(h, t, n));
            };
            auto key_packet = [&](U8 t, const secret_bytes& body) {
                head(t, body.size());
                append(out, ptr(body), body.size());
            };
            key_packet(tag::secret_key, bodies[0]);
            for (const auto& g : d.direct) {
                append(out, g.data(), g.size());
            }
            for (const auto& u : d.uids) {
                head(tag::user_id, u.id.size());
                append(out, reinterpret_cast<const U8*>(u.id.data()), u.id.size());
                for (const auto& g : u.sigs) {
                    append(out, g.data(), g.size());
                }
            }
            for (size_t i = 0; i < d.subkeys.size(); ++i) {
                key_packet(tag::secret_subkey, bodies[1 + i]);
                for (const auto& g : d.subkeys[i].sigs) {
                    append(out, g.data(), g.size());
                }
            }
            return out;
        }
    }

    secret_text secret_key::to_armor() const {
        crypto::detail::KeyUse<const State> use(*sgcl::detail::nonnull(_s));
        if (!use) {
            closed_key("to_armor");
        }
        const secret_bytes b = transferable(*_s, slice<const byte>());
        constexpr std::string_view label = "PRIVATE KEY BLOCK";
        secret_bytes out(armored_size(label, b.size()));
        armor_to(reinterpret_cast<char*>(out.as_span().data()), label, ptr(b), b.size());
        return secret_text(std::move(out));
    }

    string secret_key::to_armor(span<const byte> passphrase) const {
        if (passphrase.empty()) {
            throw std::invalid_argument("sgcl::crypto::openpgp::secret_key::to_armor: an empty passphrase (to_armor() writes the key unprotected)");
        }
        crypto::detail::KeyUse<const State> use(*sgcl::detail::nonnull(_s));
        if (!use) {
            closed_key("to_armor");
        }
        const secret_bytes b = transferable(*_s, passphrase);
        return string(armor("PRIVATE KEY BLOCK", ptr(b), b.size()));
    }

    secret_key secret_key::clone() const {
        crypto::detail::KeyUse<const State> use(*sgcl::detail::nonnull(_s));
        if (!use) {
            closed_key("clone");
        }
        return OpenPgpAccess::make_secret(static_cast<const KeyData&>(*_s));
    }
}
