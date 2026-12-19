//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// OOXML encryption ([MS-OFFCRYPTO] v20260217, 2.3.4): the compound file of
// EncryptionInfo and EncryptedPackage. Agile encryption read and written
// (2.3.4.10-15: an XML descriptor, a password key encryptor whose hash
// chain makes the keys of the verifier and of the intermediate key, the
// package in segments of 4096 bytes under AES-CBC, an HMAC over the whole
// stream); standard encryption read (2.3.4.5-9: a binary descriptor, SHA-1
// 50 000 rounds, AES-ECB, no integrity). The data spaces' streams (2.1,
// 2.3.4.1-3) written, not needed to read (LibreOffice writes none):
// EncryptionInfo is authoritative (2.3.4.3)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/encoding/compound_file.h>
#include <sgcl/encoding/error.h>
#include <sgcl/io/error.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/writer.h>
#include <sgcl/office/error.h>
#include <sgcl/office/sheets.h>
#include <src/office/detail/package.h>
#include <src/office/detail/package_crypto.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/crypto/cbc.h>
#include <sgcl/crypto/constant_time.h>
#include <sgcl/crypto/hmac.h>
#include <sgcl/crypto/random.h>
#include <sgcl/crypto/secure_zero.h>
#include <sgcl/crypto/sha1.h>
#include <sgcl/crypto/sha256.h>
#include <sgcl/crypto/sha512.h>
#include <sgcl/encoding/base64.h>
#include <sgcl/encoding/xml.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace sgcl::inline v1::office::detail {
    namespace {
        std::atomic<uint64_t> derivations{0};
        std::atomic<uint64_t> rounds{0};

        constexpr std::string_view EncryptionNs = "http://schemas.microsoft.com/office/2006/encryption";
        constexpr std::string_view PasswordUri = "http://schemas.microsoft.com/office/2006/keyEncryptor/password";
        constexpr std::string_view PasswordNs = "http://schemas.microsoft.com/office/2006/keyEncryptor/password";

        // 2.3.4.13 and 2.3.4.14: the blockKeys
        constexpr uint8_t VerifierInputKey[8] = {0xfe, 0xa7, 0xd2, 0x76, 0x3b, 0x4b, 0x9e, 0x79};
        constexpr uint8_t VerifierValueKey[8] = {0xd7, 0xaa, 0x0f, 0x6d, 0x30, 0x61, 0x34, 0x4e};
        constexpr uint8_t KeyValueKey[8] = {0x14, 0x6e, 0x0b, 0xe7, 0xab, 0xac, 0xd0, 0xd6};
        constexpr uint8_t HmacKeyKey[8] = {0x5f, 0xb2, 0xad, 0x01, 0x0c, 0xb9, 0xe1, 0xf6};
        constexpr uint8_t HmacValueKey[8] = {0xa0, 0x67, 0x7f, 0x02, 0xb2, 0x2c, 0x84, 0x33};

        constexpr size_t Segment = 4096;   // 2.3.4.15
        constexpr size_t MaxInfo = size_t(1) << 20;
        constexpr size_t MaxKeyEncryptors = 64;

        error corrupt(std::string_view part, std::string_view words) {
            return make_error(error::reason::corrupt, part, {}, words);
        }

        error unsupported(std::string_view words) {
            return make_error(error::reason::unsupported_encryption, "EncryptionInfo", {}, words);
        }

        SGCL_INLINE_HOT span<const byte> bytes_of(const void* p, size_t n) noexcept {
            return span<const byte>(static_cast<const byte*>(p), n);
        }

        SGCL_INLINE_HOT uint32_t le32(const uint8_t* p) noexcept {
            return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24;
        }

        SGCL_INLINE_HOT void put_le32(uint8_t* p, uint32_t v) noexcept {
            p[0] = uint8_t(v);
            p[1] = uint8_t(v >> 8);
            p[2] = uint8_t(v >> 16);
            p[3] = uint8_t(v >> 24);
        }

        // The password's UTF-16LE form (2.3.4.7, 2.3.4.11: "an array of
        // Unicode characters", little-endian by 1.3.6); the UTF-8 checked before
        crypto::secret_bytes utf16le(const crypto::secret_bytes& utf8) {
            const auto* p = reinterpret_cast<const uint8_t*>(utf8.as_span().data());
            size_t n = utf8.size();
            size_t units = 0;
            for (size_t i = 0; i < n;) {
                uint8_t b = p[i];
                size_t len = b < 0x80 ? 1 : b >= 0xF0 ? 4 : b >= 0xE0 ? 3 : 2;
                units += len == 4 ? 2 : 1;
                i += len;
            }
            crypto::secret_bytes out(units * 2);
            auto* o = reinterpret_cast<uint8_t*>(out.as_span().data());
            size_t k = 0;
            for (size_t i = 0; i < n;) {
                uint8_t b = p[i];
                size_t len = b < 0x80 ? 1 : b >= 0xF0 ? 4 : b >= 0xE0 ? 3 : 2;
                uint32_t c = len == 1 ? b : b & (0x7F >> len);
                for (size_t j = 1; j < len; ++j) {
                    c = (c << 6) | (p[i + j] & 0x3F);
                }
                i += len;
                auto unit = [&](uint32_t u) {
                    o[k++] = uint8_t(u);
                    o[k++] = uint8_t(u >> 8);
                };
                if (c >= 0x10000) {
                    unit(0xD800 + ((c - 0x10000) >> 10));
                    unit(0xDC00 + ((c - 0x10000) & 0x3FF));
                } else {
                    unit(c);
                }
            }
            return out;
        }

        // ---- the hashes of 2.3.4.10's table the module reads

        enum class Hash : uint8_t {
            sha1,
            sha256,
            sha384,
            sha512
        };

        bool hash_of(std::string_view name, Hash& h) noexcept {
            if (name == "SHA-1" || name == "SHA1") {
                h = Hash::sha1;
            } else if (name == "SHA256" || name == "SHA-256") {
                h = Hash::sha256;
            } else if (name == "SHA384" || name == "SHA-384") {
                h = Hash::sha384;
            } else if (name == "SHA512" || name == "SHA-512") {
                h = Hash::sha512;
            } else {
                return false;
            }
            return true;
        }

        template<class F>
        decltype(auto) with_hash(Hash h, F&& f) {
            switch (h) {
                case Hash::sha1: return f(std::type_identity<crypto::sha1>{});
                case Hash::sha256: return f(std::type_identity<crypto::sha256>{});
                case Hash::sha384: return f(std::type_identity<crypto::sha384>{});
                default: return f(std::type_identity<crypto::sha512>{});
            }
        }

        // 2.3.4.11: H0 = H(salt + password), Hn = H(iterator + Hn-1) spin times
        template<class H>
        void hash_chain(span<const byte> salt, span<const byte> password16, uint32_t spin, uint8_t* out) {
            constexpr size_t N = H::digest_size;
            H h;
            h.update(salt);
            h.update(password16);
            auto v = h.value();
            std::memcpy(out, v.data(), N);
            uint8_t block[4 + N];
            for (uint32_t i = 0; i < spin; ++i) {
                put_le32(block, i);
                std::memcpy(block + 4, out, N);
                H r;
                r.update(bytes_of(block, sizeof block));
                auto d = r.value();
                std::memcpy(out, d.data(), N);
                crypto::secure_zero(span<byte>(d.data(), d.size()));
            }
            crypto::secure_zero(span<byte>(reinterpret_cast<byte*>(block), sizeof block));
            crypto::secure_zero(span<byte>(v.data(), v.size()));
            count_key_derivation();
        }

        // 2.3.4.11: Hfinal = H(Hn + blockKey), padded with 0x36 or cut to the key's bytes
        template<class H>
        crypto::secret_bytes final_key(const uint8_t* hn, const uint8_t* block_key, size_t key_bytes) {
            H h;
            h.update(bytes_of(hn, H::digest_size));
            h.update(bytes_of(block_key, 8));
            auto d = h.value();
            crypto::secret_bytes key(key_bytes);
            auto* k = reinterpret_cast<uint8_t*>(key.as_span().data());
            for (size_t i = 0; i < key_bytes; ++i) {
                k[i] = i < d.size() ? uint8_t(d[i]) : 0x36;
            }
            crypto::secure_zero(span<byte>(d.data(), d.size()));
            return key;
        }

        // 2.3.4.12: H(salt + blockKey), or the salt, padded with 0x36 or cut to 16 bytes
        template<class H>
        void iv_of(const std::vector<uint8_t>& salt, const uint8_t* block_key, size_t block_key_size, uint8_t* iv) {
            if (block_key) {
                H h;
                h.update(bytes_of(salt.data(), salt.size()));
                h.update(bytes_of(block_key, block_key_size));
                auto d = h.value();
                for (size_t i = 0; i < 16; ++i) {
                    iv[i] = i < d.size() ? uint8_t(d[i]) : 0x36;
                }
            } else {
                for (size_t i = 0; i < 16; ++i) {
                    iv[i] = i < salt.size() ? salt[i] : 0x36;
                }
            }
        }

        // ---- the agile descriptor (2.3.4.10)

        struct CipherParams {
            uint32_t salt_size = 0, block_size = 0, key_bits = 0, hash_size = 0;
            Hash hash = Hash::sha1;
            std::vector<uint8_t> salt;
        };

        struct Agile {
            CipherParams key_data;
            CipherParams encryptor;
            uint32_t spin = 0;
            std::vector<uint8_t> verifier_input, verifier_value, key_value;
            std::vector<uint8_t> hmac_key, hmac_value;
            bool integrity = false;
        };

        bool decode64(std::string_view text, std::vector<uint8_t>& out) {
            out.resize(encoding::base64::standard.max_decoded_size(text.size()));
            auto n = encoding::base64::standard.decode_to(span<byte>(reinterpret_cast<byte*>(out.data()), out.size()), string_view(text.data(), text.size()));
            if (!n) {
                return false;
            }
            out.resize(*n);
            return true;
        }

        bool number(std::string_view text, uint32_t& v) noexcept {
            if (text.empty() || text.size() > 10) {
                return false;
            }
            uint64_t x = 0;
            for (char c : text) {
                if (c < '0' || c > '9') {
                    return false;
                }
                x = x * 10 + uint64_t(c - '0');
            }
            if (x > UINT32_MAX) {
                return false;
            }
            v = uint32_t(x);
            return true;
        }

        // The attributes of keyData or of a password key encryptor checked as
        // 2.3.4.10 types them and as the module reads them: AES, CBC, a hash
        // of the table, hashSize the hash's, the salt saltSize bytes
        expected<void, error> cipher_params(const encoding::xml::token& t, CipherParams& p) {
            auto attr = [&](std::string_view name) -> const encoding::xml::attr* {
                for (const auto& a : t.attributes()) {
                    if (a.name.as_string_view() == name) {
                        return &a;
                    }
                }
                return nullptr;
            };
            const char* names[] = {"saltSize", "blockSize", "keyBits", "hashSize", "cipherAlgorithm", "cipherChaining", "hashAlgorithm", "saltValue"};
            for (const char* n : names) {
                if (!attr(n)) {
                    return unexpected<error>(corrupt("EncryptionInfo", std::string("an agile descriptor without its ") + n));
                }
            }
            if (!number(attr("saltSize")->value.as_string_view(), p.salt_size) || !number(attr("blockSize")->value.as_string_view(), p.block_size) ||
                !number(attr("keyBits")->value.as_string_view(), p.key_bits) || !number(attr("hashSize")->value.as_string_view(), p.hash_size)) {
                return unexpected<error>(corrupt("EncryptionInfo", "an agile descriptor's size that is no number"));
            }
            if (p.salt_size < 1 || p.salt_size > 65536 || p.hash_size < 1 || p.hash_size > 65536 || p.block_size < 2 || p.block_size > 4096 ||
                (p.block_size & 1) || p.key_bits < 8 || (p.key_bits & 7)) {
                return unexpected<error>(corrupt("EncryptionInfo", "an agile descriptor's size outside 2.3.4.10's types"));
            }
            std::string_view cipher = attr("cipherAlgorithm")->value.as_string_view();
            std::string_view chaining = attr("cipherChaining")->value.as_string_view();
            if (cipher != "AES") {
                return unexpected<error>(unsupported("agile encryption with the cipher " + std::string(cipher.substr(0, 32)) + ", which is not read (AES is)"));
            }
            if (chaining != "ChainingModeCBC") {
                return unexpected<error>(unsupported("agile encryption with " + std::string(chaining.substr(0, 32)) + ", which is not read (ChainingModeCBC is)"));
            }
            if (!hash_of(attr("hashAlgorithm")->value.as_string_view(), p.hash)) {
                return unexpected<error>(
                    unsupported("agile encryption with the hash " + std::string(attr("hashAlgorithm")->value.as_string_view().substr(0, 32)) + ", which is not read (SHA-1, SHA-2 are)"));
            }
            size_t digest = with_hash(p.hash, [](auto h) {
                return decltype(h)::type::digest_size;
            });
            if (p.hash_size != digest || p.block_size != 16 || (p.key_bits != 128 && p.key_bits != 192 && p.key_bits != 256)) {
                return unexpected<error>(corrupt("EncryptionInfo", "an agile descriptor whose hashSize, blockSize or keyBits is not its algorithms'"));
            }
            if (!decode64(attr("saltValue")->value.as_string_view(), p.salt) || p.salt.size() != p.salt_size) {
                return unexpected<error>(corrupt("EncryptionInfo", "an agile salt that is not saltSize bytes of base64"));
            }
            return {};
        }

        expected<Agile, error> parse_agile(const std::vector<uint8_t>& info, const password_limits& l) {
            std::string text(reinterpret_cast<const char*>(info.data()) + 8, info.size() - 8);
            encoding::xml::options o;
            o.max_depth = 8;
            encoding::xml::reader r(string(text), o);
            Agile a;
            bool key_data = false, encryptor = false, root = false;
            size_t encryptors = 0;
            bool in_password = false;
            while (auto t = r.next()) {
                if (t->type() != encoding::xml::token::kind::start_element) {
                    if (t->type() == encoding::xml::token::kind::end_element && t->local_name().as_string_view() == "keyEncryptor") {
                        in_password = false;
                    }
                    continue;
                }
                std::string_view ns = t->namespace_uri().as_string_view(), local = t->local_name().as_string_view();
                if (!root) {
                    if (ns != EncryptionNs || local != "encryption") {
                        return unexpected<error>(corrupt("EncryptionInfo", "an agile descriptor whose root is not encryption"));
                    }
                    root = true;
                    continue;
                }
                if (ns == EncryptionNs && local == "keyData") {
                    if (key_data) {
                        return unexpected<error>(corrupt("EncryptionInfo", "two keyData"));
                    }
                    key_data = true;
                    if (auto c = cipher_params(*t, a.key_data); !c) {
                        return unexpected<error>(c.error());
                    }
                } else if (ns == EncryptionNs && local == "dataIntegrity") {
                    const encoding::xml::attr *k = nullptr, *v = nullptr;
                    for (const auto& at : t->attributes()) {
                        if (at.name.as_string_view() == "encryptedHmacKey") {
                            k = &at;
                        } else if (at.name.as_string_view() == "encryptedHmacValue") {
                            v = &at;
                        }
                    }
                    // rules-lint: ok K6: the descriptor's encrypted HMAC key and value, ciphertext decoded into the fields that hold them
                    if (a.integrity || !k || !v || !decode64(k->value.as_string_view(), a.hmac_key) || !decode64(v->value.as_string_view(), a.hmac_value)) {
                        return unexpected<error>(corrupt("EncryptionInfo", "a dataIntegrity without its two base64 values"));
                    }
                    a.integrity = true;
                } else if (ns == EncryptionNs && local == "keyEncryptor") {
                    if (++encryptors > MaxKeyEncryptors) {
                        return unexpected<error>(make_error(error::reason::limit_exceeded, "EncryptionInfo", {}, "more than 64 key encryptors"));
                    }
                    auto uri = t->attribute(string("uri"));
                    in_password = uri && uri->as_string_view() == PasswordUri;
                } else if (in_password && ns == PasswordNs && local == "encryptedKey") {
                    if (encryptor) {
                        return unexpected<error>(corrupt("EncryptionInfo", "two password key encryptors (2.3.4.10: exactly one)"));
                    }
                    encryptor = true;
                    if (auto c = cipher_params(*t, a.encryptor); !c) {
                        return unexpected<error>(c.error());
                    }
                    const encoding::xml::attr *spin = nullptr, *in = nullptr, *value = nullptr, *key = nullptr;
                    for (const auto& at : t->attributes()) {
                        std::string_view n = at.name.as_string_view();
                        if (n == "spinCount") {
                            spin = &at;
                        } else if (n == "encryptedVerifierHashInput") {
                            in = &at;
                        } else if (n == "encryptedVerifierHashValue") {
                            value = &at;
                        } else if (n == "encryptedKeyValue") {
                            key = &at;
                        }
                    }
                    if (!spin || !in || !value || !key || !number(spin->value.as_string_view(), a.spin) || !decode64(in->value.as_string_view(), a.verifier_input) ||
                        !decode64(value->value.as_string_view(), a.verifier_value) || !decode64(key->value.as_string_view(), a.key_value)) {
                        return unexpected<error>(corrupt("EncryptionInfo", "a password key encryptor without its spin count and three base64 values"));
                    }
                    if (a.spin > l.max_spin_count) {
                        return unexpected<error>(make_error(error::reason::limit_exceeded, "EncryptionInfo", {}, "a spin count past password_limits::max_spin_count"));
                    }
                    if (a.spin > 10'000'000) {
                        return unexpected<error>(corrupt("EncryptionInfo", "a spin count past 2.3.4.10's 10 000 000"));
                    }
                }
            }
            if (r.last_error()) {
                return unexpected<error>(corrupt("EncryptionInfo", std::string("the agile descriptor: ") + std::string(r.last_error()->message().as_string_view())));
            }
            if (!key_data) {
                return unexpected<error>(corrupt("EncryptionInfo", "an agile descriptor without keyData"));
            }
            if (!encryptor) {
                return unexpected<error>(unsupported("agile encryption without a password key encryptor (a certificate's alone is not read)"));
            }
            if (a.encryptor.hash != a.key_data.hash) {
                return unexpected<error>(corrupt("EncryptionInfo", "a key encryptor whose hash is not keyData's (2.3.4.10)"));
            }
            // the encrypted values: whole blocks, at least what each holds
            auto whole = [](const std::vector<uint8_t>& v, size_t need) {
                return v.size() >= need && v.size() % 16 == 0;
            };
            if (!whole(a.verifier_input, a.encryptor.salt_size) || !whole(a.verifier_value, a.encryptor.hash_size) || !whole(a.key_value, a.key_data.key_bits / 8) ||
                (a.integrity && (!whole(a.hmac_key, a.key_data.hash_size) || !whole(a.hmac_value, a.key_data.hash_size)))) {
                return unexpected<error>(corrupt("EncryptionInfo", "an encrypted value of the agile descriptor shorter than what it holds, or not whole blocks"));
            }
            return a;
        }

        // CBC decryption of whole blocks into a buffer of their size
        std::vector<uint8_t> cbc_decrypt(span<const byte> key, const uint8_t* iv, const std::vector<uint8_t>& in) {
            std::vector<uint8_t> out(in.size());
            crypto::aes_cbc c(key, bytes_of(iv, 16));
            c.decrypt_blocks(span<byte>(reinterpret_cast<byte*>(out.data()), out.size()), bytes_of(in.data(), in.size()));
            return out;
        }

        void wipe(std::vector<uint8_t>& v) noexcept {
            crypto::secure_zero(span<byte>(reinterpret_cast<byte*>(v.data()), v.size()));
        }

        // The package of agile encryption: the password checked (2.3.4.13's
        // verifier), the intermediate key, then one pass over the stream
        // decrypting its segments (2.3.4.15) and taking its HMAC (2.3.4.14)
        template<class H>
        expected<vector<byte>, error> agile_decrypt(const Agile& a, const crypto::secret_bytes& password, const io::reader& stream, uint64_t stream_size,
                                                    uint64_t max_package) {
            constexpr size_t N = H::digest_size;
            auto pw16 = utf16le(password);
            uint8_t hn[N];
            hash_chain<H>(bytes_of(a.encryptor.salt.data(), a.encryptor.salt.size()), span<const byte>(pw16), a.spin, hn);
            size_t kb = a.encryptor.key_bits / 8;
            auto k1 = final_key<H>(hn, VerifierInputKey, kb);
            auto k2 = final_key<H>(hn, VerifierValueKey, kb);
            auto k3 = final_key<H>(hn, KeyValueKey, kb);
            crypto::secure_zero(span<byte>(reinterpret_cast<byte*>(hn), N));
            uint8_t iv[16];
            iv_of<H>(a.encryptor.salt, nullptr, 0, iv);
            auto input = cbc_decrypt(span<const byte>(k1), iv, a.verifier_input);
            auto value = cbc_decrypt(span<const byte>(k2), iv, a.verifier_value);
            H vh;
            vh.update(bytes_of(input.data(), a.encryptor.salt_size));
            auto hashed = vh.value();
            bool ok = crypto::constant_time::equal(span<const byte>(hashed.data(), N), bytes_of(value.data(), N));
            wipe(input);
            wipe(value);
            if (!ok) {
                return unexpected<error>(ooxml_wrong_password(a.integrity));
            }
            auto kv = cbc_decrypt(span<const byte>(k3), iv, a.key_value);
            crypto::secret_bytes key(a.key_data.key_bits / 8);
            sgcl::detail::copy_bytes(key.as_span().data(), kv.data(), key.size());
            wipe(kv);
            // the HMAC's key and value (2.3.4.14), under the intermediate key
            optional<crypto::hmac<H>> mac;
            std::vector<uint8_t> expected_mac;
            if (a.integrity) {
                uint8_t iv1[16], iv2[16];
                iv_of<H>(a.key_data.salt, HmacKeyKey, 8, iv1);
                iv_of<H>(a.key_data.salt, HmacValueKey, 8, iv2);
                auto hk = cbc_decrypt(span<const byte>(key), iv1, a.hmac_key);
                mac.emplace(bytes_of(hk.data(), a.key_data.hash_size));
                wipe(hk);
                expected_mac = cbc_decrypt(span<const byte>(key), iv2, a.hmac_value);
                // rules-lint: ok no secret: expected_mac is the HMAC value the file stores (a tag, no key), and resize shrinks it (no new
                // block); the HMAC key is wiped (wipe(hk)) and lives on in mac (crypto::hmac), the package key in key (secret_bytes)
                expected_mac.resize(a.key_data.hash_size);
            }
            // StreamSize (2.3.4.4), believed as far as the stream holds it
            uint8_t head[8];
            size_t got = 0;
            while (got < 8) {
                auto n = stream.read(span<byte>(reinterpret_cast<byte*>(head) + got, 8 - got));
                if (!n || *n == 0) {
                    return unexpected<error>(corrupt("EncryptedPackage", "a stream shorter than its size field"));
                }
                got += *n;
            }
            if (mac) {
                mac->update(bytes_of(head, 8));
            }
            uint64_t size = uint64_t(le32(head)) | uint64_t(le32(head + 4)) << 32;
            // checked before any rounding: a size near 2^64 rounded up would wrap
            if (stream_size < 8 || size > stream_size - 8 || (size + 15) / 16 * 16 > stream_size - 8) {
                return unexpected<error>(corrupt("EncryptedPackage", "a package size past what the stream holds"));
            }
            uint64_t padded = (size + 15) / 16 * 16;
            if (size > max_package) {
                return unexpected<error>(make_error(error::reason::limit_exceeded, "EncryptedPackage", {}, "a package past sheet_read_options::max_part_bytes"));
            }
            vector<byte> out(static_cast<size_t>(size));
            crypto::aes_cbc cipher(key.as_span(), bytes_of(iv, 16));
            uint8_t tail[Segment];
            uint64_t at = 0;
            for (uint32_t segment = 0; at < padded; ++segment) {
                size_t n = size_t(std::min<uint64_t>(Segment, padded - at));
                bool direct = at + n <= size;
                uint8_t* dst = direct ? reinterpret_cast<uint8_t*>(out.data()) + at : tail;
                size_t filled = 0;
                while (filled < n) {
                    auto r = stream.read(span<byte>(reinterpret_cast<byte*>(dst) + filled, n - filled));
                    if (!r || *r == 0) {
                        return unexpected<error>(corrupt("EncryptedPackage", "the stream ends before its package"));
                    }
                    filled += *r;
                }
                if (mac) {
                    mac->update(bytes_of(dst, n));
                }
                uint8_t siv[16];
                uint8_t index[4];
                put_le32(index, segment);
                iv_of<H>(a.key_data.salt, index, 4, siv);
                cipher.reset(bytes_of(siv, 16));
                cipher.decrypt_blocks(span<byte>(reinterpret_cast<byte*>(dst), n), bytes_of(dst, n));
                if (!direct) {
                    sgcl::detail::copy_bytes(reinterpret_cast<uint8_t*>(out.data()) + at, tail, size_t(size - at));
                }
                at += n;
            }
            crypto::secure_zero(span<byte>(reinterpret_cast<byte*>(tail), sizeof tail));
            if (mac) {
                // the rest of the stream as stored is the HMAC's message too
                uint64_t rest = stream_size - 8 - padded;
                while (rest) {
                    auto r = stream.read(span<byte>(reinterpret_cast<byte*>(tail), size_t(std::min<uint64_t>(rest, sizeof tail))));
                    if (!r || *r == 0) {
                        return unexpected<error>(corrupt("EncryptedPackage", "the stream ends before its size"));
                    }
                    mac->update(bytes_of(tail, *r));
                    rest -= *r;
                }
                auto v = mac->value();
                if (!crypto::constant_time::equal(span<const byte>(v.data(), N), bytes_of(expected_mac.data(), N))) {
                    return unexpected<error>(corrupt("EncryptedPackage", "the package's HMAC does not match (2.3.4.14): the data was changed"));
                }
            }
            return out;
        }

        // ---- standard encryption (2.3.4.5-9)

        struct Standard {
            uint32_t key_bytes = 16;
            uint8_t salt[16];
            uint8_t verifier[16];
            uint8_t verifier_hash[32];
        };

        expected<Standard, error> parse_standard(const std::vector<uint8_t>& info) {
            Standard s;
            const uint8_t* p = info.data();
            size_t n = info.size();
            if (n < 12) {
                return unexpected<error>(corrupt("EncryptionInfo", "a standard descriptor shorter than its header"));
            }
            uint32_t flags = le32(p + 4), header_size = le32(p + 8);
            if (header_size < 32 || header_size > n - 12) {
                return unexpected<error>(corrupt("EncryptionInfo", "a header size past the descriptor"));
            }
            const uint8_t* h = p + 12;
            uint32_t hflags = le32(h), alg = le32(h + 8), alg_hash = le32(h + 12), key_size = le32(h + 16);
            if ((flags & 0x10) || (hflags & 0x10)) {
                return unexpected<error>(unsupported("extensible encryption (2.3.4.6), which is not read"));
            }
            if (!(hflags & 0x04) || !(hflags & 0x20)) {
                return unexpected<error>(unsupported("standard encryption without fCryptoAPI and fAES (RC4), which is not read"));
            }
            switch (alg) {
                case 0:
                case 0x660E: s.key_bytes = 16; break;
                case 0x660F: s.key_bytes = 24; break;
                case 0x6610: s.key_bytes = 32; break;
                default: return unexpected<error>(unsupported("standard encryption with an algorithm other than AES"));
            }
            if (alg_hash != 0 && alg_hash != 0x8004) {
                return unexpected<error>(unsupported("standard encryption with a hash other than SHA-1"));
            }
            if (key_size != 0 && key_size != s.key_bytes * 8) {
                return unexpected<error>(corrupt("EncryptionInfo", "a key size that is not the algorithm's"));
            }
            const uint8_t* v = h + header_size;
            size_t left = n - 12 - header_size;
            if (left < 4 + 16 + 16 + 4 + 32) {
                return unexpected<error>(corrupt("EncryptionInfo", "a verifier shorter than 2.3.3's"));
            }
            if (le32(v) != 16 || le32(v + 36) != 20) {
                return unexpected<error>(corrupt("EncryptionInfo", "a verifier whose salt is not 16 bytes or whose hash is not SHA-1's 20"));
            }
            std::memcpy(s.salt, v + 4, 16);
            std::memcpy(s.verifier, v + 20, 16);
            std::memcpy(s.verifier_hash, v + 40, 32);
            return s;
        }

        // 2.3.4.7: SHA-1 50 000 rounds, Hfinal of block 0, X1 and X2 of 0x36 and 0x5C
        crypto::secret_bytes standard_key(const Standard& s, const crypto::secret_bytes& password) {
            auto pw16 = utf16le(password);
            uint8_t hn[20];
            hash_chain<crypto::sha1>(bytes_of(s.salt, 16), span<const byte>(pw16), 50000, hn);
            uint8_t block[4] = {0, 0, 0, 0};
            crypto::sha1 f;
            f.update(bytes_of(hn, 20));
            f.update(bytes_of(block, 4));
            auto hfinal = f.value();
            uint8_t x[64];
            crypto::secret_bytes x3(40);
            auto* o = reinterpret_cast<uint8_t*>(x3.as_span().data());
            for (int round = 0; round < 2; ++round) {
                std::memset(x, round == 0 ? 0x36 : 0x5C, 64);
                for (size_t i = 0; i < 20; ++i) {
                    x[i] ^= uint8_t(hfinal[i]);
                }
                crypto::sha1 xh;
                xh.update(bytes_of(x, 64));
                auto d = xh.value();
                std::memcpy(o + 20 * round, d.data(), 20);
                crypto::secure_zero(span<byte>(d.data(), d.size()));
            }
            crypto::secure_zero(span<byte>(reinterpret_cast<byte*>(x), sizeof x));
            crypto::secure_zero(span<byte>(reinterpret_cast<byte*>(hn), sizeof hn));
            crypto::secure_zero(span<byte>(hfinal.data(), hfinal.size()));
            crypto::secret_bytes key(s.key_bytes);
            sgcl::detail::copy_bytes(key.as_span().data(), o, s.key_bytes);
            return key;
        }

        // AES-ECB decryption of whole blocks (2.3.4.7: "MUST use ECB mode")
        // through CBC's eight-block path: CBC gives D(Ci) ^ Ci-1, so the
        // block before is XORed back; in is kept
        void ecb_decrypt(crypto::aes_cbc& c, uint8_t* out, const uint8_t* in, size_t n) {
            static const uint8_t Zero[16] = {};
            c.reset(bytes_of(Zero, 16));
            c.decrypt_blocks(span<byte>(reinterpret_cast<byte*>(out), n), bytes_of(in, n));
            for (size_t i = 16; i < n; ++i) {
                out[i] ^= in[i - 16];
            }
        }

        expected<vector<byte>, error> standard_decrypt(const Standard& s, const crypto::secret_bytes& password, const io::reader& stream, uint64_t stream_size,
                                                       uint64_t max_package) {
            auto key = standard_key(s, password);
            static const uint8_t Zero[16] = {};
            crypto::aes_cbc c(key.as_span(), bytes_of(Zero, 16));
            uint8_t plain[48];
            uint8_t cipher[48];
            std::memcpy(cipher, s.verifier, 16);
            std::memcpy(cipher + 16, s.verifier_hash, 32);
            ecb_decrypt(c, plain, cipher, 16);
            ecb_decrypt(c, plain + 16, cipher + 16, 32);
            crypto::sha1 vh;
            vh.update(bytes_of(plain, 16));
            auto d = vh.value();
            bool ok = crypto::constant_time::equal(span<const byte>(d.data(), 20), bytes_of(plain + 16, 20));
            crypto::secure_zero(span<byte>(reinterpret_cast<byte*>(plain), sizeof plain));
            if (!ok) {
                return unexpected<error>(ooxml_wrong_password(false));   // standard encryption has no HMAC
            }
            uint8_t head[8];
            size_t got = 0;
            while (got < 8) {
                auto n = stream.read(span<byte>(reinterpret_cast<byte*>(head) + got, 8 - got));
                if (!n || *n == 0) {
                    return unexpected<error>(corrupt("EncryptedPackage", "a stream shorter than its size field"));
                }
                got += *n;
            }
            uint64_t size = uint64_t(le32(head)) | uint64_t(le32(head + 4)) << 32;
            // checked before any rounding: a size near 2^64 rounded up would wrap
            if (stream_size < 8 || size > stream_size - 8 || (size + 15) / 16 * 16 > stream_size - 8) {
                return unexpected<error>(corrupt("EncryptedPackage", "a package size past what the stream holds"));
            }
            uint64_t padded = (size + 15) / 16 * 16;
            if (size > max_package) {
                return unexpected<error>(make_error(error::reason::limit_exceeded, "EncryptedPackage", {}, "a package past sheet_read_options::max_part_bytes"));
            }
            vector<byte> out(static_cast<size_t>(size));
            std::vector<uint8_t> chunk(size_t(64) << 10), dec(size_t(64) << 10);
            uint64_t at = 0;
            while (at < padded) {
                size_t n = size_t(std::min<uint64_t>(chunk.size(), padded - at));
                size_t filled = 0;
                while (filled < n) {
                    auto r = stream.read(span<byte>(reinterpret_cast<byte*>(chunk.data()) + filled, n - filled));
                    if (!r || *r == 0) {
                        return unexpected<error>(corrupt("EncryptedPackage", "the stream ends before its package"));
                    }
                    filled += *r;
                }
                ecb_decrypt(c, dec.data(), chunk.data(), n);
                sgcl::detail::copy_bytes(reinterpret_cast<uint8_t*>(out.data()) + at, dec.data(), size_t(std::min<uint64_t>(n, size - at)));
                at += n;
            }
            wipe(dec);
            return out;
        }

        // ---- writing: the data spaces (2.1.5-2.1.9, 2.3.4.1-3)

        void put_unicode_lp(std::vector<uint8_t>& o, std::u16string_view s) {
            uint8_t len[4];
            put_le32(len, uint32_t(s.size() * 2));
            o.insert(o.end(), len, len + 4);
            for (char16_t c : s) {
                o.push_back(uint8_t(c));
                o.push_back(uint8_t(c >> 8));
            }
            while (o.size() % 4) {
                o.push_back(0);
            }
        }

        void put32(std::vector<uint8_t>& o, uint32_t v) {
            uint8_t b[4];
            put_le32(b, v);
            o.insert(o.end(), b, b + 4);
        }

        vector<byte> to_vector(const std::vector<uint8_t>& v) {
            vector<byte> out(v.size());
            if (!v.empty()) {
                sgcl::detail::copy_bytes(out.data(), v.data(), v.size());
            }
            return out;
        }

        expected<void, error> add_data_spaces(encoding::compound_file_writer& w) {
            std::vector<uint8_t> version;
            put_unicode_lp(version, u"Microsoft.Container.DataSpaces");
            put32(version, 1);   // reader 1.0
            put32(version, 1);   // updater 1.0
            put32(version, 1);   // writer 1.0
            std::vector<uint8_t> entry;
            put32(entry, 1);   // one reference component
            put32(entry, 0);   // a stream
            put_unicode_lp(entry, u"EncryptedPackage");
            put_unicode_lp(entry, u"StrongEncryptionDataSpace");
            std::vector<uint8_t> map;
            put32(map, 8);
            put32(map, 1);
            put32(map, uint32_t(entry.size() + 4));
            map.insert(map.end(), entry.begin(), entry.end());
            std::vector<uint8_t> definition;
            put32(definition, 8);
            put32(definition, 1);
            put_unicode_lp(definition, u"StrongEncryptionTransform");
            std::vector<uint8_t> primary;
            std::vector<uint8_t> id;
            put_unicode_lp(id, u"{FF9A3F03-56EF-4613-BDD5-5A41C1D07246}");
            put32(primary, uint32_t(8 + id.size()));   // TransformLength: the bytes before TransformName
            put32(primary, 1);                         // TransformType
            primary.insert(primary.end(), id.begin(), id.end());
            put_unicode_lp(primary, u"Microsoft.Container.EncryptionTransform");
            put32(primary, 1);
            put32(primary, 1);
            put32(primary, 1);
            // EncryptionTransformInfo (2.1.9): agile's EncryptionName a null string (2.3.4.3)
            put32(primary, 0);
            put32(primary, 0);
            put32(primary, 0);
            put32(primary, 4);
            const std::pair<const char*, std::vector<uint8_t>*> streams[] = {
                {"\x06" "DataSpaces/Version", &version},
                {"\x06" "DataSpaces/DataSpaceMap", &map},
                {"\x06" "DataSpaces/DataSpaceInfo/StrongEncryptionDataSpace", &definition},
                {"\x06" "DataSpaces/TransformInfo/StrongEncryptionTransform/\x06" "Primary", &primary},
            };
            for (auto& [path, data] : streams) {
                if (auto r = w.add_stream(string(path), to_vector(*data)); !r) {
                    return unexpected<error>(make_error(error::reason::io, path, {}, r.error().message().as_string_view()));
                }
            }
            return {};
        }

        std::string base64_of(const uint8_t* p, size_t n) {
            return std::string(encoding::base64::standard.encode(bytes_of(p, n)).as_string_view());
        }
    }

    // ---- shared

    uint64_t key_derivations() noexcept {
        return derivations.load(std::memory_order_relaxed);
    }

    void count_key_derivation() noexcept {
        derivations.fetch_add(1, std::memory_order_relaxed);
    }

    uint64_t pbkdf2_rounds() noexcept {
        return rounds.load(std::memory_order_relaxed);
    }

    void count_pbkdf2_rounds(uint64_t n) noexcept {
        rounds.fetch_add(n, std::memory_order_relaxed);
    }

    expected<crypto::secret_bytes, error> checked_password(span<const byte> utf8, bool writing) {
        const auto* p = reinterpret_cast<const uint8_t*>(utf8.data());
        size_t n = utf8.size(), points = 0;
        for (size_t i = 0; i < n;) {
            uint8_t b = p[i];
            size_t len = b < 0x80 ? 1 : b >= 0xF0 ? 4 : b >= 0xE0 ? 3 : b >= 0xC2 ? 2 : 0;
            bool ok = len != 0 && b <= 0xF4 && i + len <= n;
            uint32_t c = len == 1 ? b : b & (0x7F >> len);
            for (size_t j = 1; ok && j < len; ++j) {
                ok = (p[i + j] & 0xC0) == 0x80;
                c = (c << 6) | (p[i + j] & 0x3F);
            }
            ok = ok && !(len == 3 && c < 0x800) && !(len == 4 && (c < 0x10000 || c > 0x10FFFF)) && !(c >= 0xD800 && c <= 0xDFFF) && c != 0;
            if (!ok) {
                return unexpected<error>(make_error(error::reason::invalid_argument, {}, {}, "a password that is not UTF-8 (or holds NUL)"));
            }
            ++points;
            i += len;
        }
        if (points > 255) {
            return unexpected<error>(make_error(error::reason::invalid_argument, {}, {}, "a password past 255 characters ([MS-OFFCRYPTO] 4.1.3.1)"));
        }
        if (writing && points == 0) {
            return unexpected<error>(make_error(error::reason::invalid_argument, {}, {}, "an empty password"));
        }
        crypto::secret_bytes out(n);
        if (n) {
            sgcl::detail::copy_bytes(out.as_span().data(), utf8.data(), n);
        }
        return out;
    }

    expected<size_t, io::error> VectorSink::write(span<const byte> b) {
        size_t at = data.size();
        data.resize(at + b.size());
        if (b.size()) {
            sgcl::detail::copy_bytes(data.data() + at, b.data(), b.size());
        }
        return b.size();
    }

    // ---- reading

    bool ooxml_encrypted(const encoding::compound_file& f) {
        auto e = f.find(string("EncryptionInfo"));
        return e && !e->storage;
    }

    error ooxml_wrong_password(bool authenticated) {
        return make_error(error::reason::wrong_password, "EncryptionInfo", {},
                          authenticated ? "the password does not open the package" : "the password does not open the package (or the package is damaged)");
    }

    expected<vector<byte>, error> ooxml_decrypt(const encoding::compound_file& f, const crypto::secret_bytes* password, const password_limits& l,
                                                uint64_t max_package, bool* authenticated) {
        if (authenticated) {
            *authenticated = false;
        }
        auto info_entry = f.find(string("EncryptionInfo"));
        auto package_entry = f.find(string("EncryptedPackage"));
        if (!info_entry || info_entry->storage) {
            return unexpected<error>(make_error(error::reason::unsupported, {}, {}, "a CFB container without EncryptionInfo: a legacy binary file, which is not read"));
        }
        if (info_entry->size > MaxInfo) {
            return unexpected<error>(make_error(error::reason::limit_exceeded, "EncryptionInfo", {}, "an EncryptionInfo past 1 MiB"));
        }
        if (auto irm = f.find(string("\x06" "DataSpaces/TransformInfo/DRMEncryptedTransform"))) {
            return unexpected<error>(unsupported("rights management (IRM, 2.2), which is not read"));
        }
        auto info_bytes = f.stream(string("EncryptionInfo"));
        if (!info_bytes) {
            return unexpected<error>(corrupt("EncryptionInfo", info_bytes.error().message().as_string_view()));
        }
        std::vector<uint8_t> info(info_bytes->size());
        if (!info.empty()) {
            sgcl::detail::copy_bytes(info.data(), info_bytes->data(), info.size());
        }
        if (info.size() < 8) {
            return unexpected<error>(corrupt("EncryptionInfo", "shorter than its version"));
        }
        if (!package_entry || package_entry->storage) {
            return unexpected<error>(corrupt({}, "an EncryptionInfo without an EncryptedPackage"));
        }
        uint16_t major = uint16_t(info[0] | info[1] << 8), minor = uint16_t(info[2] | info[3] << 8);
        bool agile = major == 4 && minor == 4;
        bool standard = (major == 2 || major == 3 || major == 4) && minor == 2;
        if (major >= 3 && major <= 4 && minor == 3) {
            return unexpected<error>(unsupported("extensible encryption (2.3.4.6), which is not read"));
        }
        if (!agile && !standard) {
            return unexpected<error>(unsupported("an EncryptionInfo of version " + std::to_string(major) + "." + std::to_string(minor) + ", which is not read"));
        }
        optional<Agile> a;
        optional<Standard> s;
        if (agile) {
            if (le32(info.data() + 4) != 0x40) {
                return unexpected<error>(corrupt("EncryptionInfo", "an agile descriptor whose reserved field is not 0x40"));
            }
            auto p = parse_agile(info, l);
            if (!p) {
                return unexpected<error>(p.error());
            }
            a = std::move(*p);
        } else {
            auto p = parse_standard(info);
            if (!p) {
                return unexpected<error>(p.error());
            }
            // the call's one hash chain: standard's 50 000 rounds (2.3.4.7) against the same limit
            if (50000 > l.max_spin_count) {
                return unexpected<error>(make_error(error::reason::limit_exceeded, "EncryptionInfo", {}, "standard encryption's 50 000 rounds past password_limits::max_spin_count"));
            }
            s = *p;
        }
        // the kinds nothing authenticates, refused on request where the
        // description tells them, before any key work (DESIGN 1062): standard
        // encryption, agile without dataIntegrity (which the description
        // itself does not protect: a stripped one is refused so)
        if (l.refuse_unauthenticated && (s || !a->integrity)) {
            return unexpected<error>(unsupported(s ? "standard encryption: nothing authenticates the decrypted bytes (refuse_unauthenticated)"
                                                   : "agile encryption without dataIntegrity: nothing authenticates the decrypted bytes (refuse_unauthenticated)"));
        }
        if (!password) {
            return unexpected<error>(make_error(error::reason::password_required, "EncryptionInfo", {}, "an encrypted package: a password is required"));
        }
        auto stream = f.open_stream(string("EncryptedPackage"));
        if (!stream) {
            return unexpected<error>(corrupt("EncryptedPackage", stream.error().message().as_string_view()));
        }
        if (a) {
            auto r = with_hash(a->key_data.hash, [&](auto h) {
                return agile_decrypt<typename decltype(h)::type>(*a, *password, *stream, package_entry->size, max_package);
            });
            if (r && authenticated) {
                *authenticated = a->integrity;   // the HMAC checked before the package came back
            }
            return r;
        }
        return standard_decrypt(*s, *password, *stream, package_entry->size, max_package);
    }

    // ---- writing (agile: AES-256-CBC, SHA-512, salts of 16 bytes, 2.3.4.13-15)

    struct AgileKeys {
        crypto::secret_bytes intermediate;   // 32 bytes
        crypto::secret_bytes hmac_key;       // 64 bytes
        std::vector<uint8_t> key_salt;       // keyData's
        std::string encrypted_hmac_key;      // base64
        std::string encryptor;               // the keyEncryptors element
    };

    void AgileKeysDeleter::operator()(AgileKeys* k) const noexcept {
        delete k;
    }

    AgileKeysPtr agile_keys(const crypto::secret_bytes& password, uint32_t spin) {
        using H = crypto::sha512;
        AgileKeysPtr k(new AgileKeys);
        k->intermediate = crypto::random::secret(32);
        k->hmac_key = crypto::random::secret(64);
        k->key_salt.resize(16);
        crypto::random::fill(span<byte>(reinterpret_cast<byte*>(k->key_salt.data()), 16));
        std::vector<uint8_t> salt(16);
        crypto::random::fill(span<byte>(reinterpret_cast<byte*>(salt.data()), 16));
        auto pw16 = utf16le(password);
        uint8_t hn[64];
        hash_chain<H>(bytes_of(salt.data(), 16), span<const byte>(pw16), spin, hn);
        auto k1 = final_key<H>(hn, VerifierInputKey, 32);
        auto k2 = final_key<H>(hn, VerifierValueKey, 32);
        auto k3 = final_key<H>(hn, KeyValueKey, 32);
        crypto::secure_zero(span<byte>(reinterpret_cast<byte*>(hn), sizeof hn));
        uint8_t iv[16];
        iv_of<H>(salt, nullptr, 0, iv);
        auto encrypt = [&](const crypto::secret_bytes& key, const uint8_t* iv16, const uint8_t* data, size_t n) {
            std::vector<uint8_t> out((n + 15) / 16 * 16, 0);
            sgcl::detail::copy_bytes(out.data(), data, n);
            crypto::aes_cbc c(key.as_span(), bytes_of(iv16, 16));
            c.encrypt_blocks(span<byte>(reinterpret_cast<byte*>(out.data()), out.size()), bytes_of(out.data(), out.size()));
            return out;
        };
        uint8_t verifier[16];
        crypto::random::fill(span<byte>(reinterpret_cast<byte*>(verifier), 16));
        H vh;
        vh.update(bytes_of(verifier, 16));
        auto vhash = vh.value();
        auto in = encrypt(k1, iv, verifier, 16);
        auto value = encrypt(k2, iv, reinterpret_cast<const uint8_t*>(vhash.data()), 64);
        auto key = encrypt(k3, iv, reinterpret_cast<const uint8_t*>(k->intermediate.as_span().data()), 32);
        uint8_t hiv[16];
        iv_of<H>(k->key_salt, HmacKeyKey, 8, hiv);
        auto hk = encrypt(k->intermediate, hiv, reinterpret_cast<const uint8_t*>(k->hmac_key.as_span().data()), 64);
        // rules-lint: ok K6: the encrypted HMAC key, ciphertext
        k->encrypted_hmac_key = base64_of(hk.data(), hk.size());
        std::string params = "saltSize=\"16\" blockSize=\"16\" keyBits=\"256\" hashSize=\"64\" cipherAlgorithm=\"AES\" cipherChaining=\"ChainingModeCBC\" hashAlgorithm=\"SHA512\" ";
        k->encryptor = "<keyEncryptors><keyEncryptor uri=\"http://schemas.microsoft.com/office/2006/keyEncryptor/password\"><p:encryptedKey spinCount=\"" +
                       // rules-lint: ok K6: salt and encrypted values, public in the descriptor
                       std::to_string(spin) + "\" " + params + "saltValue=\"" + base64_of(salt.data(), 16) + "\" encryptedVerifierHashInput=\"" + base64_of(in.data(), in.size()) +
                       // rules-lint: ok K6: salt and encrypted values, public in the descriptor
                       "\" encryptedVerifierHashValue=\"" + base64_of(value.data(), value.size()) + "\" encryptedKeyValue=\"" + base64_of(key.data(), key.size()) +
                       "\"/></keyEncryptor></keyEncryptors>";
        crypto::secure_zero(span<byte>(reinterpret_cast<byte*>(verifier), 16));
        wipe(key);
        wipe(hk);
        return k;
    }

    namespace {
        // The package encrypted in place, its HMAC, the compound file's streams
        expected<encoding::compound_file_writer, error> agile_file(const AgileKeys& k, vector<byte>&& framed, uint64_t package_size) {
            using H = crypto::sha512;
            uint64_t padded = (package_size + 15) / 16 * 16;
            framed.resize(size_t(8 + padded));   // the padding: zeros (2.3.4.15: any bytes)
            auto* p = reinterpret_cast<uint8_t*>(framed.data());
            put_le32(p, uint32_t(package_size));
            put_le32(p + 4, uint32_t(package_size >> 32));
            static const uint8_t Zero[16] = {};
            crypto::aes_cbc c(k.intermediate.as_span(), bytes_of(Zero, 16));
            uint32_t segment = 0;
            for (uint64_t at = 0; at < padded; at += Segment, ++segment) {
                size_t n = size_t(std::min<uint64_t>(Segment, padded - at));
                uint8_t index[4], iv[16];
                put_le32(index, segment);
                iv_of<H>(k.key_salt, index, 4, iv);
                c.reset(bytes_of(iv, 16));
                uint8_t* seg = p + 8 + at;
                c.encrypt_blocks(span<byte>(reinterpret_cast<byte*>(seg), n), bytes_of(seg, n));
            }
            crypto::hmac<H> mac(k.hmac_key.as_span());
            mac.update(bytes_of(p, framed.size()));
            auto v = mac.value();
            uint8_t hiv[16];
            iv_of<H>(k.key_salt, HmacValueKey, 8, hiv);
            std::vector<uint8_t> hv(64);
            std::memcpy(hv.data(), v.data(), 64);
            crypto::aes_cbc hc(k.intermediate.as_span(), bytes_of(hiv, 16));
            hc.encrypt_blocks(span<byte>(reinterpret_cast<byte*>(hv.data()), 64), bytes_of(hv.data(), 64));
            std::string xml = "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\r\n"
                              "<encryption xmlns=\"http://schemas.microsoft.com/office/2006/encryption\" xmlns:p=\"http://schemas.microsoft.com/office/2006/keyEncryptor/password\""
                              " xmlns:c=\"http://schemas.microsoft.com/office/2006/keyEncryptor/certificate\"><keyData saltSize=\"16\" blockSize=\"16\" keyBits=\"256\" hashSize=\"64\""
                              " cipherAlgorithm=\"AES\" cipherChaining=\"ChainingModeCBC\" hashAlgorithm=\"SHA512\" saltValue=\"";
            xml += base64_of(k.key_salt.data(), 16);
            // rules-lint: ok K6: salt and the encrypted HMAC value, public in the descriptor
            xml += "\"/><dataIntegrity encryptedHmacKey=\"" + k.encrypted_hmac_key + "\" encryptedHmacValue=\"" + base64_of(hv.data(), 64) + "\"/>";
            // rules-lint: ok no secret: xml takes the descriptor's public fields and ciphertext (salt, the encrypted HMAC key and value,
            // the encrypted key); the intermediate key and the HMAC key stay in k.intermediate and k.hmac_key (secret_bytes)
            xml += k.encryptor;
            xml += "</encryption>";
            vector<byte> info(8 + xml.size());
            auto* q = reinterpret_cast<uint8_t*>(info.data());
            q[0] = 4;
            q[1] = 0;
            q[2] = 4;
            q[3] = 0;
            put_le32(q + 4, 0x40);
            sgcl::detail::copy_bytes(q + 8, xml.data(), xml.size());
            encoding::compound_file_writer w;
            if (auto r = add_data_spaces(w); !r) {
                return unexpected<error>(r.error());
            }
            if (auto r = w.add_stream(string("EncryptionInfo"), std::move(info)); !r) {
                return unexpected<error>(make_error(error::reason::io, "EncryptionInfo", {}, r.error().message().as_string_view()));
            }
            if (auto r = w.add_stream(string("EncryptedPackage"), std::move(framed)); !r) {
                return unexpected<error>(make_error(error::reason::io, "EncryptedPackage", {}, r.error().message().as_string_view()));
            }
            return w;
        }

        error write_error(const encoding::error& e) {
            if (e.code() == encoding::errc::limit_exceeded) {
                return make_error(error::reason::limit_exceeded, "EncryptedPackage", {}, "an encrypted package of 2 GB or more (a compound file of version 3)");
            }
            return make_error(error::reason::io, {}, {}, e.message().as_string_view());
        }
    }

    expected<void, error> agile_write(const AgileKeys& k, vector<byte>&& framed, uint64_t package_size, const io::writer& out) {
        auto w = agile_file(k, std::move(framed), package_size);
        if (!w) {
            return unexpected<error>(w.error());
        }
        if (auto r = w->write(out); !r) {
            return unexpected<error>(write_error(r.error()));
        }
        return {};
    }

    expected<vector<byte>, error> agile_bytes(const AgileKeys& k, vector<byte>&& framed, uint64_t package_size) {
        auto w = agile_file(k, std::move(framed), package_size);
        if (!w) {
            return unexpected<error>(w.error());
        }
        auto b = w->to_bytes();
        if (!b) {
            return unexpected<error>(write_error(b.error()));
        }
        return std::move(*b);
    }
}
