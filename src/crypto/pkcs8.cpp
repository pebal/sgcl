//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/crypto/pkcs8.h and of the password-taking readers of
// sgcl/crypto/detail/key_pem.h
#include <sgcl/core/aliases.h>
#include <sgcl/core/array.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/detail/key_pem.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/pkcs8.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/encoding/asn1.h>
#include <src/crypto/detail/owned_bytes.h>
#include <src/crypto/detail/key_pem_block.h>
#include <src/crypto/detail/pbe.h>
#include <src/crypto/detail/secret_digest.h>
#include <sgcl/crypto/md5.h>
#include <sgcl/crypto/secure_zero.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/encoding/base64.h>

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <new>
#include <string>
#include <string_view>
#include <utility>

namespace sgcl::inline v1::crypto {
    namespace detail {
        namespace {
            constexpr std::string_view Wrong = "the key does not decrypt (a wrong password?)";

            pbe::Limits limits_of(const pkcs8::options& o, std::string_view who) noexcept {
                pbe::Limits l;
                l.each = o.max_iterations;
                l.left = UINT64_MAX;
                l.max_memory = o.max_memory;
                l.who = who;
                l.wrong = Wrong;
                l.each_name = "max_iterations";
                l.left_name = "max_iterations";
                return l;
            }

            expected<secret_bytes, error> decrypt_epki(const slice<const byte>& der, span<const byte> password, const pkcs8::options& o,
                                                       std::string_view who) {
                using encoding::asn1;
                auto r = asn1::parse(der, asn1::ber);
                if (!r || !r->is(asn1::type::sequence) || r->size() != 2 || !(*r)[1].is(asn1::type::octet_string)) {
                    return unexpected(error(errc::malformed, string(std::string(who) + "an EncryptedPrivateKeyInfo that does not read")));
                }
                const asn1 alg = (*r)[0];
                const auto ct = *(*r)[1].as_bytes();
                auto l = limits_of(o, who);
                // the PrivateKeyInfo as DER, its BER written in the definite
                // form (pbe::key_sequence)
                auto plain = pbe::decrypt(alg, ct, password, l);
                if (plain) {
                    if (auto key = pbe::key_sequence(std::move(*plain))) {
                        return std::move(*key);
                    }
                }
                // an empty password under a PBE of PKCS #12 whose first form
                // gave a padding that reads by chance: the other form
                const bool pkcs12_pbe = alg.size() >= 1 && alg[0].as_oid() && alg[0].as_oid()->starts_with(pbe::pkcs12_pbe);
                if (password.empty() && pkcs12_pbe && plain) {
                    l.empty_form = 2;
                    plain = pbe::decrypt(alg, ct, password, l);
                    if (plain) {
                        if (auto key = pbe::key_sequence(std::move(*plain))) {
                            return std::move(*key);
                        }
                    }
                }
                if (!plain) {
                    return unexpected(plain.error());
                }
                // the padding read, the plaintext is not one SEQUENCE: a
                // damaged key, or one wrong password in about 256 whose padding
                // read by chance; no MAC tells them apart, so the padding's own
                // answer (RULES 14.32)
                return unexpected(l.authentication());
            }

            // The base64 of a block's body, whatever lines and spaces are in it
            expected<vector<byte>, error> base64_of(std::string_view b, std::string_view prefix) {
                const auto& codec = encoding::base64::standard.lenient();
                vector<byte> out(codec.max_decoded_size(b.size()));
                auto n = codec.decode_to(span<byte>(out.data(), out.size()), string_view(b.data(), b.size()));
                if (!n) {
                    return unexpected(key_pem_error(errc::malformed, prefix, "PEM: the base64 of the key does not decode"));
                }
                out.resize(*n);
                return out;
            }

            bool same_ci(std::string_view a, std::string_view b) noexcept {
                if (a.size() != b.size()) {
                    return false;
                }
                for (size_t i = 0; i < a.size(); ++i) {
                    if (std::toupper(static_cast<unsigned char>(a[i])) != std::toupper(static_cast<unsigned char>(b[i]))) {
                        return false;
                    }
                }
                return true;
            }

            std::string_view trim(std::string_view s) noexcept {
                while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r')) {
                    s.remove_prefix(1);
                }
                while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) {
                    s.remove_suffix(1);
                }
                return s;
            }

            // OpenSSL's traditional encryption (RFC 1421 headers): the
            // headers read, the key by EVP_BytesToKey (MD5, one round, the
            // salt the IV's first 8 bytes), the DER decrypted
            expected<secret_bytes, error> decrypt_traditional(std::string_view body, span<const byte> password, std::string_view prefix) {
                std::string_view proc, dek;
                size_t at = 0;
                bool blank = false;
                while (at < body.size()) {
                    size_t nl = body.find('\n', at);
                    if (nl == std::string_view::npos) {
                        nl = body.size();
                    }
                    const std::string_view line = trim(body.substr(at, nl - at));
                    at = nl + 1;
                    if (line.empty()) {
                        if (!proc.empty() || !dek.empty()) {
                            blank = true;
                            break;
                        }
                        continue;
                    }
                    const size_t colon = line.find(':');
                    if (colon == std::string_view::npos) {
                        return unexpected(key_pem_error(errc::malformed, prefix, "PEM: RFC 1421 headers without the blank line after them"));
                    }
                    const std::string_view name = trim(line.substr(0, colon)), value = trim(line.substr(colon + 1));
                    if (same_ci(name, "Proc-Type")) {
                        proc = value;
                    } else if (same_ci(name, "DEK-Info")) {
                        dek = value;
                    }
                }
                if (!blank || !same_ci(proc, "4,ENCRYPTED") || dek.empty()) {
                    return unexpected(key_pem_error(errc::malformed, prefix, "PEM: RFC 1421 headers that are not Proc-Type 4,ENCRYPTED and DEK-Info"));
                }
                const size_t comma = dek.find(',');
                if (comma == std::string_view::npos) {
                    return unexpected(key_pem_error(errc::malformed, prefix, "PEM: a DEK-Info without its IV"));
                }
                const std::string_view alg = trim(dek.substr(0, comma)), hex = trim(dek.substr(comma + 1));
                pbe::Cipher c;
                size_t key_size = 0, iv_size = 0;
                if (same_ci(alg, "AES-128-CBC") || same_ci(alg, "AES-192-CBC") || same_ci(alg, "AES-256-CBC")) {
                    c = pbe::Cipher::aes;
                    key_size = alg[5] == '2' ? 16 : alg[5] == '9' ? 24 : 32;
                    iv_size = 16;
                } else if (same_ci(alg, "DES-EDE3-CBC")) {
                    c = pbe::Cipher::des3;
                    key_size = 24;
                    iv_size = 8;
                } else if (same_ci(alg, "DES-CBC")) {
                    c = pbe::Cipher::des;
                    key_size = 8;
                    iv_size = 8;
                } else {
                    std::string m = "PEM: a DEK-Info cipher the module does not read: ";
                    m.append(alg.substr(0, 32));
                    return unexpected(key_pem_error(errc::unsupported, prefix, m.c_str()));
                }
                if (hex.size() != 2 * iv_size) {
                    return unexpected(key_pem_error(errc::malformed, prefix, "PEM: a DEK-Info IV of another length than the cipher's"));
                }
                uint8_t iv[16];
                for (size_t i = 0; i < iv_size; ++i) {
                    auto nib = [](char ch) -> int {
                        return ch >= '0' && ch <= '9' ? ch - '0' : ch >= 'a' && ch <= 'f' ? ch - 'a' + 10 : ch >= 'A' && ch <= 'F' ? ch - 'A' + 10 : -1;
                    };
                    const int h = nib(hex[2 * i]), lo = nib(hex[2 * i + 1]);
                    if (h < 0 || lo < 0) {
                        return unexpected(key_pem_error(errc::malformed, prefix, "PEM: a DEK-Info IV that is not hex"));
                    }
                    iv[i] = uint8_t(h << 4 | lo);
                }
                auto ct = base64_of(body.substr(at), prefix);
                if (!ct) {
                    return unexpected(ct.error());
                }
                // EVP_BytesToKey: D_i = MD5(D_{i-1} || password || salt)
                secret_bytes key(key_size);
                auto* k = reinterpret_cast<uint8_t*>(key.as_span().data());
                const span<const byte> salt(reinterpret_cast<const byte*>(iv), 8);
                array<byte, 16> d{};
                for (size_t done = 0; done < key_size;) {
                    // the password in the hasher's buffer: finished in place
                    // and zeroed (DESIGN 1484)
                    crypto::md5 h;
                    if (done > 0) {
                        h.update(span<const byte>(d.data(), d.size()));
                    }
                    h.update(password);
                    h.update(salt);
                    crypto::detail::finish_secret(h, reinterpret_cast<unsigned char*>(d.data()));
                    const size_t take = key_size - done < 16 ? key_size - done : 16;
                    sgcl::detail::copy_bytes(k + done, d.data(), take);
                    done += take;
                }
                secure_zero(d.data(), d.size());
                pbe::Limits l;
                l.who = prefix;
                l.wrong = Wrong;
                auto plain = pbe::cbc_decrypt(c, key.as_span(), span<const byte>(reinterpret_cast<const byte*>(iv), iv_size), 0,
                                              span<const byte>(ct->data(), ct->size()), l);
                if (!plain) {
                    return unexpected(plain.error().code() == errc::malformed ? key_pem_error(errc::malformed, prefix, "PEM: a ciphertext of no whole blocks")
                                                                               : plain.error());
                }
                if (auto k = pbe::key_sequence(std::move(*plain))) {
                    return std::move(*k);
                }
                // not one SEQUENCE: the padding's own answer (RULES 14.32)
                return unexpected(l.authentication());
            }
        }

        error wrong_password_error(std::string_view prefix) noexcept {
            return key_pem_error(errc::authentication, prefix, Wrong.data());
        }

        expected<secret_bytes, error> decrypt_key_der(span<const byte> encrypted_der, span<const byte> password, const pkcs8::options& o,
                                                      std::string_view prefix) noexcept {
            return decrypt_key_der(owned_bytes(encrypted_der), password, o, prefix);
        }

        expected<secret_bytes, error> decrypt_key_der(const slice<const byte>& encrypted_der, span<const byte> password, const pkcs8::options& o,
                                                      std::string_view prefix) noexcept {
            try {
                return decrypt_epki(encrypted_der, password, o, prefix);
            } catch (const std::bad_alloc&) {
                throw;
            } catch (...) {
                return unexpected(key_pem_error(errc::malformed, prefix, "an EncryptedPrivateKeyInfo that does not read"));
            }
        }

        expected<KeyPem, error> read_key_pem(span<const byte> text, span<const byte> password, const pkcs8::options& o,
                                             std::string_view prefix) noexcept {
            try {
                auto block = find_key_pem(text, prefix);
                if (!block) {
                    return unexpected(block.error());
                }
                if (block->encrypted) {
                    auto der = base64_of(block->body, prefix);
                    if (!der) {
                        return unexpected(der.error());
                    }
                    auto plain = decrypt_epki(slice<const byte>(*der), password, o, prefix);
                    if (!plain) {
                        return unexpected(plain.error());
                    }
                    return KeyPem{"PRIVATE KEY", std::move(*plain), true};
                }
                if (block->body.find(':') != std::string_view::npos) {
                    auto plain = decrypt_traditional(block->body, password, prefix);
                    if (!plain) {
                        return unexpected(plain.error());
                    }
                    return KeyPem{block->label, std::move(*plain), true};
                }
                return read_key_pem(text, prefix);
            } catch (const std::bad_alloc&) {
                throw;
            } catch (...) {
                return unexpected(key_pem_error(errc::malformed, prefix, "PEM: a key that does not read"));
            }
        }

        string write_encrypted_key_pem(span<const byte> private_key_info, span<const byte> password, const pkcs8::options& o) {
            const vector<byte> der = pkcs8::encrypt(private_key_info, password, o);
            const auto& codec = encoding::base64::standard;
            std::string out = "-----BEGIN ENCRYPTED PRIVATE KEY-----\n";
            char line[64];
            for (size_t i = 0; i < der.size(); i += 48) {
                const size_t k = std::min<size_t>(48, der.size() - i);
                // rules-lint: ok K6: the encrypted PKCS #8 structure, ciphertext
                const size_t n = codec.encode_to(span<char>(line, 64), span<const byte>(der.data() + i, k));
                // rules-lint: ok no secret: out is the PEM of an EncryptedPrivateKeyInfo, ciphertext in base64; the key stays in
                // private_key_info and the password in password, read in place by pkcs8::encrypt
                out.append(line, n);
                out += '\n';
            }
            out += "-----END ENCRYPTED PRIVATE KEY-----\n";
            return string(out);
        }

        expected<secret_bytes, error> decrypt_key_der(span<const byte> encrypted_der, span<const byte> password, const pkcs8::options* o,
                                                      std::string_view prefix) noexcept {
            return o ? decrypt_key_der(encrypted_der, password, *o, prefix) : decrypt_key_der(encrypted_der, password, pkcs8::options(), prefix);
        }

        expected<secret_bytes, error> pkcs8_decrypt(const slice<const byte>& encrypted_private_key_info, span<const byte> password,
                                                    const pkcs8::options& o) noexcept {
            return decrypt_key_der(encrypted_private_key_info, password, o, "sgcl::crypto::pkcs8: ");
        }

        expected<secret_bytes, error> decrypt_key_der(const slice<const byte>& encrypted_der, span<const byte> password, const pkcs8::options* o,
                                                      std::string_view prefix) noexcept {
            return o ? decrypt_key_der(encrypted_der, password, *o, prefix) : decrypt_key_der(encrypted_der, password, pkcs8::options(), prefix);
        }

        expected<KeyPem, error> read_key_pem(span<const byte> text, span<const byte> password, const pkcs8::options* o,
                                             std::string_view prefix) noexcept {
            return o ? read_key_pem(text, password, *o, prefix) : read_key_pem(text, password, pkcs8::options(), prefix);
        }

        string write_encrypted_key_pem(span<const byte> private_key_info, span<const byte> password, const pkcs8::options* o) {
            // rules-lint: ok K6: the coder reads the encrypted structure alone, ciphertext
            return o ? write_encrypted_key_pem(private_key_info, password, *o) : write_encrypted_key_pem(private_key_info, password, pkcs8::options());
        }

        vector<byte> encrypt_key_der(span<const byte> private_key_info, span<const byte> password, const pkcs8::options* o) {
            return o ? pkcs8::encrypt(private_key_info, password, *o) : pkcs8::encrypt(private_key_info, password, pkcs8::options());
        }
    }

    namespace pkcs8 {
        vector<byte> encrypt(span<const byte> private_key_info, span<const byte> password, const options& o) {
            using encoding::asn1;
            auto [alg, ct] = detail::pbe::encrypt(private_key_info, password, o);
            auto b = asn1::sequence({alg, asn1::octet_string(ct)}).bytes();
            return vector<byte>(b.data(), b.data() + b.size());
        }

        expected<secret_bytes, error> decrypt(span<const byte> encrypted_private_key_info, span<const byte> password,
                                              const options& o) noexcept {
            return detail::decrypt_key_der(encrypted_private_key_info, password, o, "sgcl::crypto::pkcs8: ");
        }

    }
}
