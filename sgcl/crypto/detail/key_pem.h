//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/crypto/error.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>

#include <cstddef>
#include <string_view>

// pkcs8::options is declared only: the forms over it take it by reference
// or pointer, so that a key's header does not bring pkcs8.h (and through
// scrypt.h the hashers' streams); a program that names options includes
// sgcl/crypto/pkcs8.h
namespace sgcl::inline v1::crypto::pkcs8 {
    struct options;
}

namespace sgcl::inline v1::crypto::detail {
    // A private key in PEM (RFC 7468): its label and its DER. The text is
    // read where it lies; the base64 between the boundaries goes through
    // encoding's base64 straight into a secret_bytes (decode_to into the
    // caller's buffer, the lenient codec skipping the line endings), never
    // into a string or a managed vector. encoding::pem is the module's
    // reader of PEM in general; its bytes are a managed vector, where a
    // private key's DER must not be.
    struct KeyPem {
        std::string_view label;     // "PRIVATE KEY", "EC PRIVATE KEY", "RSA PRIVATE KEY"
        secret_bytes der;
        // the DER came out of a decryption under a password, which no MAC
        // authenticates: a failure of the key's reader over it answers as a
        // wrong password (wrong_password_error, RULES 14.32)
        bool decrypted = false;
    };

    inline constexpr std::string_view KeyLabels[] = {"PRIVATE KEY", "EC PRIVATE KEY", "RSA PRIVATE KEY"};

    // what, after the key type's prefix ("sgcl::crypto::rsa: ", or none
    // for the types whose errors name no type)
    SGCL_API error key_pem_error(errc code, std::string_view prefix, const char* what) noexcept;

    // errc::authentication, prefix and "the key does not decrypt (a wrong
    // password?)": the answer of a padding that does not read, given too for
    // every failure of a key's reader over bytes a password decrypted, so
    // that no answer tells a padding that read from one that did not (RULES
    // 14.32; a key of another kind or a bad scalar under the right password
    // reads so as well)
    SGCL_API error wrong_password_error(std::string_view prefix) noexcept;

    // The first block of the text whose label is a private key's (text
    // before, between and after blocks passed over, as RFC 7468 §5.2 lets
    // it be; blocks of other labels too: OpenSSL writes "EC PARAMETERS"
    // before "EC PRIVATE KEY"). A block of another label is passed over by
    // its BEGIN line alone, its END line never looked for: one cut short or
    // garbled (a certificate cut off in a bundle) stops nothing after it,
    // and the search stays linear. Only a private key's block must have
    // its END line. A key encrypted in the old way (RFC 1421 headers) or
    // as PKCS #8's EncryptedPrivateKeyInfo is errc::authentication, "the
    // key is encrypted: from_pem(text, password)". Every message starts
    // with prefix, as the key type's other errors do
    SGCL_API expected<KeyPem, error> read_key_pem(span<const byte> text, std::string_view prefix = {}) noexcept;

    // The same, an encrypted block decrypted with the password: an
    // ENCRYPTED PRIVATE KEY (pkcs8::decrypt) as a "PRIVATE KEY", an "RSA
    // PRIVATE KEY" or "EC PRIVATE KEY" under RFC 1421 headers (OpenSSL's
    // traditional encryption: Proc-Type 4,ENCRYPTED and DEK-Info of
    // AES-128/192/256-CBC, DES-EDE3-CBC or DES-CBC, the key by
    // EVP_BytesToKey with MD5 and one round) as its label; a block that is
    // not encrypted as read_key_pem reads it, the password unused; a key
    // decrypted in BER given in its definite form (pkcs8::decrypt), and
    // decrypted set. errc::authentication "the key does not decrypt (a wrong
    // password?)" for a padding that does not read and, the same, for a
    // plaintext whose padding reads that is not one SEQUENCE (no MAC tells
    // them apart; RULES 14.32)
    SGCL_API expected<KeyPem, error> read_key_pem(span<const byte> text, span<const byte> password, const pkcs8::options& o,
                                                std::string_view prefix = {}) noexcept;

    // pkcs8::decrypt with the key type's prefix on its messages: the DER
    // copied once (the parse's elements are views of it), or, of a slice,
    // read where it lies
    SGCL_API expected<secret_bytes, error> decrypt_key_der(span<const byte> encrypted_der, span<const byte> password,
                                                         const pkcs8::options& o, std::string_view prefix = {}) noexcept;
    SGCL_API expected<secret_bytes, error> decrypt_key_der(const slice<const byte>& encrypted_der, span<const byte> password,
                                                         const pkcs8::options& o, std::string_view prefix = {}) noexcept;

    // An ENCRYPTED PRIVATE KEY block of pkcs8::encrypt of the PrivateKeyInfo
    SGCL_API string write_encrypted_key_pem(span<const byte> private_key_info, span<const byte> password, const pkcs8::options& o);

    // The same three with the options pkcs8's defaults where o is null
    // (the forms of mixin::private_key without options), and pkcs8::encrypt
    // so
    SGCL_API expected<KeyPem, error> read_key_pem(span<const byte> text, span<const byte> password, const pkcs8::options* o,
                                                std::string_view prefix) noexcept;
    SGCL_API expected<secret_bytes, error> decrypt_key_der(span<const byte> encrypted_der, span<const byte> password,
                                                         const pkcs8::options* o, std::string_view prefix) noexcept;
    SGCL_API expected<secret_bytes, error> decrypt_key_der(const slice<const byte>& encrypted_der, span<const byte> password,
                                                         const pkcs8::options* o, std::string_view prefix) noexcept;
    SGCL_API string write_encrypted_key_pem(span<const byte> private_key_info, span<const byte> password, const pkcs8::options* o);
    SGCL_API vector<byte> encrypt_key_der(span<const byte> private_key_info, span<const byte> password, const pkcs8::options* o);

    // The block of a label over the DER: the BEGIN line, the base64 in
    // lines of 64 characters (48 bytes a line through encoding's
    // encode_to), the END line, "\n" after each; written straight into a
    // secret_bytes of the exact size
    SGCL_API secret_bytes write_key_pem(std::string_view label, span<const byte> der) noexcept;

    // The bodies of mixin::private_key's PEM and encrypted forms over a key
    // K with PKCS #8 (mixin/private_key.h says what each does), the same for
    // every key: K's from_pkcs8_der(der) and to_pkcs8_der() under the PEM
    // and pkcs8's sealing. K tells, where it has them, the prefix of its
    // messages (_key_prefix()) and a second PEM label with its reader
    // (_legacy_pem_label, _from_legacy_der); a K with them names this a friend
    template<class K>
    struct KeyPemForms {
        static decltype(auto) prefix() noexcept {
            if constexpr (requires { K::_key_prefix(); }) {
                return K::_key_prefix();
            } else {
                return std::string_view();
            }
        }

        // a block a password decrypted: every failure of the reader answers
        // as a wrong password (RULES 14.32)
        static expected<K, error> from_block(const expected<KeyPem, error>& p) noexcept {
            if (!p) {
                return unexpected<error>(p.error());
            }
            auto k = from_der(*p);
            if (!k && p->decrypted) {
                return unexpected<error>(wrong_password_error(prefix()));
            }
            return k;
        }

        static expected<K, error> from_der(const KeyPem& b) noexcept {
            if (b.label == "PRIVATE KEY") {
                return K::from_pkcs8_der(b.der);
            }
            if constexpr (requires { K::_legacy_pem_label; }) {
                if (b.label == K::_legacy_pem_label) {
                    return K::_from_legacy_der(b.der);
                }
            }
            return unexpected<error>(key_pem_error(errc::malformed, prefix(), "PEM: a block of another key's type"));
        }

        static expected<K, error> from_pem(span<const byte> text) noexcept {
            return from_block(read_key_pem(text, prefix()));
        }

        // o: the options, or null for pkcs8's defaults
        static expected<K, error> from_pem(span<const byte> text, span<const byte> password, const pkcs8::options* o) noexcept {
            return from_block(read_key_pem(text, password, o, prefix()));
        }

        static expected<K, error> from_pkcs8_der(span<const byte> encrypted_der, span<const byte> password, const pkcs8::options* o) noexcept {
            return from_decrypted(decrypt_key_der(encrypted_der, password, o, prefix()));
        }

        static expected<K, error> from_pkcs8_der(const slice<const byte>& encrypted_der, span<const byte> password, const pkcs8::options* o) noexcept {
            return from_decrypted(decrypt_key_der(encrypted_der, password, o, prefix()));
        }

        // the reader over a PrivateKeyInfo a password decrypted: its every
        // failure answers as a wrong password (RULES 14.32)
        static expected<K, error> from_decrypted(const expected<secret_bytes, error>& der) noexcept {
            if (!der) {
                return unexpected<error>(der.error());
            }
            auto k = K::from_pkcs8_der(*der);
            if (!k) {
                return unexpected<error>(wrong_password_error(prefix()));
            }
            return k;
        }

        static secret_text to_pem(const K& k) {
            return secret_text(write_key_pem("PRIVATE KEY", k.to_pkcs8_der()));
        }

        static string to_pem(const K& k, span<const byte> password, const pkcs8::options* o) {
            return write_encrypted_key_pem(k.to_pkcs8_der(), password, o);
        }

        static vector<byte> to_pkcs8_der(const K& k, span<const byte> password, const pkcs8::options* o) {
            return encrypt_key_der(k.to_pkcs8_der(), password, o);
        }
    };
}
