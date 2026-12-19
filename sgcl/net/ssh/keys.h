//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/core/req.h>
#include <sgcl/net/ip.h>
#include <sgcl/core/detail/handle_word.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/detail/key_types.h>
#include <sgcl/crypto/family.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/io/error.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

// The keys of SSH: public keys as authorized_keys and .pub files write
// them, with OpenSSH's certificates over them, and private keys in
// OpenSSH's own file format (encrypted with a passphrase or not) or in
// PEM's (PKCS #8, SEC 1, PKCS #1), made, read and written.
//
//   auto key = net::ssh::private_key::load("/home/me/.ssh/id_ed25519");
//   println("{}", key->public_key().fingerprint());   // SHA256:…
namespace sgcl::inline v1::net::ssh {
    // The kinds of key SSH signs with here
    enum class key_type : uint8_t {
        ed25519,       // ssh-ed25519 (RFC 8709)
        ecdsa_p256,    // ecdsa-sha2-nistp256 (RFC 5656)
        ecdsa_p384,    // ecdsa-sha2-nistp384
        rsa,           // ssh-rsa keys, signing rsa-sha2-512 and rsa-sha2-256 (RFC 8332)
        ecdsa_p521,    // ecdsa-sha2-nistp521 (appended: the earlier values unchanged)
    };

    // What an OpenSSH certificate is for (PROTOCOL.certkeys)
    enum class certificate_type : uint8_t {
        user = 1,
        host = 2,
    };

    struct certificate;

    namespace detail {
        struct ParsedKey;   // src/net/ssh/detail/keys.h (the library's alone)
        struct KeyPair;     // src/net/ssh/detail/keys.h

        struct PublicKeyAccess;
    }

    // A public key: its blob (the wire form of RFC 4253 §6.6, which a
    // certificate's is too) and the comment of its text form; a value,
    // copied freely. An empty one (default-constructed) is false. Of
    // crypto::family::verifier: verify(data, signature) of a signature blob
    class public_key {
    public:
        using families = sgcl::families<crypto::family::verifier>;

        public_key() noexcept = default;

        // A key as authorized_keys and .pub files write it, "type base64
        // [comment]" (options in front, as authorized_keys allows them,
        // are not taken here: authorized_keys reads those).
        // errc::malformed (crypto) for anything else
        SGCL_API static expected<public_key, io::error> parse(string_view text) noexcept;

        // The same, a text that is not one thrown (std::invalid_argument)
        SGCL_API explicit public_key(string_view text);

        // A char array is read up to its first NUL or its end, never past
        // (RULES 4, DESIGN 980): the better match for an array, which never
        // decays into the view's strlen
        template<size_t N>
        explicit public_key(const char (&text)[N])
        : public_key(sgcl::detail::array_text<char, std::char_traits<char>>(text)) {
        }

        // A null pointer, or a literal 0, is no text (a string_view would
        // take it and read address 0)
        public_key(std::nullptr_t) = delete;

        // A key from its blob
        SGCL_API static expected<public_key, io::error> from_bytes(span<const byte> blob) noexcept;

        // The kind of the key (a certificate's: of the key it certifies)
        SGCL_API ssh::key_type type() const noexcept;

        // The name of its type: "ssh-ed25519", "ecdsa-sha2-nistp256",
        // "ssh-rsa", "ssh-ed25519-cert-v01@openssh.com" …
        SGCL_API string type_name() const noexcept;

        // The blob, the key's wire form
        SGCL_API vector<byte> bytes() const noexcept;

        SGCL_INLINE_HOT const string& comment() const noexcept {
            return _comment;
        }

        // The key with another comment
        SGCL_INLINE_HOT public_key with_comment(const string& comment) const noexcept {
            public_key k = *this;
            k._comment = comment;
            return k;
        }

        // "SHA256:" and the unpadded base64 of the blob's SHA-256, as
        // ssh-keygen -l prints it
        SGCL_API string fingerprint() const noexcept;

        // "type base64 comment" (the comment left out when empty), as a .pub
        // file holds it
        SGCL_API string to_string() const noexcept;

        // Whether the key is an OpenSSH certificate
        SGCL_API bool is_certificate() const noexcept;

        // The certificate's fields, when the key is one whose signature
        // verifies under its signature key; nullopt otherwise
        SGCL_API optional<ssh::certificate> certificate() const noexcept;

        // Whether the key is a user certificate the authority signed (its
        // signature verifying) for the user: of the user type, valid now,
        // the user among its principals, no critical option but
        // force-command and source-address (each once). What a server's
        // callback that trusts an authority asks: a certificate of another
        // principal, or of none, is not the user's. Its source-address is
        // the server's to hold to the client's address (ssh::server does)
        SGCL_API bool certified_for(string_view user, const public_key& authority) const noexcept;

        // Whether signature (a signature blob: its algorithm's name and
        // its bytes) signs data under the key (a certificate's: the
        // certified key's). An "ssh-rsa" (SHA-1) signature is false
        [[nodiscard]] SGCL_API bool verify(span<const byte> data, span<const byte> signature) const noexcept;

        SGCL_INLINE_HOT explicit operator bool() const noexcept {
            return !_blob.empty();
        }

        // The same key: the same blob (the comment not compared)
        SGCL_INLINE_HOT friend bool operator==(const public_key& a, const public_key& b) noexcept {
            return a._blob == b._blob;
        }

    private:
        friend struct detail::PublicKeyAccess;

        SGCL_INLINE_HOT const uint8_t* _data() const noexcept {
            return reinterpret_cast<const uint8_t*>(_blob.data());
        }

        SGCL_API bool _parse(detail::ParsedKey& pk) const noexcept;

        string _blob;
        string _comment;
    };

    // An OpenSSH certificate's fields (PROTOCOL.certkeys): what
    // public_key::certificate() reads from a certificate whose signature
    // verifies. The times are seconds since 1970, valid_before
    // UINT64_MAX for "forever"
    struct certificate {
        ssh::public_key key;                               // the key certified (a plain key)
        certificate_type type = certificate_type::user;
        uint64_t serial = 0;
        string key_id;
        vector<string> principals;                         // the users or hosts it is for; empty: any host, no user
        uint64_t valid_after = 0;
        uint64_t valid_before = 0;
        vector<pair<string, string>> critical_options;     // name and value ("force-command", "source-address")
        vector<pair<string, string>> extensions;           // name and value ("permit-pty" …)
        ssh::public_key signature_key;                     // the authority that signed it
    };

    // A login by a public key as ssh::server asks about it
    // (server::check_key_login): the user, the key (a certificate's, once
    // the server has checked it), the client's address
    struct key_login {
        string user;
        ssh::public_key key;
        net::endpoint remote;
    };

    namespace detail {
        struct PublicKeyAccess {
            SGCL_INLINE_HOT static public_key make(const uint8_t* p, size_t n) noexcept {
                public_key k;
                k._blob = string(std::string_view(reinterpret_cast<const char*>(p), n));
                return k;
            }

            SGCL_INLINE_HOT static const string& blob(const public_key& k) noexcept {
                return k._blob;
            }

            SGCL_INLINE_HOT static const uint8_t* data(const public_key& k) noexcept {
                return k._data();
            }
        };

        // What a user certificate's extensions permit (PROTOCOL.certkeys: an
        // extension a certificate lacks is not permitted), as sshd holds a
        // session to them
        enum : uint8_t {
            PermitPty = 1,
            PermitPortForwarding = 2,
            PermitAgentForwarding = 4,
            PermitX11Forwarding = 8,
            PermitAll = 15,
        };
    }

    class private_key;

    namespace detail {
        // A private key in unmanaged memory, zeroed by close() or by
        // crypto's keys when the handle's state is collected
        struct PrivateKeyState;   // src/net/ssh/keys_state.h (the library's alone)

        struct PrivateKeyAccess {
            // The key's pair, or the logic_error of an empty handle (a
            // function given an empty key throws at the call, DESIGN 1100):
            // its public facts read freely, its private half under a use of
            // the state's gate (state())
            SGCL_API static const KeyPair& key(const private_key& k);
            // The key's state, for a use of its gate: of a key its caller has
            // tested first (key(), or a public operation that tests it)
            SGCL_API static const PrivateKeyState& state(const private_key& k) noexcept;
            static tracked_ptr<const void> word(const private_key& k) noexcept;
        };
    }

    // A private key: a handle of one word, whose key lives in unmanaged
    // memory, never copied (copies of the handle share it) and zeroed by
    // close(), for every copy
    class private_key {
    public:
        using families = sgcl::families<crypto::family::signer>;

        private_key() noexcept = default;

        // A key from its file's text: OpenSSH's format ("-----BEGIN OPENSSH
        // PRIVATE KEY-----", encrypted with the passphrase when it is:
        // bcrypt_pbkdf with aes256-ctr, aes192-ctr, aes128-ctr or AES-GCM),
        // or PEM's (PKCS #8, SEC 1, PKCS #1, unencrypted). The text is read
        // where it lies (a secret_bytes of crypto::read_secret), and so is
        // the passphrase (a view: a literal, or a secret_text's
        // as_string_view()), used within the call by bcrypt_pbkdf and kept
        // by nothing; its derived key lies in a secret_bytes of the call.
        // The file names its bcrypt_pbkdf rounds, up to 6.75 ms each on an
        // Apple arm64 core (aes256's key and IV; half for aes128's): 16 take
        // 0.1 s, ssh-keygen writes 24, at most 1024 are read (about 6.9 s);
        // more are crypto::errc::unsupported "bcrypt_pbkdf of <n> rounds,
        // more than the 1024 read here" under any passphrase given, before a
        // round is made (with none, errc::authentication, as for every
        // encrypted file) (DESIGN 852).
        // The bound stops fitting for a program that must read a key file of
        // more rounds (ssh-keygen writes 16 or 24, guides suggest 64 or 100);
        // reading one would take a form with a bound of its own.
        // crypto::errc::authentication "encrypted: no passphrase, or a wrong
        // one" for a wrong passphrase, and under AES-CTR, which no tag
        // authenticates, for every refusal after the decryption too (a key
        // that does not read, its padding, a public key that differs), so
        // that no answer tells an altered ciphertext from a wrong passphrase;
        // the cost: such a damaged file reads as a wrong passphrase. Under
        // AES-GCM the tag verifies the passphrase; behind a tag that
        // verified, check words that differ are errc::authentication, as in
        // every encrypted file, and a key that does not read, its padding or
        // a public key that differs (the one outside the sealed part, which
        // the tag does not cover) errc::malformed. Not hidden under AES-CTR:
        // the time; check words that differ return before the key's reader
        // runs, ones that agree run it. Accepted while a query costs the
        // derivation and the work after the check words stays small beside
        // it; it stops holding where an outsider submits altered files and
        // times many answers, or for a low count of rounds. Evening it out
        // would cost every success constant work; such a program limits its
        // attempts or pads the time
        SGCL_API static expected<private_key, io::error> parse(span<const byte> text, string_view passphrase = {}) noexcept;

        // The key of a file, its bytes read straight into a secret_bytes
        SGCL_API static expected<private_key, io::error> load(string_view path, string_view passphrase = {}) noexcept;

        // A new key from crypto::random: Ed25519, ECDSA on P-256, P-384 or
        // P-521, or RSA of rsa_bits (2048 to 16384, ssh-keygen's 3072 by
        // default)
        SGCL_API static private_key generate(key_type type = key_type::ed25519, size_t rsa_bits = 3072);

        // A key the program holds, of a kind SSH signs with here: Ed25519,
        // ECDSA on P-256, P-384 or P-521, RSA (a key of another kind does
        // not compile), with the comment given. The key is cloned into the
        // handle's own unmanaged block; the program's stays the program's.
        // A key moved from is std::logic_error
        static private_key from_key(const req::declares<crypto::family::signer> auto& key, string_view comment = {})
        requires sgcl::detail::OneOf<decltype(key), crypto::ed25519::private_key, crypto::detail::P256Private, crypto::detail::P384Private,
                                     crypto::detail::P521Private, crypto::detail::RsaPrivate> {
            return _from_key(key, comment);
        }

        // The public half, with the key's comment
        SGCL_API ssh::public_key public_key() const;

        SGCL_API key_type type() const;

        SGCL_API string comment() const;

        // The key with another comment (a new handle; the key's bytes copied
        // into its own unmanaged block)
        SGCL_API private_key with_comment(string_view comment) const;

        // The key in OpenSSH's file format, as ssh-keygen writes it:
        // unencrypted, or with a passphrase under bcrypt_pbkdf (16 rounds,
        // about 0.1 s; OpenSSH 10.2's ssh-keygen writes 24) and aes256-ctr. A secret_text: never managed memory,
        // zeroed when it goes. The passphrase is read where it lies, as parse reads it.
        // std::logic_error after close()
        SGCL_API crypto::secret_text to_openssh(string_view passphrase = {}) const;

        // to_openssh() written to a file made with mode 0600 (replaced when
        // it is there)
        SGCL_API expected<void, io::error> save(string_view path, string_view passphrase = {}) const;

        // The signature blob of data (the algorithm's name and the
        // signature) by the key's default algorithm: ssh-ed25519,
        // ecdsa-sha2-nistp256, -nistp384 or -nistp521, rsa-sha2-512. Not
        // noexcept: an RSA signature that does not verify under the key's
        // public key (a fault in the computation, which would give the
        // key's factors away) is std::runtime_error, as crypto::rsa's sign
        // says, and no signature is given out
        SGCL_API vector<byte> sign(span<const byte> data) const;

        // The end of the key's work (RULES 3.17): its private half zeroed
        // and freed at once, or by the last signature running on another
        // thread when it ends, for this handle and every copy (a client's
        // or a server's options among them); a second call, or one on an
        // empty key, does nothing. Then save() answers io::errc::closed,
        // sign(), to_openssh() and with_comment() throw std::logic_error, a
        // client's next login by the key and a server's next key exchange
        // by it fail with io::errc::closed (a session already made goes
        // on), an agent's add of it answers io::errc::closed;
        // public_key(), type(), comment() and operator bool answer as before
        SGCL_API void close() noexcept;

        SGCL_INLINE_HOT explicit operator bool() const noexcept {
            return (bool)_s;
        }

    private:
        friend struct detail::PrivateKeyAccess;
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT explicit private_key(tracked_ptr<detail::PrivateKeyState> s) noexcept
        : _s(std::move(s)) {
        }

        SGCL_INLINE_HOT private_key(sgcl::detail::FromWord, const tracked_ptr<detail::PrivateKeyState>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::PrivateKeyState>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::PrivateKeyState>& _handle_word() const noexcept {
            return _s;
        }

        SGCL_API static expected<private_key, io::error> _parse(span<const byte> text, string_view passphrase, string_view path) noexcept;

        // from_key of each kind: the key cloned into a new pair
        SGCL_API static private_key _from_key(const crypto::ed25519::private_key& key, string_view comment);
        SGCL_API static private_key _from_key(const crypto::detail::P256Private& key, string_view comment);
        SGCL_API static private_key _from_key(const crypto::detail::P384Private& key, string_view comment);
        SGCL_API static private_key _from_key(const crypto::detail::P521Private& key, string_view comment);
        SGCL_API static private_key _from_key(const crypto::detail::RsaPrivate& key, string_view comment);

        tracked_ptr<detail::PrivateKeyState> _s;
    };

    namespace detail {

        SGCL_INLINE_HOT tracked_ptr<const void> PrivateKeyAccess::word(const private_key& k) noexcept {
            return k._s;
        }
    }
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::ssh::public_key) == 16);
    static_assert(alignof(sgcl::net::ssh::public_key) == 8);
    static_assert(sizeof(sgcl::net::ssh::certificate) == 144);
    static_assert(alignof(sgcl::net::ssh::certificate) == 8);
    static_assert(sizeof(sgcl::net::ssh::key_login) == 64);
    static_assert(alignof(sgcl::net::ssh::key_login) == 8);
    static_assert(sizeof(sgcl::net::ssh::private_key) == 8);
    static_assert(alignof(sgcl::net::ssh::private_key) == 8);
}
#endif
// ABI layout end
