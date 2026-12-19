//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The ciphers of OpenPGP (pgp.h): the AEAD modes of §5.13 over AES (EAX of
// Bellare, Rogaway and Wagner from AES-CTR and AES-CMAC as its paper defines
// it; OCB and GCM the module's), the CFB of §5.7 for SEIPD v1 and v4 keys,
// and the string-to-key specifiers of §3.7.
#include <src/crypto/openpgp/pgp.h>

#include <sgcl/core/aliases.h>
#include <sgcl/core/array.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/crypto/aes.h>
#include <sgcl/crypto/argon2.h>
#include <sgcl/crypto/cmac.h>
#include <sgcl/crypto/constant_time.h>
#include <sgcl/crypto/ctr.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/gcm.h>
#include <sgcl/crypto/ocb.h>
#include <sgcl/crypto/openpgp.h>
#include <sgcl/crypto/random.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/crypto/secure_zero.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <utility>

namespace sgcl::inline v1::crypto::openpgp::detail {
    namespace {
        span<const byte> view(const U8* p, size_t n) noexcept {
            return span<const byte>(reinterpret_cast<const byte*>(p), n);
        }

        span<byte> view_mut(U8* p, size_t n) noexcept {
            return span<byte>(reinterpret_cast<byte*>(p), n);
        }

        // EAX's OMAC^t(x): CMAC over the block [t] and x
        void omac(const U8* key, size_t klen, U8 t, const U8* x, size_t n, U8* out) {
            aes_cmac m(view(key, klen));
            U8 block[16] = {};
            block[15] = t;
            m.update(view(block, 16));
            m.update(view(x, n));
            auto v = m.value();
            std::memcpy(out, v.data(), 16);
            crypto::detail::secure_zero(v.data(), v.size());
        }

        // EAX (nonce of 16 bytes here): the tag N' ^ H' ^ C' over the
        // ciphertext; seal: out = CTR(in) and the tag after it
        void eax_tag(const U8* key, size_t klen, const U8* nonce, const U8* ad, size_t adn, const U8* ct, size_t n, U8* tag) {
            U8 nn[16], hh[16], cc[16];
            omac(key, klen, 0, nonce, 16, nn);
            omac(key, klen, 1, ad, adn, hh);
            omac(key, klen, 2, ct, n, cc);
            for (int i = 0; i < 16; ++i) {
                tag[i] = U8(nn[i] ^ hh[i] ^ cc[i]);
            }
            // N', H' and C' give the tag of any ciphertext with this nonce
            // and data (DESIGN 1484)
            crypto::detail::secure_zero(nn, sizeof nn);
            crypto::detail::secure_zero(hh, sizeof hh);
            crypto::detail::secure_zero(cc, sizeof cc);
        }

        void eax_ctr(const U8* key, size_t klen, const U8* nonce, const U8* in, size_t n, U8* out) {
            U8 nn[16];
            omac(key, klen, 0, nonce, 16, nn);
            aes_ctr c(view(key, klen), view(nn, 16));
            c.xor_key_stream(view_mut(out, n), view(in, n));
            crypto::detail::secure_zero(nn, sizeof nn);
        }
    }

    bool aead_seal(U8 cipher_algo, U8 mode, const U8* key, const U8* nonce, const U8* ad, size_t adn, const U8* in, size_t n, U8* out) {
        const size_t klen = key_size_of(cipher_algo);
        if (!klen) {
            return false;
        }
        const auto k = view(key, klen);
        switch (mode) {
            case aead::ocb: {
                aes_ocb a(k);
                a.seal_to(view_mut(out, n + 16), view(nonce, 15), view(in, n), view(ad, adn));
                return true;
            }
            case aead::gcm: {
                aes_gcm a(k);
                a.seal_to(view_mut(out, n + 16), view(nonce, 12), view(in, n), view(ad, adn));
                return true;
            }
            case aead::eax: {
                eax_ctr(key, klen, nonce, in, n, out);
                eax_tag(key, klen, nonce, ad, adn, out, n, out + n);
                return true;
            }
            default: return false;
        }
    }

    bool aead_open(U8 cipher_algo, U8 mode, const U8* key, const U8* nonce, const U8* ad, size_t adn, const U8* in, size_t n, U8* out) {
        const size_t klen = key_size_of(cipher_algo);
        if (!klen || n < 16) {
            return false;
        }
        const auto k = view(key, klen);
        switch (mode) {
            case aead::ocb: {
                aes_ocb a(k);
                return a.open_to(view_mut(out, n - 16), view(nonce, 15), view(in, n), view(ad, adn)).has_value();
            }
            case aead::gcm: {
                aes_gcm a(k);
                return a.open_to(view_mut(out, n - 16), view(nonce, 12), view(in, n), view(ad, adn)).has_value();
            }
            case aead::eax: {
                // the tag computed is the valid tag of what was offered,
                // a forgery's too: zeroed on both roads (DESIGN 1484)
                U8 tag[16];
                eax_tag(key, klen, nonce, ad, adn, in, n - 16, tag);
                const bool ok = constant_time::equal(view(tag, 16), view(in + n - 16, 16));
                crypto::detail::secure_zero(tag, sizeof tag);
                if (!ok) {
                    if (n > 16 && out != in) {
                        sgcl::detail::fill_bytes(out, 0, n - 16);
                    }
                    return false;
                }
                eax_ctr(key, klen, nonce, in, n - 16, out);
                return true;
            }
            default: return false;
        }
    }

    void cfb_decrypt(U8 cipher_algo, const U8* key, const U8* iv, const U8* in, size_t n, U8* out) {
        aes a(view(key, key_size_of(cipher_algo)));
        array<byte, 16> reg;
        std::memcpy(reg.data(), iv, 16);
        // the keystream and the register zeroed after the loop: the last
        // block covers a session key's last bytes (DESIGN 1484)
        array<byte, 16> ks;
        U8 c[16];
        for (size_t i = 0; i < n; i += 16) {
            ks = a.encrypt_block(reg);
            const size_t m = n - i < 16 ? n - i : 16;
            sgcl::detail::copy_bytes(c, in + i, m);   // in may be out
            for (size_t j = 0; j < m; ++j) {
                out[i + j] = U8(c[j] ^ U8(ks[j]));
            }
            sgcl::detail::copy_bytes(reg.data(), c, m);
        }
        crypto::detail::secure_zero(ks.data(), ks.size());
        crypto::detail::secure_zero(c, sizeof c);
        crypto::detail::secure_zero(reg.data(), reg.size());
    }

    // --- S2K (§3.7) -------------------------------------------------------------------

    namespace {
        // Iterated and salted (§3.7.1.3): the salt and the password hashed
        // until count bytes went in (whole once when count is less), a
        // context per digest's worth of key, the i-th preloaded with i zeros
        void iterated(U8 h, const U8* salt, uint64_t count, span<const byte> password, U8* out, size_t key_size) {
            const size_t ds = digest_size_of(h);
            const size_t sp = 8 + password.size();
            if (count < sp) {
                count = sp;
            }
            secret_bytes buf(sp);
            std::memcpy(ptr(buf), salt, 8);
            if (!password.empty()) {
                sgcl::detail::copy_bytes(ptr(buf) + 8, password.data(), password.size());
            }
            secret_bytes digest(ds);
            for (size_t done = 0, i = 0; done < key_size; ++i) {
                Hasher hh(h);
                static const U8 zeros[64] = {};
                for (size_t z = i; z > 0;) {
                    const size_t k = z < 64 ? z : 64;
                    hh.update(zeros, k);
                    z -= k;
                }
                uint64_t left = count;
                while (left >= sp) {
                    hh.update(ptr(buf), sp);
                    left -= sp;
                }
                hh.update(ptr(buf), size_t(left));
                hh.finish(ptr(digest));
                const size_t take = key_size - done < ds ? key_size - done : ds;
                sgcl::detail::copy_bytes(out + done, ptr(digest), take);
                done += take;
            }
        }
    }

    namespace {
        expected<secret_bytes, error> s2k_derive(const U8* spec, size_t n, span<const byte> password, size_t key_size, const limits& l, Budget& b,
                                           bool v6);
    }

    expected<secret_bytes, error> s2k_key(const U8* spec, size_t n, span<const byte> password, size_t key_size, const limits& l, Budget& b,
                                    bool v6) {
        // one derivation per distinct specifier in a call (the password is
        // the call's), looked up in the call's tree: O(log n) a specifier
        Bytes id(n + 1);
        id[0] = U8(key_size);
        if (n) {
            sgcl::detail::copy_bytes(id.data() + 1, spec, n);
        }
        if (auto it = b.derived.find(id); it != b.derived.end()) {
            return it->second.clone();
        }
        auto key = s2k_derive(spec, n, password, key_size, l, b, v6);
        if (key) {
            b.derived.emplace(std::move(id), key->clone());
        }
        return key;
    }

    namespace {
    expected<secret_bytes, error> s2k_derive(const U8* spec, size_t n, span<const byte> password, size_t key_size, const limits& l, Budget& b,
                                       bool v6) {
        Reader r(spec, n);
        const U8 type = r.get();
        secret_bytes key(key_size);
        switch (type) {
            case 3: {
                const U8 h = r.get();
                const U8* salt = r.take(8);
                const U8 c = r.get();
                if (!r.ok || r.left() != 0) {
                    return unexpected<error>(error(errc::malformed, string("OpenPGP: an iterated S2K specifier of another length")));
                }
                if (digest_size_of(h) == 0) {
                    return unexpected<error>(error(errc::unsupported, string("OpenPGP: an S2K hash the module does not use")));
                }
                if (v6 && h == hash::sha1) {   // §9.5: never in a v6 packet's S2K
                    return unexpected<error>(error(errc::unsupported, string("OpenPGP: SHA-1 in the S2K of a v6 packet (§9.5)")));
                }
                uint64_t count = uint64_t(16 + (c & 15)) << ((c >> 4) + 6);
                if (count < 8 + password.size()) {
                    count = 8 + password.size();
                }
                // the call's budget: count bytes per hash context
                const size_t contexts = (key_size + digest_size_of(h) - 1) / digest_size_of(h);
                if (count * contexts > b.iterated) {
                    return unexpected<error>(error(errc::unsupported, string("OpenPGP: iterated S2Ks hashing more than limits::max_s2k_hashing in one call")));
                }
                b.iterated -= count * contexts;
                iterated(h, salt, count, password, ptr(key), key_size);
                return key;
            }
            case 4: {
                const U8* salt = r.take(16);
                const U8 t = r.get(), p = r.get(), m = r.get();
                if (!r.ok || r.left() != 0) {
                    return unexpected<error>(error(errc::malformed, string("OpenPGP: an Argon2 S2K specifier of another length")));
                }
                // §3.7.1.4: t and p at least 1, m at least 3 + ceil(log2(p)), at most 31
                unsigned lg = 0;
                while ((1u << lg) < p) {
                    ++lg;
                }
                if (t == 0 || p == 0 || m < 3 + lg || m > 31) {
                    return unexpected<error>(error(errc::malformed, string("OpenPGP: Argon2 parameters out of their range")));
                }
                if ((uint64_t(1024) << m) > l.max_argon2_memory) {
                    return unexpected<error>(error(errc::unsupported, string("OpenPGP: an Argon2 S2K of more memory than limits::max_argon2_memory")));
                }
                if (t > l.max_argon2_passes) {
                    return unexpected<error>(error(errc::unsupported, string("OpenPGP: an Argon2 S2K of more passes than limits::max_argon2_passes")));
                }
                const uint64_t cost = (uint64_t(1024) << m) * t;
                if (cost > b.argon2) {
                    return unexpected<error>(error(errc::unsupported, string("OpenPGP: Argon2 S2Ks above limits::max_argon2_total in one call")));
                }
                b.argon2 -= cost;
                argon2::options o;
                o.variant = argon2::variant::id;
                o.iterations = t;
                o.memory = uint32_t(1) << m;
                o.parallelism = p;
                argon2::derive_to(view_mut(ptr(key), key_size), password, view(salt, 16), o);
                return key;
            }
            case 0:
            case 1:
                return unexpected<error>(error(errc::unsupported, string("OpenPGP: a simple or salted S2K (§3.7.2.1: not for new data)")));
            default:
                return unexpected<error>(error(errc::unsupported, string("OpenPGP: an S2K of type " + std::to_string(type))));
        }
    }

    }

    Bytes s2k_argon2_spec() {
        Bytes s(20);
        s[0] = 4;
        random::fill(view_mut(s.data() + 1, 16));
        s[17] = 3;    // t: 3 passes
        s[18] = 4;    // p: 4 lanes
        s[19] = 16;   // m: 2^16 KiB = 64 MiB (§3.7.1.4's second recommended set)
        return s;
    }
}
