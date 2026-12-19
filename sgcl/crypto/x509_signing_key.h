//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/core/family.h>
#include <sgcl/core/req.h>
#include <sgcl/crypto/ed25519.h>
#include <sgcl/crypto/ed448.h>
#include <sgcl/crypto/p256.h>
#include <sgcl/crypto/p384.h>
#include <sgcl/crypto/p521.h>
#include <sgcl/crypto/rsa.h>
#include <sgcl/crypto/x509.h>   // key_kind and the six kinds' keys (x509.h includes this header before its certificate creation)
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/family.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/handle_word.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>

#include <type_traits>
#include <utility>
#include <vector>

// The key certificates, requests, CMS, CAdES, XAdES, JAdES and time stamps
// are signed with (x509::signing_key), in a header of its own: the public
// type of x509.h's certificate creation (x509.h includes this header before
// it), which pkcs12.h, cms.h, tsp.h and the signature formats name (DESIGN
// 1035; RULES §4 "Types": a public type is declared in a public header)
namespace sgcl::inline v1::crypto::pkcs11 {
    class private_key;

    namespace detail {
        struct KeyState;   // src/crypto/pkcs11_state.h (the library's alone)
    }
}

namespace sgcl::inline v1::crypto::detail {
    struct Pkcs12State;   // src/crypto/pkcs12_state.h (the library's alone)
}

namespace sgcl::inline v1::crypto::x509 {
    class signing_key;

    namespace detail {
        struct SignerAccess;
        class SignerUse;
    }

    // A private key a certificate or a request is signed with: a view of
    // one of the module's six kinds, made from the key itself, which must
    // outlive it (as a string_view its string); a key on a PKCS #11 token,
    // whose handle it holds (a copy of the handle: the key lives as long as
    // the signing_key, whatever became of the handle object it was made
    // from; module review D1); or a pkcs12 file's key
    // (pkcs12::signing_key()), whose file it holds: the key lives as long
    // as the signing_key, and each use of it is a use of the file's key
    // against its close() (a closed file's key is crypto::errc::closed, the
    // signing function's error; pkcs12::encode, which has none, throws
    // std::logic_error; a use begun before the close ends on the key it
    // began with).
    // A copy copies the view, or shares the token key's handle or the
    // file's state. It holds tracked words: on a stack or in a managed
    // object, a box elsewhere. ECDSA signs over SHA-256 for P-256, SHA-384
    // for P-384 and SHA-512 for P-521, RSA with PKCS #1 v1.5 over SHA-256,
    // as Go and OpenSSL sign by default
    class signing_key {
    public:
        // A key of the module's six kinds: ECDSA on P-256, P-384 or P-521,
        // Ed25519, Ed448, RSA, or a key on a PKCS #11 token (a key of
        // another kind does not compile). A token's key signs there
        // (pkcs11::private_key::sign); a failure of the token (a closed
        // session, a removed device) is the signing function's error with
        // the token's code and message; its PKCS #8 (pkcs12::encode)
        // std::logic_error: a token's key is not exported. The closed list
        // is asked before the family, as a converting constructor's
        // constraint is (DESIGN 744 point 1, 788)
        template<class K>
        requires sgcl::detail::OneOf<K, p256::private_key, p384::private_key, p521::private_key, ed25519::private_key, ed448::private_key,
                                     rsa::private_key, pkcs11::private_key>
              && req::declares<K, family::signer>
        SGCL_INLINE_HOT signing_key(const K& k) noexcept
        : _kind(_kind_of(k)), _token(std::is_same_v<K, pkcs11::private_key>), _key(_view_of(k)), _token_key(_word_of(k)) {
        }

        SGCL_INLINE_HOT key_kind kind() const noexcept {
            return _kind;
        }

        // The SubjectPublicKeyInfo of the key's public half, in DER (a
        // pkcs12 file's key answers after the file's close(): the public
        // half is no secret; std::logic_error, as for a closed key, from a
        // destructor the collector runs while the file's state dies in the
        // same sweep, DESIGN 1035 round 3)
        SGCL_API vector<byte> public_key_der() const;

    private:
        friend struct detail::SignerAccess;
        friend class detail::SignerUse;

        // The AlgorithmIdentifier of the signature (DER), the signature of
        // the bytes and the PKCS #8, each under the caller's SignerUse,
        // `open` its answer: the token's error, or errc::closed (the PKCS
        // #8 std::logic_error) for a use that is not open
        SGCL_API std::vector<unsigned char> _algorithm_der() const;
        SGCL_API expected<vector<byte>, error> _sign(bool open, span<const byte> data) const;
        SGCL_API secret_bytes _pkcs8_der(bool open) const;

        // The kind of each key the template takes
        SGCL_INLINE_HOT static constexpr key_kind _kind_of(const p256::private_key&) noexcept {
            return key_kind::p256;
        }

        SGCL_INLINE_HOT static constexpr key_kind _kind_of(const p384::private_key&) noexcept {
            return key_kind::p384;
        }

        SGCL_INLINE_HOT static constexpr key_kind _kind_of(const p521::private_key&) noexcept {
            return key_kind::p521;
        }

        SGCL_INLINE_HOT static constexpr key_kind _kind_of(const ed25519::private_key&) noexcept {
            return key_kind::ed25519;
        }

        SGCL_INLINE_HOT static constexpr key_kind _kind_of(const ed448::private_key&) noexcept {
            return key_kind::ed448;
        }

        SGCL_INLINE_HOT static constexpr key_kind _kind_of(const rsa::private_key&) noexcept {
            return key_kind::rsa;
        }

        // A token's key: the kind its public half says
        SGCL_API static key_kind _kind_of(const pkcs11::private_key& k) noexcept;

        // The view of a key of the module's (the key's address), none for a
        // token's: its handle's word is held instead (RULES 3.5)
        template<class K>
        SGCL_INLINE_HOT static const void* _view_of(const K& k) noexcept {
            if constexpr (std::is_same_v<K, pkcs11::private_key>) {
                return nullptr;
            } else {
                return &k;
            }
        }

        template<class K>
        SGCL_INLINE_HOT static tracked_ptr<pkcs11::detail::KeyState> _word_of(const K& k) noexcept {
            if constexpr (std::is_same_v<K, pkcs11::private_key>) {
                return sgcl::detail::HandleWord::word(k);
            } else {
                return nullptr;
            }
        }

        key_kind _kind;
        bool _token = false;
        const void* _key;                                  // a key of the module's: its address (a file's: its key in the file's state)
        tracked_ptr<pkcs11::detail::KeyState> _token_key;  // a token's key: its handle's word
        tracked_ptr<crypto::detail::Pkcs12State> _file;    // a pkcs12 file's key: the file's state, whose gate each use enters
    };

    namespace detail {
        // A use of a signing_key's key: for a pkcs12 file's key, a use of
        // the file's key against its close() (its state's gate), false when
        // the file is closed or its state dies in the sweep running this
        // thread's destructor (the gate's dying test), then nothing of the
        // key or the file is read; always open for the others. Every
        // function that reads a key opens its one use at its entry, before
        // anything reads the key or the file, and answers closed() there;
        // SignerAccess's reads take the use, not the key, so that a read
        // without one does not compile (DESIGN 1035 round 3). Synchronous:
        // never held across a co_await
        class SignerUse {
        public:
            SGCL_INLINE_HOT explicit SignerUse(const signing_key& k) noexcept
            : _k(&k), _stripe(k._file ? _enter(k) : Free) {
            }

            SignerUse(const SignerUse&) = delete;
            SignerUse& operator=(const SignerUse&) = delete;

            SGCL_INLINE_HOT ~SignerUse() {
                if (_stripe < Free) {
                    _leave(*_k, _stripe);
                }
            }

            SGCL_INLINE_HOT explicit operator bool() const noexcept {
                return _stripe != Shut;
            }

            // The key this is a use of
            SGCL_INLINE_HOT const signing_key& key() const noexcept {
                return *_k;
            }

            // The answer of a closed pkcs12 file's key: errc::closed
            SGCL_API static error closed();

        private:
            static constexpr unsigned Shut = ~0u;       // the file is closed (the gate's own answer)
            static constexpr unsigned Free = ~0u - 1;   // a key without a file: no gate

            const signing_key* _k;
            unsigned _stripe;

            SGCL_API static unsigned _enter(const signing_key& k) noexcept;
            SGCL_API static void _leave(const signing_key& k, unsigned stripe) noexcept;
        };

        struct SignerAccess {
            // The kind's AlgorithmIdentifier: nothing of the key read
            SGCL_INLINE_HOT static std::vector<unsigned char> algorithm(const signing_key& k) {
                return k._algorithm_der();
            }

            // The signature of the bytes under the caller's use: a token's
            // failure, errc::closed for a use that is not open
            SGCL_INLINE_HOT static expected<vector<byte>, error> sign(const SignerUse& use, span<const byte> data) {
                return use.key()._sign(bool(use), data);
            }

            // The key's PKCS #8 PrivateKeyInfo (pkcs12, cms), in plain
            // memory, under the caller's use: std::logic_error for a use
            // that is not open and for a token's key
            SGCL_INLINE_HOT static secret_bytes pkcs8(const SignerUse& use) {
                return use.key()._pkcs8_der(bool(use));
            }

            // The key of the module's kind() is, or nullptr for a token's;
            // a pkcs12 file's under the caller's use, which is open
            SGCL_INLINE_HOT static const void* key(const SignerUse& use) noexcept {
                return use.key()._key;
            }

            // Whether the key is a token's (its operations run there)
            SGCL_INLINE_HOT static bool token(const signing_key& k) noexcept {
                return k._token;
            }

            // A pkcs12 file's key: the view of its typed key, bound to the
            // file's state (pkcs12::signing_key)
            SGCL_INLINE_HOT static signing_key of_file(signing_key k, tracked_ptr<crypto::detail::Pkcs12State> file) noexcept {
                k._file = std::move(file);
                return k;
            }
        };
    }
}
