//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/family.h>
#include <sgcl/core/req.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/hash_id.h>
#include <sgcl/crypto/family.h>
#include <sgcl/crypto/p256.h>
#include <sgcl/crypto/p384.h>
#include <sgcl/crypto/p521.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/crypto/x509.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/handle_word.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>

#include <cstddef>
#include <cstdint>
#include <utility>

// PKCS #11 (the OASIS Cryptographic Token Interface, v2.40 and 3.x): a
// provider library of a smart card, a USB token or an HSM (SoftHSM, OpenSC,
// YubiKey's ykcs11, the clients of Thales, Utimaco or AWS CloudHSM, macOS's
// ssh-keychain.dylib) loaded by the program; the keys stay on the device,
// which signs, decrypts and derives with them. Java's SunPKCS11, .NET's
// Pkcs11Interop, Go's crypto11 and OpenSSL's pkcs11 provider do the same.
//
// The calls into a module block (a card signs in 100 to 500 ms, an HSM in
// about 1 ms): the slow ones have async_ forms, run on the blocking pool
// with owned arguments. A session runs one operation at a time: its calls
// are serialized, so copies of a session or of a key may be used from many
// threads. Signatures come in the forms the module's own keys give (an
// ECDSA signature in DER, as p256::private_key::sign), the digest made here
// and only it sent to the device; x509::signing_key takes a key on a token,
// so certificates, CMS and the advanced signatures are made with it.
// The Cryptoki ABI is declared from the specification (no SDK header).
// The implementation has not been through an independent audit.
namespace sgcl::inline v1::crypto::pkcs11 {
    class module;
    class session;
    class private_key;

    namespace detail {
        struct ModuleState;    // src/crypto/pkcs11_state.h (the library's alone)
        struct SessionState;   // src/crypto/pkcs11_state.h
        struct KeyState;       // src/crypto/pkcs11_state.h

        struct Pkcs11Access;
    }

    // A slot of the module and what it says of itself
    struct slot {
        uint64_t id = 0;
        string description;
        string manufacturer;
        bool token_present = false;
        bool removable = false;
        bool hardware = false;
    };

    // A token's CK_TOKEN_INFO, its strings with their padding spaces trimmed
    struct token_info {
        string label;
        string manufacturer;
        string model;
        string serial_number;
        bool login_required = false;
        bool user_pin_initialized = false;
        bool protected_authentication_path = false;   // a PIN pad: login_with_reader()
        bool write_protected = false;
    };

    enum class object_class : uint8_t { data, certificate, public_key, private_key, secret_key };

    // An object a session lists: its class, CKA_LABEL, CKA_ID, the key's kind
    // (key_kind::none for other objects and keys of other kinds)
    struct object {
        pkcs11::object_class kind = object_class::data;
        string label;
        vector<byte> id;
        x509::key_kind key = x509::key_kind::none;
    };

    // What generate() makes
    struct generate_options {
        string label;                    // CKA_LABEL
        vector<byte> id;                 // CKA_ID; empty: the SHA-1 of the public key, as OpenSC and p11-kit make it
        size_t bits = 3072;              // RSA only
        bool token = true;               // CKA_TOKEN: kept on the device (false: gone with the session)
    };

    // A provider library, loaded and initialized (C_GetFunctionList,
    // C_Initialize with the OS's locking). A handle of one word. One
    // initialization per path in a process: a second load of the same path
    // shares it, and the module is finalized when the last state of the path
    // is collected or close() is called on every handle's state
    class module {
    public:
        // errc::unavailable with the loader's text for a path that is not
        // a library or has no C_GetFunctionList; the module's error, named
        [[nodiscard]] SGCL_API static expected<module, error> load(const string& path) noexcept;

        // load's value, or bad_expected_access with its error
        SGCL_INLINE_HOT explicit module(const string& path)
        : module(load(path).value()) {
        }

        // CK_INFO: the library's description, its manufacturer, the
        // Cryptoki version it implements ({2, 40}, {3, 0})
        SGCL_API string description() const;

        SGCL_API string manufacturer() const;

        SGCL_API pair<int, int> version() const noexcept;

        // The slots, those with a token only by default
        SGCL_API expected<vector<pkcs11::slot>, error> slots(bool with_token = true) const;

        SGCL_API expected<token_info, error> token(uint64_t slot) const;

        // A session on the slot's token (read-write when asked), or on the
        // token of that label (errc::not_found when no slot has it)
        [[nodiscard]] SGCL_API expected<session, error> open(uint64_t slot, bool read_write = false) const;

        [[nodiscard]] SGCL_API expected<session, error> open(string_view token_label, bool read_write = false) const;

        // C_Finalize, once for the path, after which every call of a
        // session or key of it is errc::unavailable
        SGCL_API expected<void, error> close() const noexcept;

    private:
        friend struct detail::Pkcs11Access;
        tracked_ptr<detail::ModuleState> _s;

        SGCL_INLINE_HOT explicit module(tracked_ptr<detail::ModuleState> s) noexcept
        : _s(std::move(s)) {
        }
    };

    // A session with a token. A handle of one word; its calls are serialized
    // (a PKCS #11 session runs one operation at a time), so copies may be
    // used from several threads. C_CloseSession by close() or when the state
    // is collected
    class session {
    public:
        // C_Login as the user; a user already logged in to the token is not
        // an error. errc::authentication for a wrong PIN, errc::unavailable
        // for a locked one
        SGCL_API expected<void, error> login(span<const byte> pin) const noexcept;

        SGCL_API async::task<expected<void, error>> async_login(secret_bytes pin) const noexcept;

        // The PIN entered on the reader's own pad (a null PIN)
        SGCL_API expected<void, error> login_with_reader() const noexcept;

        SGCL_API expected<void, error> logout() const noexcept;

        // Every object the session sees, or those of a class
        SGCL_API expected<vector<object>, error> objects() const;

        SGCL_API expected<vector<object>, error> objects(object_class kind) const;

        // The private key of the label, or of the CKA_ID: errc::not_found
        // for none, errc::invalid_key for two of one label or id
        SGCL_API expected<pkcs11::private_key, error> key(string_view label) const;

        SGCL_API expected<pkcs11::private_key, error> key_by_id(span<const byte> id) const;

        // The certificate of the label (errc::not_found for none), every certificate
        SGCL_API expected<x509::certificate, error> certificate(string_view label) const;

        SGCL_API expected<x509::chain, error> certificates() const;

        // A key pair made on the token (RSA, P-256, P-384, P-521, Ed25519):
        // the private key; errc::unsupported for any other kind (Ed448, none),
        // refused before the token is asked, and for a kind the token does not make
        SGCL_API expected<private_key, error> generate(x509::key_kind kind, const generate_options& o) const;

        SGCL_API async::task<expected<private_key, error>> async_generate(x509::key_kind kind, generate_options o) const noexcept;

        // A certificate stored on the token (CKO_CERTIFICATE of X.509, its
        // subject, issuer and serial number), of the label and the CKA_ID
        SGCL_API expected<void, error> store(const x509::certificate& c, string_view label, span<const byte> id) const;

        // The objects of the label and the CKA_ID of o, of its class,
        // destroyed; errc::not_found for none
        SGCL_API expected<void, error> destroy(const object& o) const;

        // C_GenerateRandom
        SGCL_API expected<secret_bytes, error> random(size_t n) const;

        SGCL_API expected<void, error> close() const noexcept;

    private:
        friend struct detail::Pkcs11Access;
        tracked_ptr<detail::SessionState> _s;

        SGCL_INLINE_HOT explicit session(tracked_ptr<detail::SessionState> s) noexcept
        : _s(std::move(s)) {
        }
    };

    // How private_key::from_uri(uri, pin, o) treats a URI
    struct uri_options {
        // a URI's ?module-path= honoured: the library it names loaded and
        // run in this process. Off, such a URI is errc::unsupported; the
        // program names its module itself (from_uri(module, uri, pin))
        bool allow_module_path = false;
    };

    // A private key that stays on the token: its handle, its kind, its
    // public half (from the token's public key object or certificate of the
    // same CKA_ID, else from the private key's own attributes). A handle of
    // one word; it holds its session, the session its module. A member of
    // the signers (family::signer, DESIGN 663): sign(message) signs as a key
    // of its kind does, its result an expected, since a token can fail. A
    // copy shares the key; atomic<private_key> and atomic_ref<private_key>
    // are the word's atomics (the handle protocol, DESIGN 267, 788)
    class private_key {
    public:
        using families = sgcl::families<family::signer>;

        // The key an RFC 7512 URI names in the module the program loaded
        // (the form to prefer): pkcs11:token=...;object=...;id=...;type=private
        // — the token's session opened, the user logged in with pin (none
        // when empty), the private key of the object's label and id found.
        // Not caught: without token= the pin is given to every slot's token
        // in turn until one holds the key; with token= to the first slot
        // whose token's label matches, and a label is not unique (the URI's
        // serial, manufacturer and model are not compared), so another
        // token of the same label, a USB token plugged in, is given the pin.
        // It matters once a token the program does not control can sit in
        // one of the module's slots; lifting it would take refusing a URI
        // without token= and matching the token by serial and model where
        // the URI gives them.
        // errc::malformed for a URI that does not read or that
        // names a module-path (the program names the library; refused, not
        // passed over), errc::unsupported for a type other than private,
        // errc::not_found when no token holds the key, and the errors of
        // slots, open, login and key
        [[nodiscard]] SGCL_API static expected<private_key, error> from_uri(const module& m, string_view uri, span<const byte> pin) noexcept;

        // The same in the module the URI's ?module-path= names, loaded and
        // run in this process: only when o.allow_module_path, the URI
        // otherwise errc::unsupported naming the option (a URI from outside
        // would choose the code the program runs). The module-path is
        // taken as it is, never searched for: one that is not an absolute
        // path or holds a NUL (a %00 decoded) is errc::malformed, by
        // design, and the library is loaded by that path alone. The same
        // "Not caught" as the form above. errc::malformed for a URI without
        // its module-path, and module::load's errors
        [[nodiscard]] SGCL_API static expected<private_key, error> from_uri(string_view uri, span<const byte> pin, const uri_options& o = {}) noexcept;

        SGCL_API x509::key_kind kind() const noexcept;

        SGCL_API const x509::public_key& public_key() const noexcept;

        SGCL_API const string& label() const noexcept;

        SGCL_API const vector<byte>& id() const noexcept;

        // The signature of the family (family::signer) as a key of the module
        // of this kind gives it: RSA PKCS #1 v1.5 over SHA-256, ECDSA in DER
        // over the curve's hash (SHA-256 for P-256, SHA-384 for P-384,
        // SHA-512 for P-521), Ed25519 over the message — sign(h, message)
        // with that h. The token's errors as sign's
        SGCL_API expected<vector<byte>, error> sign(span<const byte> message) const;

        // A signature of the message in the form the module's own keys give
        // (RSA PKCS #1 v1.5, ECDSA in DER, Ed25519's 64 bytes): the digest by
        // h made here, the token signing it (CKM_RSA_PKCS over the
        // DigestInfo, CKM_ECDSA over the digest, CKM_EDDSA over the message:
        // h unused). errc::unsupported for a mechanism the token lacks,
        // errc::unavailable for a token gone
        SGCL_API expected<vector<byte>, error> sign(hash_id h, span<const byte> message) const;

        // The same of a digest made by the caller (Ed25519: unsupported)
        SGCL_API expected<vector<byte>, error> sign_digest(hash_id h, span<const byte> digest) const;

        // RSASSA-PSS (CKM_RSA_PKCS_PSS, MGF1 of h, a salt of h's size); errc::unsupported for another key
        SGCL_API expected<vector<byte>, error> sign_pss(hash_id h, span<const byte> message) const;

        SGCL_API async::task<expected<vector<byte>, error>> async_sign(hash_id h, vector<byte> message) const noexcept;

        // sign(message) on the blocking pool
        SGCL_API async::task<expected<vector<byte>, error>> async_sign(vector<byte> message) const noexcept;

        // RSAES-OAEP decryption on the token (CKM_RSA_PKCS_OAEP, MGF1 of h), into plain memory
        SGCL_API expected<secret_bytes, error> decrypt_oaep(hash_id h, span<const byte> ciphertext) const;

        // ECDH with a peer's public key (CKM_ECDH1_DERIVE): the shared
        // secret, read from a derived session object made extractable and
        // destroyed after. The peer is a public key of P-256, P-384 or
        // P-521 (another kind does not compile); errc::invalid_key for a peer
        // of another curve than the token key's
        expected<secret_bytes, error> derive(const req::declares<family::public_key> auto& peer) const
        requires sgcl::detail::OneOf<decltype(peer), p256::public_key, p384::public_key, p521::public_key> {
            return _derive(peer);
        }

    private:
        friend struct detail::Pkcs11Access;

        // The handle's word, for the atomics (core/detail/handle_word.h)
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT private_key(sgcl::detail::FromWord, const tracked_ptr<detail::KeyState>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::KeyState>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::KeyState>& _handle_word() const noexcept {
            return _s;
        }

        // derive of each curve
        SGCL_API expected<secret_bytes, error> _derive(const p256::public_key& peer) const;
        SGCL_API expected<secret_bytes, error> _derive(const p384::public_key& peer) const;
        SGCL_API expected<secret_bytes, error> _derive(const p521::public_key& peer) const;
        tracked_ptr<detail::KeyState> _s;

        SGCL_INLINE_HOT explicit private_key(tracked_ptr<detail::KeyState> s) noexcept
        : _s(std::move(s)) {
        }
    };

    namespace detail {
        struct Pkcs11Access {
            SGCL_INLINE_HOT static module make(tracked_ptr<ModuleState> s) noexcept {
                return module(std::move(s));
            }

            SGCL_INLINE_HOT static session make(tracked_ptr<SessionState> s) noexcept {
                return session(std::move(s));
            }

            SGCL_INLINE_HOT static private_key make(tracked_ptr<KeyState> s) noexcept {
                return private_key(std::move(s));
            }

            SGCL_INLINE_HOT static const tracked_ptr<KeyState>& state(const private_key& k) noexcept {
                return k._s;
            }

            SGCL_INLINE_HOT static const tracked_ptr<SessionState>& state(const session& s) noexcept {
                return s._s;
            }
        };
    }
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::crypto::pkcs11::slot) == 32);
    static_assert(alignof(sgcl::crypto::pkcs11::slot) == 8);
    static_assert(sizeof(sgcl::crypto::pkcs11::token_info) == 40);
    static_assert(alignof(sgcl::crypto::pkcs11::token_info) == 8);
    static_assert(sizeof(sgcl::crypto::pkcs11::object) == 48);
    static_assert(alignof(sgcl::crypto::pkcs11::object) == 8);
    static_assert(sizeof(sgcl::crypto::pkcs11::generate_options) == 48);
    static_assert(alignof(sgcl::crypto::pkcs11::generate_options) == 8);
    static_assert(sizeof(sgcl::crypto::pkcs11::module) == 8);
    static_assert(alignof(sgcl::crypto::pkcs11::module) == 8);
    static_assert(sizeof(sgcl::crypto::pkcs11::session) == 8);
    static_assert(alignof(sgcl::crypto::pkcs11::session) == 8);
    static_assert(sizeof(sgcl::crypto::pkcs11::private_key) == 8);
    static_assert(alignof(sgcl::crypto::pkcs11::private_key) == 8);
}
#endif
// ABI layout end
