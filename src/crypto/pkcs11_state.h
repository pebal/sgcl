//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the states of the handles of
// sgcl/crypto/pkcs11.h (DESIGN 571), the process's table of initialized
// modules, and the decoding of the attribute values a module hands back,
// which the white-box tests and the fuzz harness read
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/hash_id.h>
#include <sgcl/crypto/pkcs11.h>
#include <sgcl/crypto/x509.h>
#include <src/crypto/detail/pkcs11_abi.h>
#include <sgcl/io/library.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <optional>
#include <condition_variable>
#include <string>
#include <string_view>
#include <vector>

namespace sgcl::inline v1::crypto::pkcs11::detail {
    namespace ck = crypto::detail::ck;

    // A module initialized once for its path in the process: its function
    // list, finalized when the last state holding it goes (or by close()).
    // A managed object, held by the module's states and its sessions'
    // (tracked_ptr) and by the process's registry while it is the path's
    // live initialization. The registry's lock (pkcs11.cpp) guards the
    // path's entry, `holders` and the order of every C_Initialize and
    // C_Finalize; managed memory is never allocated under it (RULES 3.8,
    // DESIGN 685), so the states' destructors, which the sweep runs, take
    // it: the last holder runs C_Finalize under it and clears the path's
    // entry, so that a load after it initializes again and a load beside it
    // waits on the lock (DESIGN 666 addendum 2: a session's destructor
    // closes its session first, the initialization always alive then; a load
    // between a dropped state's death and its sweep shares the live
    // initialization).
    // A module's initialization, shared by its sessions. Every call into the
    // module is a Call (below): it counts itself in `in_flight`, then checks
    // `finalized`; finalize() sets `finalized`, then waits until no call is
    // in flight, then calls C_Finalize. Both orders are sequentially
    // consistent, so either the call sees the flag (and calls nothing) or
    // finalize sees the call (and waits for it): C_Finalize never runs beside
    // a call of another thread (PKCS #11 v2.40 §5.4 leaves that undefined;
    // the review of c1-g13's M2), and a call that starts while a finalize
    // waits is refused at once, never blocked behind it. Three atomic
    // operations a call (fetch_add and a load of `finalized` on entry,
    // fetch_sub on leaving), four for the last one in flight (a load of
    // `finalized` again); the lock and the condition only once a close has
    // begun (the last call in flight after it, a refused one too, takes the
    // lock to wake it)
    struct Initialized {
        ck::FUNCTION_LIST* fl = nullptr;
        bool owned = false;                 // its C_Initialize gave CKR_OK: ours to finalize (not CKR_CRYPTOKI_ALREADY_INITIALIZED)
        std::atomic<bool> finalized{false};
        std::atomic<size_t> in_flight{0};
        std::mutex idle_mutex;
        std::condition_variable idle;
        size_t holders = 0;                 // the module and session states holding it (the registry's lock)
        // plain: a name (the module's path) (DESIGN 886)
        std::string path;                   // its entry in the registry

        // close(): no call starts from here on; the calls in flight end,
        // then C_Finalize under the registry's lock (the first close only)
        SGCL_API void finalize() noexcept;

        // A call ends: the last one wakes a finalize that waits
        void leave() noexcept {
            if (in_flight.fetch_sub(1) == 1 && finalized.load()) {
                std::lock_guard<std::mutex> lock(idle_mutex);
                idle.notify_all();
            }
        }
    };

    // A call into the module, counted while it runs; false when the module
    // is finalized (or a finalize waits), and then nothing is called
    class Call {
    public:
        explicit Call(Initialized& i) noexcept
        : _i(i) {
            _i.in_flight.fetch_add(1);
            _open = !_i.finalized.load();
        }

        Call(const Call&) = delete;
        Call& operator=(const Call&) = delete;

        ~Call() {
            _i.leave();
        }

        explicit operator bool() const noexcept {
            return _open;
        }

    private:
        Initialized& _i;
        bool _open = false;
    };

    // Test hooks (DESIGN 685, one definition each, in the library): fn(arg)
    // run under the registry's lock; and the managed allocations made under
    // that lock since the process began, every section of it counted on its
    // own thread (the engine's count of the thread's allocations, which only
    // code built with assertions keeps: tests/crypto/assert/pkcs11_cases.cpp
    // builds pkcs11.cpp so, the library's Release build counts nothing and
    // answers 0)
    SGCL_API void pkcs11_with_registry_locked(void (*fn)(void*), void* arg) noexcept;
    SGCL_API size_t pkcs11_registry_allocations() noexcept;

    struct ModuleState {
        io::library lib;
        tracked_ptr<Initialized> init;   // shared by the module's sessions, counted in its holders
        std::string path;   // plain: a name (the module's path) (DESIGN 886)

        ~ModuleState();
    };

    struct SessionState {
        explicit SessionState(const module& m) noexcept
        : mod(m) {
        }

        // qualified: a line that begins with `module` is a module declaration
        // to a compiler of C++20 modules (Homebrew's clang)
        pkcs11::module mod;
        tracked_ptr<Initialized> init;
        ck::SESSION_HANDLE handle = 0;
        ck::SLOT_ID slot = 0;
        std::mutex mutex;                    // one operation at a time
        bool closed = false;

        ~SessionState();
    };

    struct KeyState {
        explicit KeyState(const session& s) noexcept
        : sess(s) {
        }

        session sess;
        ck::OBJECT_HANDLE handle = 0;
        x509::key_kind kind = x509::key_kind::none;
        x509::public_key pub;
        string label;
        vector<byte> id;
    };

    // The error of a return value: CKR_PIN_INCORRECT errc::authentication;
    // a token locked, absent, removed, a session gone, a device error
    // errc::unavailable; a mechanism or key type the token does not have
    // errc::unsupported; others errc::unavailable, the CKR named
    SGCL_API error rv_error(ck::RV rv, const char* what);

    SGCL_API const char* rv_name(ck::RV rv) noexcept;

    // --- the values a module hands back, decoded (fuzzed: pkcs11_attr_fuzz) ---

    // The kind of a key of CKA_KEY_TYPE and CKA_EC_PARAMS: a named curve
    // (P-256, P-384, P-521) or Ed25519 (its OID, or the PrintableString
    // "edwards25519" of v3.0); none for anything else
    SGCL_API x509::key_kind kind_of(ck::KEY_TYPE type, const std::vector<uint8_t>& ec_params) noexcept;

    // A CKA_EC_POINT: the point, of n bytes, as a DER OCTET STRING around it
    // (the specification's) or bare (some tokens'); nullopt for neither
    SGCL_API std::optional<std::vector<uint8_t>> ec_point_of(const std::vector<uint8_t>& value, size_t n) noexcept;

    // The SubjectPublicKeyInfo of a key's public attributes: RSA's modulus
    // and exponent, or an EC or Ed25519 point; empty for what does not read
    SGCL_API vector<byte> spki_of(x509::key_kind kind, const std::vector<uint8_t>& modulus, const std::vector<uint8_t>& exponent,
                                  const std::vector<uint8_t>& ec_point);

    // The x509::public_key of a SubjectPublicKeyInfo
    SGCL_API expected<x509::public_key, error> public_key_of_spki(span<const byte> spki) noexcept;

    // An ECDSA signature of r || s (2 n bytes) as a DER SEQUENCE of two INTEGERs
    SGCL_API vector<byte> ecdsa_der_of_raw(const uint8_t* rs, size_t two_n);

    // The DigestInfo of a digest (RFC 8017 §9.2): the prefix of h and the digest
    SGCL_API std::vector<uint8_t> digest_info(hash_id h, span<const byte> digest);

    // An RFC 7512 URI's attributes (percent-decoded): token, object, id,
    // module-path; nullptr, or why the URI does not read: a percent-escape
    // that is not one, an attribute without '=', what RFC 7512 §2.3 and
    // §2.4 leave invalid (an attribute of the path given twice, a query
    // attribute of the RFC's four given twice, a type that is not one of
    // its five values, an empty or non-numeric slot-id or library-version,
    // both pin-source and pin-value). An empty value of an attribute whose
    // grammar allows one (token, object, id, ...) matches the empty value
    // (rfc7512.txt:475-477); an empty module-path is given (not a path)
    struct Uri {
        std::string token;
        std::string object;
        std::vector<uint8_t> id;
        std::string module_path;
        std::string type;
        bool has_token = false, has_object = false, has_id = false, has_module_path = false;
    };

    SGCL_API const char* parse_uri(std::string_view uri, Uri& out) noexcept;

    // x509::signing_key of a token's key: its SubjectPublicKeyInfo, and a
    // signature of the data as the module's own keys of its kind sign for
    // a certificate (the token's error as it is: the signing function's
    // error)
    SGCL_API vector<byte> token_public_key_der(const private_key& k);

    SGCL_API expected<vector<byte>, error> token_sign_x509(const private_key& k, span<const byte> data);
}
