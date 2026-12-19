//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The password-based encryptions of RFC 8018 and RFC 7292 (pbe.h)
#include <sgcl/core/aliases.h>
#include <sgcl/core/array.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/hash_id.h>
#include <sgcl/crypto/pkcs8.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/encoding/asn1.h>
#include <sgcl/encoding/detail/asn1_core.h>
#include <sgcl/encoding/error.h>
#include <src/crypto/detail/pbe.h>
#include <src/crypto/detail/legacy_cipher.h>
#include <src/crypto/detail/secret_digest.h>
#include <sgcl/crypto/cbc.h>
#include <sgcl/crypto/hmac.h>
#include <sgcl/crypto/md5.h>
#include <sgcl/crypto/pbkdf2.h>
#include <sgcl/crypto/random.h>
#include <sgcl/crypto/scrypt.h>
#include <sgcl/crypto/secure_zero.h>
#include <sgcl/crypto/sha1.h>
#include <sgcl/crypto/sha256.h>
#include <sgcl/core/detail/bytes.h>

#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::crypto::detail::pbe {
    expected<void, error> Limits::take(uint64_t iterations) noexcept {
        if (iterations > each) {
            return unexpected(error(errc::unsupported, string(std::string(who) + "more iterations than options::" + std::string(each_name))));
        }
        if (iterations > left) {
            return unexpected(error(errc::unsupported, string(std::string(who) + "more iterations than options::" + std::string(left_name))));
        }
        left -= iterations;
        return {};
    }

    error Limits::bad(std::string_view what) const {
        return error(errc::malformed, string(std::string(who) + std::string(what)));
    }

    error Limits::unsupported(std::string_view what) const {
        return error(errc::unsupported, string(std::string(who) + std::string(what)));
    }

    error Limits::authentication() const {
        return error(errc::authentication, string(std::string(who) + std::string(wrong)));
    }

    error Limits::not_plaintext(std::string_view what) const {
        if (verified) {
            return error(errc::malformed, string(std::string(who) + std::string(what)));
        }
        return authentication();
    }

    error Limits::of_plaintext(error e) const {
        return verified ? std::move(e) : authentication();
    }

    secret_bytes bmp_password(span<const byte> password) {
        // Two passes over the password where it lies, no buffer between: the
        // first reads it as UTF-8 and counts the BMPString's units (a
        // password that is not UTF-8 is taken byte by byte, each a code
        // point below 256), the second writes them straight into the
        // secret_bytes of their size (module review C2: the code points
        // went through a std::vector whose growths freed blocks unzeroed)
        const auto* p = reinterpret_cast<const uint8_t*>(password.data());
        const size_t n = password.size();
        // the code point at i and its length; 0 for bytes that are not UTF-8
        auto next = [&](size_t i, uint32_t& c) -> size_t {
            c = p[i];
            const size_t len = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 0;
            if (len == 0 || i + len > n) {
                return 0;
            }
            if (len > 1) {
                c &= 0xFFu >> (len + 1);
                for (size_t k = 1; k < len; ++k) {
                    if ((p[i + k] >> 6) != 2) {
                        return 0;
                    }
                    c = c << 6 | (p[i + k] & 0x3F);
                }
            }
            return len;
        };
        bool utf8 = true;
        size_t units = 0;
        for (size_t i = 0; i < n;) {
            uint32_t c;
            const size_t len = next(i, c);
            if (len == 0) {
                utf8 = false;
                break;
            }
            units += c >= 0x10000 ? 2 : 1;
            i += len;
        }
        if (!utf8) {
            units = n;
        }
        secret_bytes out(2 * units + 2);
        auto* o = reinterpret_cast<uint8_t*>(out.as_span().data());
        for (size_t i = 0; i < n;) {
            uint32_t c = p[i];
            size_t len = 1;
            if (utf8) {
                len = next(i, c);
            }
            if (c >= 0x10000) {
                const uint32_t v = c - 0x10000;
                const uint32_t hi = 0xD800 | (v >> 10), lo = 0xDC00 | (v & 0x3FF);
                *o++ = uint8_t(hi >> 8);
                *o++ = uint8_t(hi);
                *o++ = uint8_t(lo >> 8);
                *o++ = uint8_t(lo);
            } else {
                *o++ = uint8_t(c >> 8);
                *o++ = uint8_t(c);
            }
            i += len;
        }
        *o++ = 0;
        *o = 0;
        return out;
    }

    namespace {
        template<class H>
        secret_bytes kdf12(uint8_t id, span<const byte> bmp, span<const byte> salt, uint32_t iterations, size_t n) {
            constexpr size_t u = H::digest_size, v = H::block_size;
            auto fill = [&](span<const byte> src) {
                const size_t len = src.empty() ? 0 : v * ((src.size() + v - 1) / v);
                std::vector<uint8_t> out(len);
                for (size_t i = 0; i < len; ++i) {
                    out[i] = uint8_t(src[i % src.size()]);
                }
                return out;
            };
            std::vector<uint8_t> s = fill(salt), pw = fill(bmp);
            std::vector<uint8_t> big(s.size() + pw.size());
            if (!s.empty()) {
                sgcl::detail::copy_bytes(big.data(), s.data(), s.size());
            }
            if (!pw.empty()) {
                sgcl::detail::copy_bytes(big.data() + s.size(), pw.data(), pw.size());
            }
            secure_zero(pw.data(), pw.size());
            uint8_t d[v];
            std::memset(d, id, v);
            secret_bytes out(n);
            auto* o = reinterpret_cast<uint8_t*>(out.as_span().data());
            for (size_t done = 0; done < n;) {
                // A_i = H^c(D || I): every hasher zeroed, so that neither
                // the password's blocks nor an A_i stays on the frame
                // (DESIGN 1484)
                H h;
                h.update(span<const byte>(reinterpret_cast<const byte*>(d), v));
                h.update(span<const byte>(reinterpret_cast<const byte*>(big.data()), big.size()));
                array<byte, u> a;
                finish_secret(h, reinterpret_cast<unsigned char*>(a.data()));
                for (uint32_t r = 1; r < iterations; ++r) {
                    of_secret<H>(span<const byte>(a.data(), a.size()), reinterpret_cast<unsigned char*>(a.data()));
                }
                const size_t take = n - done < u ? n - done : u;
                sgcl::detail::copy_bytes(o + done, a.data(), take);
                done += take;
                if (done >= n) {
                    secure_zero(a.data(), a.size());
                    break;
                }
                // I_j = (I_j + B + 1) mod 2^(8v), B the digest repeated to v bytes
                uint8_t b[v];
                for (size_t i = 0; i < v; ++i) {
                    b[i] = uint8_t(a[i % u]);
                }
                for (size_t j = 0; j < big.size(); j += v) {
                    unsigned carry = 1;
                    for (size_t i = v; i-- > 0;) {
                        carry += unsigned(big[j + i]) + b[i];
                        big[j + i] = uint8_t(carry);
                        carry >>= 8;
                    }
                }
                secure_zero(b, sizeof b);
                secure_zero(a.data(), a.size());
            }
            secure_zero(big.data(), big.size());
            return out;
        }

        optional<hash_id> prf_of(const oid& o) noexcept {
            if (o == hmac_sha1) {
                return hash_id::sha1;
            }
            if (o == hmac_sha224) {
                return hash_id::sha224;
            }
            if (o == hmac_sha256) {
                return hash_id::sha256;
            }
            if (o == hmac_sha384) {
                return hash_id::sha384;
            }
            if (o == hmac_sha512) {
                return hash_id::sha512;
            }
            return nullopt;
        }

        // How a key is derived: PBKDF2 or scrypt, with its parameters
        struct Kdf {
            bool scrypt = false;
            slice<const byte> salt;
            uint64_t iterations = 0;     // PBKDF2's count
            hash_id prf = hash_id::sha1;
            uint64_t cost = 0, block_size = 0, parallelism = 0;   // scrypt's N, r, p
            size_t key_length = 0;       // 0: not given
        };

        expected<Kdf, error> read_kdf(const asn1& alg, const Limits& l) {
            auto id = alg.is(asn1::type::sequence) && alg.size() == 2 ? alg[0].as_oid() : nullopt;
            if (!id) {
                return unexpected(l.bad("a key derivation that does not read"));
            }
            const asn1 p = alg[1];
            Kdf out;
            if (*id == kdf_pbkdf2) {
                if (!p.is(asn1::type::sequence) || p.size() < 2 || p.size() > 4) {
                    return unexpected(l.bad("PBKDF2's parameters do not read"));
                }
                auto salt = p[0].as_bytes();
                auto iter = p[1].as_int();
                if (!salt || !p[0].is(asn1::type::octet_string) || !iter || *iter < 1) {
                    return unexpected(l.bad("PBKDF2's salt or iteration count does not read"));
                }
                out.salt = *salt;
                out.iterations = uint64_t(*iter);
                size_t at = 2;
                if (at < p.size() && p[at].is(asn1::type::integer)) {
                    auto kl = p[at].as_int();
                    if (!kl || *kl < 1 || *kl > 64) {
                        return unexpected(l.bad("PBKDF2's key length does not read"));
                    }
                    out.key_length = size_t(*kl);
                    ++at;
                }
                if (at < p.size()) {
                    const asn1 prf = p[at];
                    auto h = prf.is(asn1::type::sequence) && prf.size() >= 1 ? prf[0].as_oid() : nullopt;
                    auto d = h ? prf_of(*h) : nullopt;
                    if (!d) {
                        return unexpected(l.unsupported("a PBKDF2 PRF the module does not have" + (h ? ": " + std::string(h->to_string().as_string_view()) : std::string())));
                    }
                    out.prf = *d;
                    ++at;
                }
                if (at != p.size()) {
                    return unexpected(l.bad("PBKDF2's parameters do not read"));
                }
                return out;
            }
            if (*id == kdf_scrypt) {
                if (!p.is(asn1::type::sequence) || p.size() < 4 || p.size() > 5) {
                    return unexpected(l.bad("scrypt's parameters do not read"));
                }
                auto salt = p[0].as_bytes();
                auto n = p[1].as_int(), r = p[2].as_int(), q = p[3].as_int();
                if (!salt || !p[0].is(asn1::type::octet_string) || !n || !r || !q || *n < 2 || *r < 1 || *q < 1) {
                    return unexpected(l.bad("scrypt's parameters do not read"));
                }
                if ((*n & (*n - 1)) != 0) {
                    return unexpected(l.bad("scrypt's cost is not a power of two"));
                }
                out.scrypt = true;
                out.salt = *salt;
                out.cost = uint64_t(*n);
                out.block_size = uint64_t(*r);
                out.parallelism = uint64_t(*q);
                if (p.size() == 5) {
                    auto kl = p[4].as_int();
                    if (!kl || *kl < 1 || *kl > 64) {
                        return unexpected(l.bad("scrypt's key length does not read"));
                    }
                    out.key_length = size_t(*kl);
                }
                return out;
            }
            return unexpected(l.unsupported("a key derivation the module does not have: " + std::string(id->to_string().as_string_view())));
        }

        expected<secret_bytes, error> derive(const Kdf& k, span<const byte> password, size_t n, Limits& l) {
            if (!k.scrypt) {
                if (k.iterations > UINT32_MAX) {
                    return unexpected(l.unsupported("more iterations than options::" + std::string(l.each_name)));
                }
                if (auto r = l.take(k.iterations); !r) {
                    return unexpected(r.error());
                }
                return visit_hash(k.prf, [&](auto t) { return crypto::pbkdf2<typename decltype(t)::type>::derive(password, k.salt, uint32_t(k.iterations), n); });
            }
            // 128 r N p bytes, each factor checked against the limit before the product
            const uint64_t limit = l.max_memory;
            if (k.cost > limit || k.block_size > limit || k.parallelism > limit || k.cost > UINT32_MAX || k.block_size > UINT32_MAX ||
                k.parallelism > UINT32_MAX) {
                return unexpected(l.unsupported("scrypt's memory past options::max_memory"));
            }
            const unsigned __int128 memory = (unsigned __int128)128 * k.block_size * k.cost * k.parallelism;
            if (memory > limit) {
                return unexpected(l.unsupported("scrypt's memory past options::max_memory"));
            }
            // its work counted with the iterations of all derivations: N p
            const uint64_t work = k.cost * k.parallelism;
            if (work > l.left) {
                return unexpected(l.unsupported("more iterations than options::" + std::string(l.left_name)));
            }
            l.left -= work;
            try {
                return crypto::scrypt::derive(password, k.salt, n,
                                              crypto::scrypt::options{uint32_t(k.cost), uint32_t(k.block_size), uint32_t(k.parallelism)});
            } catch (const std::invalid_argument&) {
                return unexpected(l.unsupported("scrypt's parameters past what it computes"));
            }
        }

    }

    expected<secret_bytes, error> cbc_decrypt(Cipher c, span<const byte> key, span<const byte> iv, unsigned rc2_bits,
                                                  span<const byte> ct, const Limits& l) {
            const size_t block = c == Cipher::aes ? 16 : 8;
            if (ct.empty() || ct.size() % block != 0) {
                return unexpected(l.bad("a ciphertext of no whole blocks"));
            }
            secret_bytes out(ct.size());
            auto* o = reinterpret_cast<uint8_t*>(out.as_span().data());
            const auto* in = reinterpret_cast<const uint8_t*>(ct.data());
            const auto* k = reinterpret_cast<const uint8_t*>(key.data());
            const auto* v = reinterpret_cast<const uint8_t*>(iv.data());
            switch (c) {
                case Cipher::aes: {
                    aes_cbc a(key, iv);
                    a.decrypt_blocks(out.as_span(), ct);
                    break;
                }
                case Cipher::des: {
                    DesKey dk;
                    des_schedule(k, dk);
                    des_cbc_decrypt(&dk, 1, v, in, o, ct.size());
                    secure_zero(&dk, sizeof dk);
                    break;
                }
                case Cipher::des3: {
                    DesKey dk[3];
                    des_schedule(k, dk[0]);
                    des_schedule(k + 8, dk[1]);
                    des_schedule(key.size() == 24 ? k + 16 : k, dk[2]);
                    des_cbc_decrypt(dk, 3, v, in, o, ct.size());
                    secure_zero(dk, sizeof dk);
                    break;
                }
                case Cipher::rc2: {
                    Rc2Key rk;
                    rc2_schedule(k, key.size(), rc2_bits, rk);
                    rc2_cbc_decrypt(rk, v, in, o, ct.size());
                    secure_zero(&rk, sizeof rk);
                    break;
                }
            }
            // PKCS #7: 1 to block, the last `pad` bytes equal to it, checked whole
            const uint8_t* last = o + out.size() - block;
            const uint32_t pad = last[block - 1];
            uint32_t badpad = (((pad | (0u - pad)) >> 31) ^ 1u) | (uint32_t(uint32_t(block) - pad) >> 31);
            for (uint32_t i = 0; i < block; ++i) {
                const uint32_t in_pad = uint32_t(i - pad) >> 31;
                const uint32_t diff = uint32_t(last[block - 1 - i] ^ pad);
                badpad |= in_pad & ((diff | (0u - diff)) >> 31);
            }
            if (badpad) {
                return unexpected(l.authentication());
            }
            out.resize(out.size() - pad);
            return out;
        }

    namespace {
        // RC2-CBC-Parameter (RFC 8018 B.2.3): the version naming the effective
        // key bits (160: 40, 120: 64, 58: 128, 256 or more: itself; absent: 32), the IV
        expected<pair<unsigned, slice<const byte>>, error> read_rc2_params(const asn1& p, const Limits& l) {
            if (!p.is(asn1::type::sequence) || p.size() < 1 || p.size() > 2) {
                return unexpected(l.bad("RC2's parameters do not read"));
            }
            unsigned bits = 32;
            if (p.size() == 2) {
                auto ver = p[0].as_int();
                if (!ver || *ver < 0 || *ver > 1024) {
                    return unexpected(l.bad("RC2's parameter version does not read"));
                }
                if (*ver == 160) {
                    bits = 40;
                } else if (*ver == 120) {
                    bits = 64;
                } else if (*ver == 58) {
                    bits = 128;
                } else if (*ver >= 256) {
                    bits = unsigned(*ver);
                } else {
                    return unexpected(l.unsupported("an RC2 parameter version that names no key size: " + std::to_string(*ver)));
                }
            }
            auto iv = p[p.size() - 1].as_bytes();
            if (!iv || !p[p.size() - 1].is(asn1::type::octet_string) || iv->size() != 8) {
                return unexpected(l.bad("RC2's IV does not read"));
            }
            return pair<unsigned, slice<const byte>>(bits, *iv);
        }

        expected<secret_bytes, error> decrypt_pbes2(const asn1& params, span<const byte> ct, span<const byte> password, Limits& l) {
            if (!params.is(asn1::type::sequence) || params.size() != 2) {
                return unexpected(l.bad("PBES2's parameters do not read"));
            }
            auto kdf = read_kdf(params[0], l);
            if (!kdf) {
                return unexpected(kdf.error());
            }
            const asn1 scheme = params[1];
            auto cipher = scheme.is(asn1::type::sequence) && scheme.size() == 2 ? scheme[0].as_oid() : nullopt;
            if (!cipher) {
                return unexpected(l.bad("PBES2's encryption scheme does not read"));
            }
            Cipher c;
            size_t key_size = 0;
            unsigned rc2_bits = 0;
            slice<const byte> iv;
            if (*cipher == aes128_cbc || *cipher == aes192_cbc || *cipher == aes256_cbc) {
                c = Cipher::aes;
                key_size = *cipher == aes128_cbc ? 16 : *cipher == aes192_cbc ? 24 : 32;
                auto v = scheme[1].as_bytes();
                if (!v || !scheme[1].is(asn1::type::octet_string) || v->size() != 16) {
                    return unexpected(l.bad("the cipher's IV does not read"));
                }
                iv = *v;
            } else if (*cipher == des_ede3_cbc || *cipher == des_cbc) {
                c = *cipher == des_cbc ? Cipher::des : Cipher::des3;
                key_size = *cipher == des_cbc ? 8 : 24;
                auto v = scheme[1].as_bytes();
                if (!v || !scheme[1].is(asn1::type::octet_string) || v->size() != 8) {
                    return unexpected(l.bad("the cipher's IV does not read"));
                }
                iv = *v;
            } else if (*cipher == rc2_cbc) {
                c = Cipher::rc2;
                auto rp = read_rc2_params(scheme[1], l);
                if (!rp) {
                    return unexpected(rp.error());
                }
                rc2_bits = rp->first;
                iv = rp->second;
                key_size = kdf->key_length ? kdf->key_length : 16;
            } else {
                return unexpected(l.unsupported("a PBES2 cipher the module does not have: " + std::string(cipher->to_string().as_string_view())));
            }
            if (kdf->key_length && kdf->key_length != key_size) {
                return unexpected(l.bad("the key length of the derivation is not the cipher's"));
            }
            if (ct.empty() || ct.size() % (c == Cipher::aes ? 16 : 8) != 0) {
                return unexpected(l.bad("a ciphertext of no whole blocks"));
            }
            auto key = derive(*kdf, password, key_size, l);
            if (!key) {
                return unexpected(key.error());
            }
            return cbc_decrypt(c, key->as_span(), iv, rc2_bits, ct, l);
        }

        expected<secret_bytes, error> decrypt_pbes1(const oid& id, const asn1& params, span<const byte> ct, span<const byte> password,
                                                    Limits& l) {
            if (!params.is(asn1::type::sequence) || params.size() != 2) {
                return unexpected(l.bad("PBES1's parameters do not read"));
            }
            auto salt = params[0].as_bytes();
            auto iter = params[1].as_int();
            if (!salt || !params[0].is(asn1::type::octet_string) || salt->size() != 8 || !iter || *iter < 1) {
                return unexpected(l.bad("PBES1's salt or iteration count does not read"));
            }
            if (ct.empty() || ct.size() % 8 != 0) {
                return unexpected(l.bad("a ciphertext of no whole blocks"));
            }
            if (uint64_t(*iter) > UINT32_MAX) {
                return unexpected(l.unsupported("more iterations than options::" + std::string(l.each_name)));
            }
            if (auto r = l.take(uint64_t(*iter)); !r) {
                return unexpected(r.error());
            }
            const bool md5 = id == pbe_md5_des || id == pbe_md5_rc2;
            const bool rc2 = id == pbe_md5_rc2 || id == pbe_sha1_rc2;
            // PBKDF1 (RFC 8018 §5.1): T = Hash^c(P || S), the key its first 8 bytes, the IV the next 8
            uint8_t dk[20];
            // every hasher zeroed after it: the first holds the password in
            // its buffer, each later one a T (DESIGN 1484)
            const auto pbkdf1 = [&](auto h) {
                using H = decltype(h);
                h.update(password);
                h.update(*salt);
                finish_secret(h, dk);
                for (int64_t i = 1; i < *iter; ++i) {
                    of_secret<H>(span<const byte>(reinterpret_cast<const byte*>(dk), H::digest_size), dk);
                }
            };
            if (md5) {
                pbkdf1(crypto::md5());
            } else {
                pbkdf1(crypto::sha1());
            }
            auto r = cbc_decrypt(rc2 ? Cipher::rc2 : Cipher::des, span<const byte>(reinterpret_cast<const byte*>(dk), 8),
                                 span<const byte>(reinterpret_cast<const byte*>(dk + 8), 8), 64, ct, l);
            secure_zero(dk, sizeof dk);
            return r;
        }

        expected<secret_bytes, error> decrypt_pkcs12(const oid& id, const asn1& params, span<const byte> ct, span<const byte> password,
                                                     Limits& l) {
            const std::string s(id.to_string().as_string_view());
            const char last = s.back();
            if (s.size() != std::string("1.2.840.113549.1.12.1.1").size() || last < '1' || last > '6') {
                return unexpected(l.unsupported("a PKCS #12 PBE the module does not have: " + s));
            }
            if (last == '1' || last == '2') {
                return unexpected(l.unsupported(std::string("a PKCS #12 PBE of RC4 the module does not read: ") +
                                                (last == '1' ? "pbeWithSHAAnd128BitRC4" : "pbeWithSHAAnd40BitRC4")));
            }
            if (!params.is(asn1::type::sequence) || params.size() != 2) {
                return unexpected(l.bad("the PKCS #12 PBE's parameters do not read"));
            }
            auto salt = params[0].as_bytes();
            auto iter = params[1].as_int();
            if (!salt || !params[0].is(asn1::type::octet_string) || !iter || *iter < 1) {
                return unexpected(l.bad("the PKCS #12 PBE's salt or iteration count does not read"));
            }
            if (ct.empty() || ct.size() % 8 != 0) {
                return unexpected(l.bad("a ciphertext of no whole blocks"));
            }
            if (uint64_t(*iter) > UINT32_MAX) {
                return unexpected(l.unsupported("more iterations than options::" + std::string(l.each_name)));
            }
            // the key and the IV are two derivations: both counted
            if (auto r = l.take(uint64_t(*iter)); !r) {
                return unexpected(r.error());
            }
            if (auto r = l.take(uint64_t(*iter)); !r) {
                return unexpected(r.error());
            }
            Cipher c = last == '3' || last == '4' ? Cipher::des3 : Cipher::rc2;
            const size_t key_size = last == '3' ? 24 : last == '6' ? 5 : 16;
            const unsigned bits = last == '6' ? 40 : 128;
            // an empty password: the BMPString's two zero bytes, or no bytes (as
            // OpenSSL writes `-passout pass:`): the form the caller found by
            // the MAC, or both tried, the first whose padding reads kept
            auto attempt = [&](bool nothing) -> expected<secret_bytes, error> {
                secret_bytes bmp = nothing ? secret_bytes() : bmp_password(password);
                auto key = pkcs12_kdf(hash_id::sha1, 1, bmp.as_span(), *salt, uint32_t(*iter), key_size);
                auto iv = pkcs12_kdf(hash_id::sha1, 2, bmp.as_span(), *salt, uint32_t(*iter), 8);
                return cbc_decrypt(c, key.as_span(), iv.as_span(), bits, ct, l);
            };
            if (!password.empty() || l.empty_form == 1) {
                return attempt(false);
            }
            if (l.empty_form == 2) {
                return attempt(true);
            }
            auto r = attempt(false);
            if (r || r.error().code() != errc::authentication) {
                return r;
            }
            return attempt(true);
        }
    }

    expected<secret_bytes, error> derive_key(const asn1& kdf, span<const byte> password, size_t n, Limits& limits) {
        auto k = read_kdf(kdf, limits);
        if (!k) {
            return unexpected(k.error());
        }
        if (n == 0) {
            n = k->key_length;
        }
        if (n == 0 || (k->key_length && k->key_length != n)) {
            return unexpected(limits.bad("a key derivation without the key length it must give"));
        }
        return derive(*k, password, n, limits);
    }

    secret_bytes pkcs12_kdf(hash_id h, uint8_t id, span<const byte> bmp, span<const byte> salt, uint32_t iterations, size_t n) {
        return visit_hash(h, [&](auto t) { return kdf12<typename decltype(t)::type>(id, bmp, salt, iterations, n); });
    }

    expected<secret_bytes, error> decrypt(const asn1& alg, span<const byte> ciphertext, span<const byte> password, Limits& limits) {
        auto id = alg.is(asn1::type::sequence) && alg.size() >= 1 && alg.size() <= 2 ? alg[0].as_oid() : nullopt;
        if (!id) {
            return unexpected(limits.bad("an encryption algorithm that does not read"));
        }
        const asn1 params = alg[1];
        if (*id == pbes2) {
            return decrypt_pbes2(params, ciphertext, password, limits);
        }
        if (*id == pbe_md5_des || *id == pbe_md5_rc2 || *id == pbe_sha1_des || *id == pbe_sha1_rc2) {
            return decrypt_pbes1(*id, params, ciphertext, password, limits);
        }
        if (id->starts_with(pkcs12_pbe)) {
            return decrypt_pkcs12(*id, params, ciphertext, password, limits);
        }
        return unexpected(limits.unsupported("an encryption the module does not have: " + std::string(id->to_string().as_string_view())));
    }

    pair<asn1, vector<byte>> encrypt(span<const byte> plaintext, span<const byte> password, const pkcs8::options& o) {
        if (o.kdf == pkcs8::kdf::pbkdf2 && o.iterations == 0) {
            throw std::invalid_argument("sgcl::crypto::pkcs8: iterations of 0");
        }
        auto salt = random::bytes(16);
        auto iv = random::bytes(16);
        secret_bytes key;
        asn1 kdf;
        if (o.kdf == pkcs8::kdf::scrypt) {
            key = crypto::scrypt::derive(password, salt.as_slice(), 32, o.scrypt);
            kdf = asn1::sequence({asn1::object_identifier(kdf_scrypt), asn1::sequence({asn1::octet_string(salt.as_slice()), asn1::integer(o.scrypt.cost),
                                                                                       asn1::integer(o.scrypt.block_size),
                                                                                       asn1::integer(o.scrypt.parallelism)})});
        } else {
            key = crypto::pbkdf2<crypto::sha256>::derive(password, salt.as_slice(), o.iterations, 32);
            kdf = asn1::sequence({asn1::object_identifier(kdf_pbkdf2),
                                  asn1::sequence({asn1::octet_string(salt.as_slice()), asn1::integer(o.iterations),
                                                  asn1::sequence({asn1::object_identifier(hmac_sha256), asn1::null()})})});
        }
        aes_cbc c(key.as_span(), iv.as_span());
        vector<byte> ct = c.encrypt(plaintext);
        asn1 alg = asn1::sequence(
            {asn1::object_identifier(pbes2), asn1::sequence({kdf, asn1::sequence({asn1::object_identifier(aes256_cbc), asn1::octet_string(iv.as_slice())})})});
        return pair<asn1, vector<byte>>(alg, std::move(ct));
    }

    bool is_one_sequence(span<const byte> b) noexcept {
        const auto* p = reinterpret_cast<const uint8_t*>(b.data());
        const size_t n = b.size();
        if (n < 2 || p[0] != 0x30) {
            return false;
        }
        size_t len = 0, at = 2;
        if (p[1] < 0x80) {
            len = p[1];
        } else {
            const size_t k = p[1] & 0x7F;
            if (k == 0 || k > 4 || n < 2 + k || p[2] == 0) {
                return false;
            }
            for (size_t i = 0; i < k; ++i) {
                len = len << 8 | p[2 + i];
            }
            if (len < 0x80) {
                return false;
            }
            at = 2 + k;
        }
        return len == n - at;
    }

    namespace {
        // Whether the bytes may be one SEQUENCE by its header alone: the tag
        // of a SEQUENCE, then an indefinite length, or a length in any of
        // BER's forms equal to the bytes after the header. O(1) (a long
        // length's bytes at most), a superset of what the walks below and
        // is_one_sequence accept (each wants one element over all the bytes),
        // and no more work than is_one_sequence's for a plaintext it refuses
        bool sequence_header(const uint8_t* p, size_t n) noexcept {
            if (n < 2 || p[0] != 0x30) {
                return false;
            }
            if (p[1] == 0x80) {
                return true;
            }
            if (p[1] < 0x80) {
                return p[1] == n - 2;
            }
            const size_t k = p[1] & 0x7F;
            if (n < 2 + k) {
                return false;
            }
            size_t len = 0;
            for (size_t i = 0; i < k; ++i) {
                if (len > n) {
                    return false;   // only grows from here: past what the bytes hold
                }
                len = len << 8 | p[2 + i];
            }
            return len == n - 2 - k;
        }
    }

    optional<secret_bytes> key_sequence(secret_bytes plain) {
        using encoding::detail::Asn1Walk;
        const auto* p = reinterpret_cast<const uint8_t*>(plain.as_span().data());
        const size_t n = plain.size();
        // the header first: a plaintext refused by it costs what
        // is_one_sequence cost before the BER reading (no walk, no
        // allocation), so a wrong password whose padding reads by chance
        // takes no other path than before (RULES 14.32)
        if (!sequence_header(p, n)) {
            return nullopt;
        }
        encoding::error e;
        bool rewrite = false;
        if (Asn1Walk(p, n, asn1::der, nullptr).run(e, rewrite)) {
            return optional<secret_bytes>(std::move(plain));
        }
        // BER: the lengths of the definite form, the form written into the
        // secret_bytes it is returned in, sized by what the walk found (the
        // headers of DER's form over the contents the input holds)
        std::vector<uint64_t> lengths;
        if (Asn1Walk(p, n, asn1::ber, &lengths).run(e, rewrite)) {
            const size_t length = size_t(lengths[0]);
            secret_bytes out(encoding::detail::asn1_header_size(16, length) + length);
            if (Asn1Walk::write(p, n, lengths, reinterpret_cast<uint8_t*>(out.as_span().data()), e)) {
                return optional<secret_bytes>(std::move(out));
            }
        }
        if (is_one_sequence(plain.as_span())) {
            return optional<secret_bytes>(std::move(plain));
        }
        return nullopt;
    }
}
