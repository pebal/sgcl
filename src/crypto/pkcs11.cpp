//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/crypto/pkcs11.h: a Cryptoki module driven through the
// function list it gives (detail/pkcs11_abi.h, from the specification)
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/hash_id.h>
#include <sgcl/crypto/p256.h>
#include <sgcl/crypto/p384.h>
#include <sgcl/crypto/p521.h>
#include <sgcl/crypto/pkcs11.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/crypto/x509.h>
#include <sgcl/crypto/x509_signing_key.h>
#include <src/crypto/detail/pkcs11_abi.h>
#include <src/crypto/pkcs11_state.h>
#include <sgcl/async/blocking.h>
#include <sgcl/crypto/ed25519.h>
#include <sgcl/crypto/rsa.h>
#include <sgcl/crypto/sha1.h>
#include <sgcl/core/detail/memory_counters.h>   // IWYU pragma: keep (needed by the build with assertions)
#include <sgcl/core/detail/park.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/root_ptr.h>
#include <sgcl/core/sorted_map.h>
#include <sgcl/encoding/asn1.h>
#include <sgcl/io/library.h>
#include <sgcl/io/path.h>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <new>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace sgcl::inline v1::crypto::x509::detail {
    // The public key of a token's key, made as a certificate's is
    struct PublicKeyAccess {
        static public_key make(public_key::value_type v, string algorithm) {
            public_key k;
            k._key = std::move(v);
            k._algorithm = std::move(algorithm);
            return k;
        }
    };
}

namespace sgcl::inline v1::crypto::pkcs11::detail {
    namespace {
        using encoding::asn1;

        // The registry's lock: the entries of the paths, the counts of their
        // holders and the order of every C_Initialize and C_Finalize in the
        // process (a load never initializes beside a finalization, nor two
        // loads at once). Taken by load, open, close and the states'
        // destructors, which the sweep runs, so managed memory is never
        // allocated under it (RULES 3.8, DESIGN 685): an allocation at the
        // memory ceiling waits for a sweep. What a load needs is made before
        // it is taken and only published under it
        std::mutex& registry_mutex() {
            static std::mutex m;
            return m;
        }

        // A close of a path ends (its C_Finalize returned): the loads that
        // wait for it go on
        std::condition_variable& registry_closed() {
            static std::condition_variable c;
            return c;
        }

        // Builds with assertions: the managed allocations of this thread
        // made under the lock (pkcs11_registry_allocations)
        constinit std::atomic<size_t> allocations_under_lock{0};

        // The lock held; in a build with assertions it counts the managed
        // allocations its section makes on this thread (the engine's count,
        // memory_counters.h; a wait inside lets the lock go and allocates
        // nothing either)
        class RegistryLock {
        public:
            RegistryLock()
            : _lock(registry_mutex()) {
#if !defined(NDEBUG)
                _at = sgcl::detail::debug_thread_allocations.count;
#endif
            }

            RegistryLock(const RegistryLock&) = delete;
            RegistryLock& operator=(const RegistryLock&) = delete;

            ~RegistryLock() {
#if !defined(NDEBUG)
                if (const size_t n = sgcl::detail::debug_thread_allocations.count - _at) {
                    allocations_under_lock.fetch_add(n, std::memory_order_relaxed);
                }
#endif
            }

            std::unique_lock<std::mutex>& lock() noexcept {
                return _lock;
            }

        private:
            std::unique_lock<std::mutex> _lock;
#if !defined(NDEBUG)
            size_t _at = 0;
#endif
        };

        // The registry, a managed object held from static storage by a root
        // that lives as long as the process (its target reaches nothing
        // back): one entry a path loaded, holding the path's live
        // initialization or null (none, or the last one finalized); an
        // entry stays once made (one a path, as many as the program's
        // paths), so that a load of a path known already publishes by a
        // store, and only a new path's load inserts a node, which it made
        // before the lock. The tree's header is made with the registry (the
        // first insertion into an empty tree makes it), so that no insertion
        // under the lock allocates
        struct Registry {
            using Map = sorted_map<std::string, tracked_ptr<Initialized>>;

            Registry() {
                by_path.emplace(std::string(), nullptr);
                by_path.clear();   // the header stays
            }

            Map by_path;
        };

        // Made by the first load, before its lock is taken
        Registry& registry() {
            static root_ptr<Registry>* r = new root_ptr<Registry>(make_tracked<Registry>());   // never destroyed
            return **r;
        }

        // The path's entry once no close of it is under way (non-null and
        // finalized: close() set the flag and has not yet finalized under
        // the lock): the wait lets the lock go, parked (RULES 3.15a), so that
        // the sweep's destructors take it meanwhile. end() for a path never
        // loaded; a non-null entry after it is the path's live initialization
        Registry::Map::iterator settled(RegistryLock& lock, Registry::Map& by_path, const std::string& path) {
            auto it = by_path.find(path);
            while (it != by_path.end() && it->second && it->second->finalized.load()) {
                sgcl::detail::parked([&] { registry_closed().wait(lock.lock()); });
                it = by_path.find(path);
            }
            return it;
        }

        // A session's state takes the initialization of the module state it
        // is opened from (which holds it): one holder more
        void hold(Initialized& i) noexcept {
            RegistryLock lock;
            ++i.holders;
        }

        // A state lets it go (its destructor, which the sweep runs; under the
        // lock, which nothing allocates under): the last holder of an
        // initialization no close has finalized runs C_Finalize and clears
        // the path's entry. No call is in flight then: every call goes through
        // a state that holds it. The registry's entry keeps a live
        // initialization alive, so if_alive gives it; one whose holders all
        // die in this sweep with it was closed already (its entry cleared by
        // close()) and needs nothing
        void release(const tracked_ptr<Initialized>& init) noexcept {
            tracked_ptr<Initialized> i = init.if_alive();
            if (!i) {
                return;
            }
            Registry& reg = registry();
            RegistryLock lock;
            if (--i->holders != 0 || i->finalized.exchange(true)) {
                return;   // held by others, or a close finalizes it (and clears its entry)
            }
            if (i->owned) {
                i->fl->C_Finalize(nullptr);
            }
            if (auto it = reg.by_path.find(i->path); it != reg.by_path.end() && it->second == i) {
                it->second = nullptr;
            }
        }

        error fail(errc code, const std::string& what) {
            return error(code, string("sgcl::crypto::pkcs11: " + what));
        }

        constexpr size_t MaxAttribute = 1 << 20;   // a value a module hands back, at most
        constexpr size_t MaxObjects = 1 << 16;     // objects a listing takes, at most

        std::string trimmed(const unsigned char* p, size_t n) {
            while (n > 0 && (p[n - 1] == ' ' || p[n - 1] == 0)) {
                --n;
            }
            return std::string(reinterpret_cast<const char*>(p), n);
        }

        const std::vector<uint8_t> P256{0x06, 0x08, 0x2a, 0x86, 0x48, 0xce, 0x3d, 0x03, 0x01, 0x07};
        const std::vector<uint8_t> P384{0x06, 0x05, 0x2b, 0x81, 0x04, 0x00, 0x22};
        const std::vector<uint8_t> P521{0x06, 0x05, 0x2b, 0x81, 0x04, 0x00, 0x23};
        const std::vector<uint8_t> Ed25519Oid{0x06, 0x03, 0x2b, 0x65, 0x70};

        size_t field_size(x509::key_kind k) noexcept {
            return k == x509::key_kind::p256 ? 32 : k == x509::key_kind::p384 ? 48 : k == x509::key_kind::p521 ? 66 : 0;
        }

        ck::MECHANISM_TYPE hash_mechanism(hash_id h) noexcept {
            switch (h) {
                case hash_id::sha1: return ck::M_SHA_1;
                case hash_id::sha224: return ck::M_SHA224;
                case hash_id::sha256: return ck::M_SHA256;
                case hash_id::sha384: return ck::M_SHA384;
                case hash_id::sha512: return ck::M_SHA512;
                default: return ~ck::MECHANISM_TYPE(0);
            }
        }

        ck::ULONG mgf_of(hash_id h) noexcept {
            switch (h) {
                case hash_id::sha1: return ck::G_MGF1_SHA1;
                case hash_id::sha224: return ck::G_MGF1_SHA224;
                case hash_id::sha256: return ck::G_MGF1_SHA256;
                case hash_id::sha384: return ck::G_MGF1_SHA384;
                case hash_id::sha512: return ck::G_MGF1_SHA512;
                default: return 0;
            }
        }

        bool sha2_or_sha1(hash_id h) noexcept {
            return h == hash_id::sha1 || h == hash_id::sha224 || h == hash_id::sha256 || h == hash_id::sha384 || h == hash_id::sha512;
        }

        // A session's call: the module's function list, the session's lock
        // held, a closed session or a finalized module refused first
        template<class F>
        ck::RV with_session(SessionState& s, F&& f) {
            std::lock_guard<std::mutex> lock(s.mutex);
            const Call call(*s.init);
            if (s.closed || !call) {
                return ck::SESSION_CLOSED;
            }
            return f(*s.init->fl, s.handle);
        }

        // An attribute's value, its length asked first; nullopt for one the
        // object does not have, cannot reveal, or past MaxAttribute
        std::optional<std::vector<uint8_t>> attribute(ck::FUNCTION_LIST& fl, ck::SESSION_HANDLE h, ck::OBJECT_HANDLE o, ck::ATTRIBUTE_TYPE t) {
            ck::ATTRIBUTE a{t, nullptr, 0};
            if (fl.C_GetAttributeValue(h, o, &a, 1) != ck::OK || a.ulValueLen == ck::UNAVAILABLE_INFORMATION || a.ulValueLen > MaxAttribute) {
                return std::nullopt;
            }
            std::vector<uint8_t> v(a.ulValueLen);
            a.pValue = v.data();
            if (fl.C_GetAttributeValue(h, o, &a, 1) != ck::OK || a.ulValueLen > v.size()) {
                return std::nullopt;
            }
            v.resize(a.ulValueLen);
            return v;
        }

        std::optional<ck::ULONG> ulong_attribute(ck::FUNCTION_LIST& fl, ck::SESSION_HANDLE h, ck::OBJECT_HANDLE o, ck::ATTRIBUTE_TYPE t) {
            ck::ULONG v = 0;
            ck::ATTRIBUTE a{t, &v, sizeof v};
            if (fl.C_GetAttributeValue(h, o, &a, 1) != ck::OK || a.ulValueLen != sizeof v) {
                return std::nullopt;
            }
            return v;
        }

        // The objects matching the template, MaxObjects at most
        ck::RV find(ck::FUNCTION_LIST& fl, ck::SESSION_HANDLE h, ck::ATTRIBUTE* tmpl, ck::ULONG n, std::vector<ck::OBJECT_HANDLE>& out) {
            ck::RV rv = fl.C_FindObjectsInit(h, tmpl, n);
            if (rv != ck::OK) {
                return rv;
            }
            ck::OBJECT_HANDLE batch[64];
            for (;;) {
                ck::ULONG got = 0;
                rv = fl.C_FindObjects(h, batch, 64, &got);
                if (rv != ck::OK || got == 0 || got > 64) {
                    break;
                }
                out.insert(out.end(), batch, batch + got);
                if (out.size() > MaxObjects) {
                    rv = ck::DEVICE_MEMORY;
                    break;
                }
            }
            const ck::RV fin = fl.C_FindObjectsFinal(h);
            return rv != ck::OK ? rv : fin;
        }

        x509::key_kind kind_of_object(ck::FUNCTION_LIST& fl, ck::SESSION_HANDLE h, ck::OBJECT_HANDLE o) {
            auto t = ulong_attribute(fl, h, o, ck::A_KEY_TYPE);
            if (!t) {
                return x509::key_kind::none;
            }
            auto params = attribute(fl, h, o, ck::A_EC_PARAMS);
            return kind_of(*t, params ? *params : std::vector<uint8_t>());
        }

        // The public half of a private key: a public key object or a
        // certificate of its CKA_ID, else its own public attributes
        vector<byte> find_public(ck::FUNCTION_LIST& fl, ck::SESSION_HANDLE h, ck::OBJECT_HANDLE priv, x509::key_kind kind, const std::vector<uint8_t>& id) {
            auto from = [&](ck::OBJECT_HANDLE o) -> vector<byte> {
                auto modulus = attribute(fl, h, o, ck::A_MODULUS);
                auto exponent = attribute(fl, h, o, ck::A_PUBLIC_EXPONENT);
                auto point = attribute(fl, h, o, ck::A_EC_POINT);
                return spki_of(kind, modulus ? *modulus : std::vector<uint8_t>(), exponent ? *exponent : std::vector<uint8_t>(),
                               point ? *point : std::vector<uint8_t>());
            };
            if (!id.empty()) {
                ck::OBJECT_CLASS cls = ck::O_PUBLIC_KEY;
                ck::ATTRIBUTE t[2] = {{ck::A_CLASS, &cls, sizeof cls}, {ck::A_ID, const_cast<uint8_t*>(id.data()), ck::ULONG(id.size())}};
                std::vector<ck::OBJECT_HANDLE> found;
                if (find(fl, h, t, 2, found) == ck::OK && !found.empty()) {
                    auto spki = from(found[0]);
                    if (!spki.empty()) {
                        return spki;
                    }
                }
                cls = ck::O_CERTIFICATE;
                found.clear();
                if (find(fl, h, t, 2, found) == ck::OK && !found.empty()) {
                    if (auto der = attribute(fl, h, found[0], ck::A_VALUE)) {
                        if (auto c = x509::certificate::parse(span<const byte>(reinterpret_cast<const byte*>(der->data()), der->size()))) {
                            auto spki = c->raw_subject_public_key_info();
                            return vector<byte>(spki.data(), spki.data() + spki.size());
                        }
                    }
                }
            }
            return from(priv);
        }

        expected<private_key, error> key_of(const session& sess, SessionState& s, ck::OBJECT_HANDLE o) {
            auto st = make_tracked<KeyState>(sess);
            st->handle = o;
            std::vector<uint8_t> id;
            std::string label;
            vector<byte> spki;
            const ck::RV rv = with_session(s, [&](ck::FUNCTION_LIST& fl, ck::SESSION_HANDLE h) {
                st->kind = kind_of_object(fl, h, o);
                if (auto v = attribute(fl, h, o, ck::A_ID)) {
                    id = *v;
                }
                if (auto v = attribute(fl, h, o, ck::A_LABEL)) {
                    label.assign(v->begin(), v->end());
                }
                if (st->kind != x509::key_kind::none) {
                    spki = find_public(fl, h, o, st->kind, id);
                }
                return ck::OK;
            });
            if (rv != ck::OK) {
                return unexpected(rv_error(rv, "reading a key"));
            }
            if (st->kind == x509::key_kind::none) {
                return unexpected(fail(errc::unsupported, "a private key of a kind the module does not have"));
            }
            auto pub = public_key_of_spki(spki);
            if (!pub) {
                return unexpected(fail(errc::invalid_key, "a key whose public half is nowhere on the token"));
            }
            st->pub = std::move(*pub);
            st->label = string(label);
            st->id = vector<byte>(reinterpret_cast<const byte*>(id.data()), reinterpret_cast<const byte*>(id.data()) + id.size());
            return Pkcs11Access::make(std::move(st));
        }

        SessionState& state_of(const tracked_ptr<SessionState>& p) {
            return *p;
        }

        // The DER of a namedCurve or Ed25519's OID: CKA_EC_PARAMS of a key to
        // make; called only with the kinds generate makes (P-256, P-384,
        // P-521, Ed25519), any other an empty value
        const std::vector<uint8_t>& params_of(x509::key_kind k) {
            static const std::vector<uint8_t> none;
            switch (k) {
                case x509::key_kind::p256: return P256;
                case x509::key_kind::p384: return P384;
                case x509::key_kind::p521: return P521;
                case x509::key_kind::ed25519: return Ed25519Oid;
                default: return none;
            }
        }

        // A DER INTEGER of a big-endian magnitude, shortest
        void put_integer(std::vector<uint8_t>& out, const uint8_t* p, size_t n) {
            while (n > 1 && p[0] == 0) {
                ++p;
                --n;
            }
            const bool pad = n > 0 && (p[0] & 0x80);
            const size_t len = n + (pad ? 1 : 0);
            out.push_back(0x02);
            if (len < 0x80) {
                out.push_back(uint8_t(len));
            } else {
                out.push_back(0x81);
                out.push_back(uint8_t(len));
            }
            if (pad) {
                out.push_back(0);
            }
            out.insert(out.end(), p, p + n);
        }
    }

    void Initialized::finalize() noexcept {
        const bool first = !finalized.exchange(true);   // no call starts from here on
        {
            // the calls in flight end first, outside the registry's lock (a
            // call may allocate managed memory: at the ceiling it waits for a
            // sweep, whose destructors take that lock)
            std::unique_lock<std::mutex> lock(idle_mutex);
            while (in_flight.load() != 0) {
                sgcl::detail::parked([&] { idle.wait(lock); });
            }
        }
        if (!first) {
            return;   // the first one finalizes
        }
        Registry& reg = registry();
        {
            RegistryLock lock;   // never beside another load's C_Initialize
            if (owned) {
                fl->C_Finalize(nullptr);
            }
            if (auto it = reg.by_path.find(path); it != reg.by_path.end() && it->second.get() == this) {
                it->second = nullptr;   // a load of the path waiting for this close initializes again
            }
        }
        registry_closed().notify_all();
    }

    ModuleState::~ModuleState() {
        release(init);
    }

    SessionState::~SessionState() {
        // the session closed first: the registry keeps the initialization
        // alive while this state is one of its holders (if_alive, as a
        // destructor in a sweep reads a member)
        if (tracked_ptr<Initialized> i = closed ? nullptr : init.if_alive()) {
            const Call call(*i);   // C_Finalize waits for it, or it sees the module finalized
            if (call) {
                i->fl->C_CloseSession(handle);
            }
        }
        release(init);
    }

    const char* rv_name(ck::RV rv) noexcept {
        switch (rv) {
            case ck::OK: return "CKR_OK";
            case ck::CANCEL: return "CKR_CANCEL";
            case ck::HOST_MEMORY: return "CKR_HOST_MEMORY";
            case ck::SLOT_ID_INVALID: return "CKR_SLOT_ID_INVALID";
            case ck::GENERAL_ERROR: return "CKR_GENERAL_ERROR";
            case ck::FUNCTION_FAILED: return "CKR_FUNCTION_FAILED";
            case ck::ARGUMENTS_BAD: return "CKR_ARGUMENTS_BAD";
            case ck::ATTRIBUTE_SENSITIVE: return "CKR_ATTRIBUTE_SENSITIVE";
            case ck::ATTRIBUTE_TYPE_INVALID: return "CKR_ATTRIBUTE_TYPE_INVALID";
            case ck::ATTRIBUTE_VALUE_INVALID: return "CKR_ATTRIBUTE_VALUE_INVALID";
            case ck::DATA_INVALID: return "CKR_DATA_INVALID";
            case ck::DATA_LEN_RANGE: return "CKR_DATA_LEN_RANGE";
            case ck::DEVICE_ERROR: return "CKR_DEVICE_ERROR";
            case ck::DEVICE_MEMORY: return "CKR_DEVICE_MEMORY";
            case ck::DEVICE_REMOVED: return "CKR_DEVICE_REMOVED";
            case ck::ENCRYPTED_DATA_INVALID: return "CKR_ENCRYPTED_DATA_INVALID";
            case ck::ENCRYPTED_DATA_LEN_RANGE: return "CKR_ENCRYPTED_DATA_LEN_RANGE";
            case ck::FUNCTION_CANCELED: return "CKR_FUNCTION_CANCELED";
            case ck::FUNCTION_NOT_SUPPORTED: return "CKR_FUNCTION_NOT_SUPPORTED";
            case ck::KEY_HANDLE_INVALID: return "CKR_KEY_HANDLE_INVALID";
            case ck::KEY_SIZE_RANGE: return "CKR_KEY_SIZE_RANGE";
            case ck::KEY_TYPE_INCONSISTENT: return "CKR_KEY_TYPE_INCONSISTENT";
            case ck::KEY_FUNCTION_NOT_PERMITTED: return "CKR_KEY_FUNCTION_NOT_PERMITTED";
            case ck::MECHANISM_INVALID: return "CKR_MECHANISM_INVALID";
            case ck::MECHANISM_PARAM_INVALID: return "CKR_MECHANISM_PARAM_INVALID";
            case ck::OBJECT_HANDLE_INVALID: return "CKR_OBJECT_HANDLE_INVALID";
            case ck::OPERATION_ACTIVE: return "CKR_OPERATION_ACTIVE";
            case ck::OPERATION_NOT_INITIALIZED: return "CKR_OPERATION_NOT_INITIALIZED";
            case ck::PIN_INCORRECT: return "CKR_PIN_INCORRECT";
            case ck::PIN_INVALID: return "CKR_PIN_INVALID";
            case ck::PIN_LEN_RANGE: return "CKR_PIN_LEN_RANGE";
            case ck::PIN_EXPIRED: return "CKR_PIN_EXPIRED";
            case ck::PIN_LOCKED: return "CKR_PIN_LOCKED";
            case ck::SESSION_CLOSED: return "CKR_SESSION_CLOSED";
            case ck::SESSION_COUNT: return "CKR_SESSION_COUNT";
            case ck::SESSION_HANDLE_INVALID: return "CKR_SESSION_HANDLE_INVALID";
            case ck::SESSION_READ_ONLY: return "CKR_SESSION_READ_ONLY";
            case ck::SIGNATURE_INVALID: return "CKR_SIGNATURE_INVALID";
            case ck::SIGNATURE_LEN_RANGE: return "CKR_SIGNATURE_LEN_RANGE";
            case ck::TEMPLATE_INCOMPLETE: return "CKR_TEMPLATE_INCOMPLETE";
            case ck::TEMPLATE_INCONSISTENT: return "CKR_TEMPLATE_INCONSISTENT";
            case ck::TOKEN_NOT_PRESENT: return "CKR_TOKEN_NOT_PRESENT";
            case ck::TOKEN_NOT_RECOGNIZED: return "CKR_TOKEN_NOT_RECOGNIZED";
            case ck::TOKEN_WRITE_PROTECTED: return "CKR_TOKEN_WRITE_PROTECTED";
            case ck::USER_ALREADY_LOGGED_IN: return "CKR_USER_ALREADY_LOGGED_IN";
            case ck::USER_NOT_LOGGED_IN: return "CKR_USER_NOT_LOGGED_IN";
            case ck::USER_PIN_NOT_INITIALIZED: return "CKR_USER_PIN_NOT_INITIALIZED";
            case ck::USER_TYPE_INVALID: return "CKR_USER_TYPE_INVALID";
            case ck::RANDOM_NO_RNG: return "CKR_RANDOM_NO_RNG";
            case ck::BUFFER_TOO_SMALL: return "CKR_BUFFER_TOO_SMALL";
            case ck::CRYPTOKI_NOT_INITIALIZED: return "CKR_CRYPTOKI_NOT_INITIALIZED";
            case ck::CRYPTOKI_ALREADY_INITIALIZED: return "CKR_CRYPTOKI_ALREADY_INITIALIZED";
            default: return nullptr;
        }
    }

    error rv_error(ck::RV rv, const char* what) {
        errc code = errc::unavailable;
        if (rv == ck::PIN_INCORRECT) {
            code = errc::authentication;
        } else if (rv == ck::MECHANISM_INVALID || rv == ck::KEY_TYPE_INCONSISTENT || rv == ck::FUNCTION_NOT_SUPPORTED || rv == ck::MECHANISM_PARAM_INVALID ||
                   rv == ck::KEY_FUNCTION_NOT_PERMITTED) {
            code = errc::unsupported;
        }
        std::string m = what;
        m += ": ";
        if (rv == ck::SESSION_CLOSED) {
            m += "the session or the module is closed (CKR_SESSION_CLOSED)";
        } else if (const char* n = rv_name(rv)) {
            m += n;
        } else {
            char hex[32];
            std::snprintf(hex, sizeof hex, "CKR 0x%lx", static_cast<unsigned long>(rv));
            m += hex;
        }
        return fail(code, m);
    }

    x509::key_kind kind_of(ck::KEY_TYPE type, const std::vector<uint8_t>& ec_params) noexcept {
        if (type == ck::K_RSA) {
            return x509::key_kind::rsa;
        }
        if (type == ck::K_EC) {
            return ec_params == P256 ? x509::key_kind::p256 : ec_params == P384 ? x509::key_kind::p384 : ec_params == P521 ? x509::key_kind::p521 : x509::key_kind::none;
        }
        if (type == ck::K_EC_EDWARDS) {
            static const std::vector<uint8_t> printable{0x13, 0x0c, 'e', 'd', 'w', 'a', 'r', 'd', 's', '2', '5', '5', '1', '9'};
            return ec_params == Ed25519Oid || ec_params == printable ? x509::key_kind::ed25519 : x509::key_kind::none;
        }
        return x509::key_kind::none;
    }

    std::optional<std::vector<uint8_t>> ec_point_of(const std::vector<uint8_t>& v, size_t n) noexcept {
        try {
            if (v.size() >= 2 && v[0] == 0x04) {
                size_t len = 0, at = 2;
                if (v[1] < 0x80) {
                    len = v[1];
                } else if (v[1] == 0x81 && v.size() >= 3) {
                    len = v[2];
                    at = 3;
                } else {
                    len = SIZE_MAX;
                }
                if (len == n && at + len == v.size()) {
                    return std::vector<uint8_t>(v.begin() + ptrdiff_t(at), v.end());
                }
            }
            if (v.size() == n) {
                return v;
            }
            return std::nullopt;
        } catch (...) {
            return std::nullopt;
        }
    }

    vector<byte> spki_of(x509::key_kind kind, const std::vector<uint8_t>& modulus, const std::vector<uint8_t>& exponent, const std::vector<uint8_t>& point) {
        auto bytes = [](const std::vector<uint8_t>& v) { return span<const byte>(reinterpret_cast<const byte*>(v.data()), v.size()); };
        if (kind == x509::key_kind::rsa) {
            if (modulus.empty() || exponent.empty() || exponent.size() > 8) {
                return {};
            }
            uint64_t e = 0;
            for (uint8_t b : exponent) {
                e = e << 8 | b;
            }
            auto k = crypto::rsa::public_key::from_modulus(bytes(modulus), e);
            return k ? k->to_pkix_der() : vector<byte>();
        }
        if (kind == x509::key_kind::ed25519) {
            auto p = ec_point_of(point, 32);
            if (!p) {
                return {};
            }
            auto k = crypto::ed25519::public_key::from_bytes(bytes(*p));
            return k ? k->to_pkix_der() : vector<byte>();
        }
        const size_t f = field_size(kind);
        if (f == 0) {
            return {};
        }
        auto p = ec_point_of(point, 1 + 2 * f);
        if (!p) {
            return {};
        }
        if (kind == x509::key_kind::p256) {
            auto k = crypto::p256::public_key::from_bytes(bytes(*p));
            return k ? k->to_pkix_der() : vector<byte>();
        }
        if (kind == x509::key_kind::p384) {
            auto k = crypto::p384::public_key::from_bytes(bytes(*p));
            return k ? k->to_pkix_der() : vector<byte>();
        }
        auto k = crypto::p521::public_key::from_bytes(bytes(*p));
        return k ? k->to_pkix_der() : vector<byte>();
    }

    expected<x509::public_key, error> public_key_of_spki(span<const byte> spki) noexcept {
        try {
            using PKA = x509::detail::PublicKeyAccess;
            using V = x509::public_key::value_type;
            if (spki.empty()) {
                return unexpected(fail(errc::invalid_key, "no public key"));
            }
            if (auto k = crypto::rsa::public_key::from_pkix_der(spki)) {
                return PKA::make(V(std::in_place_index<1>, std::move(*k)), string("1.2.840.113549.1.1.1"));
            }
            if (auto k = crypto::p256::public_key::from_pkix_der(spki)) {
                return PKA::make(V(std::in_place_index<2>, std::move(*k)), string("1.2.840.10045.2.1"));
            }
            if (auto k = crypto::p384::public_key::from_pkix_der(spki)) {
                return PKA::make(V(std::in_place_index<3>, std::move(*k)), string("1.2.840.10045.2.1"));
            }
            if (auto k = crypto::ed25519::public_key::from_pkix_der(spki)) {
                return PKA::make(V(std::in_place_index<4>, std::move(*k)), string("1.3.101.112"));
            }
            if (auto k = crypto::p521::public_key::from_pkix_der(spki)) {
                return PKA::make(V(std::in_place_index<5>, std::move(*k)), string("1.2.840.10045.2.1"));
            }
            return unexpected(fail(errc::invalid_key, "a public key that does not read"));
        } catch (const std::bad_alloc&) {
            throw;
        } catch (...) {
            return unexpected(fail(errc::invalid_key, "a public key that does not read"));
        }
    }

    vector<byte> ecdsa_der_of_raw(const uint8_t* rs, size_t two_n) {
        const size_t n = two_n / 2;
        std::vector<uint8_t> body;
        put_integer(body, rs, n);
        put_integer(body, rs + n, n);
        std::vector<uint8_t> out{0x30};
        if (body.size() < 0x80) {
            out.push_back(uint8_t(body.size()));
        } else {
            out.push_back(0x81);
            out.push_back(uint8_t(body.size()));
        }
        out.insert(out.end(), body.begin(), body.end());
        return vector<byte>(reinterpret_cast<const byte*>(out.data()), reinterpret_cast<const byte*>(out.data()) + out.size());
    }

    std::vector<uint8_t> digest_info(hash_id h, span<const byte> digest) {
        // RFC 8017 §9.2, note 1: the DER of DigestInfo before the digest
        static const uint8_t sha1[] = {0x30, 0x21, 0x30, 0x09, 0x06, 0x05, 0x2b, 0x0e, 0x03, 0x02, 0x1a, 0x05, 0x00, 0x04, 0x14};
        static const uint8_t sha224[] = {0x30, 0x2d, 0x30, 0x0d, 0x06, 0x09, 0x60, 0x86, 0x48, 0x01, 0x65, 0x03, 0x04, 0x02, 0x04, 0x05, 0x00, 0x04, 0x1c};
        static const uint8_t sha256[] = {0x30, 0x31, 0x30, 0x0d, 0x06, 0x09, 0x60, 0x86, 0x48, 0x01, 0x65, 0x03, 0x04, 0x02, 0x01, 0x05, 0x00, 0x04, 0x20};
        static const uint8_t sha384[] = {0x30, 0x41, 0x30, 0x0d, 0x06, 0x09, 0x60, 0x86, 0x48, 0x01, 0x65, 0x03, 0x04, 0x02, 0x02, 0x05, 0x00, 0x04, 0x30};
        static const uint8_t sha512[] = {0x30, 0x51, 0x30, 0x0d, 0x06, 0x09, 0x60, 0x86, 0x48, 0x01, 0x65, 0x03, 0x04, 0x02, 0x03, 0x05, 0x00, 0x04, 0x40};
        const uint8_t* p = nullptr;
        size_t n = 0;
        switch (h) {
            case hash_id::sha1: p = sha1; n = sizeof sha1; break;
            case hash_id::sha224: p = sha224; n = sizeof sha224; break;
            case hash_id::sha256: p = sha256; n = sizeof sha256; break;
            case hash_id::sha384: p = sha384; n = sizeof sha384; break;
            case hash_id::sha512: p = sha512; n = sizeof sha512; break;
            default: return {};
        }
        std::vector<uint8_t> out(p, p + n);
        const auto* d = reinterpret_cast<const uint8_t*>(digest.data());
        out.insert(out.end(), d, d + digest.size());
        return out;
    }

    const char* parse_uri(std::string_view uri, Uri& out) noexcept {
        try {
            if (uri.substr(0, 7) != "pkcs11:") {
                return "not a pkcs11: URI";
            }
            uri.remove_prefix(7);
            // the percent-escapes read, the text written into s; s null checks
            // the escapes alone and keeps nothing (an attribute not used here)
            auto decode = [](std::string_view v, std::string* s) {
                for (size_t i = 0; i < v.size(); ++i) {
                    if (v[i] == '%') {
                        auto nib = [](char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; };
                        if (i + 2 >= v.size()) {
                            return false;
                        }
                        const int h = nib(v[i + 1]), l = nib(v[i + 2]);
                        if (h < 0 || l < 0) {
                            return false;
                        }
                        if (s != nullptr) {
                            *s += char(h << 4 | l);
                        }
                        i += 2;
                    } else if (s != nullptr) {
                        *s += v[i];
                    }
                }
                return true;
            };
            auto digits = [](std::string_view v) {
                bool any = false;
                for (const char c : v) {
                    if (uint8_t(c - '0') > 9) {
                        return false;
                    }
                    any = true;
                }
                return any;
            };
            const size_t q = uri.find('?');
            std::string_view path = uri.substr(0, q), query = q == std::string_view::npos ? std::string_view() : uri.substr(q + 1);
            // RFC 7512 §2.3 (rfc7512.txt:436-442): "A PKCS #11 URI MUST NOT
            // contain duplicate attributes of the same name in the URI path
            // component"; in the query only vendor attributes may repeat
            // ("Aside from the query attributes defined in this document,
            // duplicate (vendor) attributes MAY be present", :440-441; and
            // :567, "A URI MUST NOT contain multiple module attributes of
            // the same name"), so a repeat of the four it defines is
            // refused too. The names
            // sorted and compared once (a URI from outside: O(n log n))
            std::vector<std::string_view> path_names, query_names;
            bool pin_source = false, pin_value = false;
            const char* why = nullptr;
            auto each = [&](std::string_view part, char sep, bool is_query) {
                while (!part.empty()) {
                    const size_t e = part.find(sep);
                    const std::string_view attr = part.substr(0, e);
                    part = e == std::string_view::npos ? std::string_view() : part.substr(e + 1);
                    if (attr.empty()) {
                        continue;
                    }
                    const size_t eq = attr.find('=');
                    if (eq == std::string_view::npos) {
                        why = "an attribute without '='";
                        return false;
                    }
                    const std::string_view name = attr.substr(0, eq), raw = attr.substr(eq + 1);
                    if (is_query) {
                        if (name == "pin-source" || name == "pin-value" || name == "module-name" || name == "module-path") {
                            query_names.push_back(name);
                        }
                        pin_source = pin_source || name == "pin-source";
                        pin_value = pin_value || name == "pin-value";
                    } else {
                        path_names.push_back(name);
                        // §2.3's grammar: these take no empty value (rfc7512.txt:262, 269)
                        if (name == "library-version") {
                            const size_t dot = raw.find('.');
                            if (!digits(raw.substr(0, dot)) || (dot != std::string_view::npos && !digits(raw.substr(dot + 1)))) {
                                why = "a library-version that is not M or M.N (RFC 7512 §2.3)";
                                return false;
                            }
                        } else if (name == "slot-id" && !digits(raw)) {
                            why = "a slot-id that is not a number (RFC 7512 §2.3)";
                            return false;
                        }
                    }
                    // other attributes (manufacturer, model, serial, library-*,
                    // slot-*, pin-value, pin-source, module-name) choose
                    // nothing here: their escapes are checked and their text
                    // never decoded, so a pin-value (RFC 7512 2.4), a secret the
                    // PIN parameter stands for, leaves no copy (RULES 3.17)
                    const bool used = is_query ? name == "module-path"
                                               : name == "token" || name == "object" || name == "id" || name == "type";
                    std::string value;
                    if (!decode(raw, used ? &value : nullptr)) {
                        why = "a percent-escape that is not two hex digits";
                        return false;
                    }
                    if (!used) {
                        continue;
                    }
                    if (!is_query && name == "token") {
                        out.token = value;
                        out.has_token = true;
                    } else if (!is_query && name == "object") {
                        out.object = value;
                        out.has_object = true;
                    } else if (!is_query && name == "id") {
                        out.id.assign(value.begin(), value.end());
                        out.has_id = true;
                    } else if (!is_query && name == "type") {
                        // one of five values (rfc7512.txt:264-265): an empty
                        // one is none of them
                        if (value != "public" && value != "private" && value != "cert" && value != "secret-key" && value != "data") {
                            why = "a type that is not public, private, cert, secret-key or data (RFC 7512 §2.3)";
                            return false;
                        }
                        out.type = value;
                    } else if (is_query && name == "module-path") {
                        out.module_path = value;   // an empty one is given, not absent: it is not an absolute path
                        out.has_module_path = true;
                    }
                }
                return true;
            };
            if (!each(path, ';', false) || !each(query, '&', true)) {
                return why;
            }
            for (auto* names : {&path_names, &query_names}) {
                std::sort(names->begin(), names->end());
                if (std::adjacent_find(names->begin(), names->end()) != names->end()) {
                    return names == &path_names ? "an attribute given twice in the path (RFC 7512 §2.3)"
                                                : "a query attribute of RFC 7512 given twice (§2.3)";
                }
            }
            // §2.4 (rfc7512.txt:511-512): "If a URI contains both
            // "pin-source" and "pin-value" query attributes, the URI SHOULD
            // be refused as invalid"
            if (pin_source && pin_value) {
                return "both pin-source and pin-value (RFC 7512 §2.4)";
            }
            return nullptr;
        } catch (...) {
            return "a URI that does not read";
        }
    }

    vector<byte> token_public_key_der(const private_key& k) {
        const auto& pub = k.public_key();
        switch (pub.kind()) {
            case x509::key_kind::rsa: return pub.rsa().to_pkix_der();
            case x509::key_kind::p256: return pub.p256().to_pkix_der();
            case x509::key_kind::p384: return pub.p384().to_pkix_der();
            case x509::key_kind::p521: return pub.p521().to_pkix_der();
            case x509::key_kind::ed25519: return pub.ed25519().to_pkix_der();
            case x509::key_kind::ed448: return pub.ed448().to_pkix_der();   // a token's key is never one (kind_of)
            case x509::key_kind::none: break;
        }
        return {};
    }

    expected<vector<byte>, error> token_sign_x509(const private_key& k, span<const byte> data) {
        return k.sign(data);
    }

    void pkcs11_with_registry_locked(void (*fn)(void*), void* arg) noexcept {
        RegistryLock lock;
        fn(arg);
    }

    size_t pkcs11_registry_allocations() noexcept {
        return allocations_under_lock.load(std::memory_order_relaxed);
    }
}

namespace sgcl::inline v1::crypto::x509 {
    key_kind signing_key::_kind_of(const pkcs11::private_key& k) noexcept {
        return k.kind();
    }
}

namespace sgcl::inline v1::crypto::pkcs11 {
    using namespace detail;

    // --- module ---------------------------------------------------------------

    namespace {
        // A module loaded, the library opened with lo (from_uri's module-path:
        // the path alone, never the loader's search)
        expected<module, error> load_module(const string& path, const io::library_options& lo) noexcept;
    }

    expected<module, error> module::load(const string& path) noexcept {
        return load_module(path, {});
    }

    namespace {
    expected<module, error> load_module(const string& path, const io::library_options& lo) noexcept {
        try {
            auto lib = io::open_library(path, lo);
            if (!lib) {
                return unexpected(fail(errc::unavailable, "the module does not load: " + std::string(lib.error().message().as_string_view())));
            }
            auto get = lib->symbol<ck::RV(ck::FUNCTION_LIST**)>("C_GetFunctionList");
            if (!get) {
                return unexpected(fail(errc::unavailable, "a library without C_GetFunctionList: " + std::string(path.as_string_view())));
            }
            auto s = make_tracked<ModuleState>();
            s->lib = *lib;
            s->path = std::string(path.as_string_view());
            Registry& reg = registry();   // made before the lock (its first call allocates)
            // First the path's live initialization, shared without allocating;
            // otherwise a new one is made before the lock (RULES 3.8: the
            // object, and the node of a path not loaded before) and, the lock
            // taken again, looked up once more (one made meanwhile is shared,
            // the prepared one garbage), initialized and published
            tracked_ptr<Initialized> init;
            Registry::Map::node_type node;
            ck::FUNCTION_LIST* fl = nullptr;
            ck::RV rv = ck::OK;
            for (;;) {
                bool new_path = false;
                {
                    RegistryLock lock;
                    auto it = settled(lock, reg.by_path, s->path);
                    if (it != reg.by_path.end() && it->second) {
                        s->init = it->second;   // the path's live initialization shared, counted
                        ++s->init->holders;
                        break;
                    }
                    new_path = it == reg.by_path.end();
                    if (init && (!new_path || node)) {
                        ck::C_INITIALIZE_ARGS args{};
                        args.flags = ck::F_OS_LOCKING_OK;
                        rv = fl->C_Initialize(&args);
                        if (rv == ck::OK || rv == ck::CRYPTOKI_ALREADY_INITIALIZED) {
                            init->owned = rv == ck::OK;   // CKR_CRYPTOKI_ALREADY_INITIALIZED: another part of the process initialized it
                            init->holders = 1;
                            if (new_path) {
                                reg.by_path.insert(std::move(node));   // the prepared node: a link, no allocation
                            } else {
                                it->second = init;
                            }
                            s->init = std::move(init);
                        }
                        break;
                    }
                }
                if (!init) {
                    rv = (*get)(&fl);
                    if (rv != ck::OK || !fl) {
                        return unexpected(rv_error(rv != ck::OK ? rv : ck::GENERAL_ERROR, "C_GetFunctionList"));
                    }
                    init = make_tracked<Initialized>();
                    init->fl = fl;
                    init->path = s->path;
                }
                if (new_path && !node) {
                    Registry::Map spare;
                    spare.emplace(s->path, init);
                    node = spare.extract(spare.begin());
                }
            }
            if (rv != ck::OK && rv != ck::CRYPTOKI_ALREADY_INITIALIZED) {
                return unexpected(rv_error(rv, "C_Initialize"));   // nothing published: the prepared initialization is garbage
            }
            return Pkcs11Access::make(std::move(s));
        } catch (const std::bad_alloc&) {
            throw;
        } catch (...) {
            return unexpected(fail(errc::unavailable, "the module does not load"));
        }
    }
    }

    namespace {
        expected<ck::INFO, error> info_of(const ModuleState& s) {
            const Call call(*s.init);
            if (!call) {
                return unexpected(rv_error(ck::CRYPTOKI_NOT_INITIALIZED, "C_GetInfo"));
            }
            ck::INFO i{};
            const ck::RV rv = s.init->fl->C_GetInfo(&i);
            if (rv != ck::OK) {
                return unexpected(rv_error(rv, "C_GetInfo"));
            }
            return i;
        }
    }

    string module::description() const {
        auto i = info_of(*_s);
        return i ? string(trimmed(i->libraryDescription, 32)) : string();
    }

    string module::manufacturer() const {
        auto i = info_of(*_s);
        return i ? string(trimmed(i->manufacturerID, 32)) : string();
    }

    pair<int, int> module::version() const noexcept {
        try {
            auto i = info_of(*_s);
            return i ? pair<int, int>(i->cryptokiVersion.major, i->cryptokiVersion.minor) : pair<int, int>(0, 0);
        } catch (...) {
            return pair<int, int>(0, 0);
        }
    }

    expected<vector<pkcs11::slot>, error> module::slots(bool with_token) const {
        const Call call(*_s->init);
        if (!call) {
            return unexpected(rv_error(ck::CRYPTOKI_NOT_INITIALIZED, "C_GetSlotList"));
        }
        auto& fl = *_s->init->fl;
        std::vector<ck::SLOT_ID> ids;
        ck::RV rv;
        for (int tries = 0;; ++tries) {
            ck::ULONG n = 0;
            rv = fl.C_GetSlotList(with_token, nullptr, &n);
            if (rv != ck::OK) {
                return unexpected(rv_error(rv, "C_GetSlotList"));
            }
            if (n > MaxObjects) {
                return unexpected(fail(errc::unavailable, "a module of more slots than it can be asked of"));
            }
            ids.resize(n);
            rv = fl.C_GetSlotList(with_token, ids.data(), &n);
            if (rv == ck::BUFFER_TOO_SMALL && tries < 4) {
                continue;   // a slot appeared between the two calls
            }
            if (rv != ck::OK) {
                return unexpected(rv_error(rv, "C_GetSlotList"));
            }
            ids.resize(std::min<size_t>(n, ids.size()));
            break;
        }
        vector<pkcs11::slot> out;
        for (ck::SLOT_ID id : ids) {
            ck::SLOT_INFO si{};
            rv = fl.C_GetSlotInfo(id, &si);
            if (rv != ck::OK) {
                return unexpected(rv_error(rv, "C_GetSlotInfo"));
            }
            pkcs11::slot s;
            s.id = id;
            s.description = string(trimmed(si.slotDescription, 64));
            s.manufacturer = string(trimmed(si.manufacturerID, 32));
            s.token_present = (si.flags & ck::F_TOKEN_PRESENT) != 0;
            s.removable = (si.flags & ck::F_REMOVABLE_DEVICE) != 0;
            s.hardware = (si.flags & ck::F_HW_SLOT) != 0;
            out.push_back(std::move(s));
        }
        return out;
    }

    expected<token_info, error> module::token(uint64_t slot) const {
        const Call call(*_s->init);
        if (!call) {
            return unexpected(rv_error(ck::CRYPTOKI_NOT_INITIALIZED, "C_GetTokenInfo"));
        }
        ck::TOKEN_INFO ti{};
        const ck::RV rv = _s->init->fl->C_GetTokenInfo(ck::SLOT_ID(slot), &ti);
        if (rv != ck::OK) {
            return unexpected(rv_error(rv, "C_GetTokenInfo"));
        }
        token_info t;
        t.label = string(trimmed(ti.label, 32));
        t.manufacturer = string(trimmed(ti.manufacturerID, 32));
        t.model = string(trimmed(ti.model, 16));
        t.serial_number = string(trimmed(ti.serialNumber, 16));
        t.login_required = (ti.flags & ck::F_LOGIN_REQUIRED) != 0;
        t.user_pin_initialized = (ti.flags & ck::F_USER_PIN_INITIALIZED) != 0;
        t.protected_authentication_path = (ti.flags & ck::F_PROTECTED_AUTHENTICATION_PATH) != 0;
        t.write_protected = (ti.flags & ck::F_WRITE_PROTECTED) != 0;
        return t;
    }

    expected<session, error> module::open(uint64_t slot, bool read_write) const {
        ck::SESSION_HANDLE h = 0;
        {
            const Call call(*_s->init);
            if (!call) {
                return unexpected(rv_error(ck::CRYPTOKI_NOT_INITIALIZED, "C_OpenSession"));
            }
            const ck::RV rv = _s->init->fl->C_OpenSession(ck::SLOT_ID(slot), ck::F_SERIAL_SESSION | (read_write ? ck::F_RW_SESSION : 0), nullptr, nullptr, &h);
            if (rv != ck::OK) {
                return unexpected(rv_error(rv, "C_OpenSession"));
            }
        }
        auto s = make_tracked<SessionState>(*this);
        s->init = _s->init;
        hold(*s->init);
        s->handle = h;
        s->slot = ck::SLOT_ID(slot);
        return Pkcs11Access::make(std::move(s));
    }

    expected<session, error> module::open(string_view token_label, bool read_write) const {
        auto list = slots(true);
        if (!list) {
            return unexpected(list.error());
        }
        for (const auto& s : *list) {
            auto t = token(s.id);
            if (t && t->label == token_label) {
                return open(s.id, read_write);
            }
        }
        return unexpected(fail(errc::not_found, "no token of the label " + std::string(token_label)));
    }

    expected<void, error> module::close() const noexcept {
        _s->init->finalize();
        return {};
    }

    // --- session --------------------------------------------------------------

    expected<void, error> session::login(span<const byte> pin) const noexcept {
        try {
            const ck::RV rv = with_session(*_s, [&](ck::FUNCTION_LIST& fl, ck::SESSION_HANDLE h) {
                return fl.C_Login(h, ck::U_USER, reinterpret_cast<ck::UTF8CHAR*>(const_cast<byte*>(pin.data())), ck::ULONG(pin.size()));
            });
            if (rv == ck::OK || rv == ck::USER_ALREADY_LOGGED_IN) {
                return {};
            }
            return unexpected(rv_error(rv, "C_Login"));
        } catch (...) {
            return unexpected(fail(errc::unavailable, "C_Login"));
        }
    }

    async::task<expected<void, error>> session::async_login(secret_bytes pin) const noexcept {
        session self = *this;
        auto owned = std::make_unique<secret_bytes>(std::move(pin));   // moved into the blocking call, plain memory
        co_return co_await async::spawn_blocking([self, owned = std::move(owned)] { return self.login(owned->as_span()); });
    }

    expected<void, error> session::login_with_reader() const noexcept {
        try {
            const ck::RV rv = with_session(*_s, [&](ck::FUNCTION_LIST& fl, ck::SESSION_HANDLE h) { return fl.C_Login(h, ck::U_USER, nullptr, 0); });
            if (rv == ck::OK || rv == ck::USER_ALREADY_LOGGED_IN) {
                return {};
            }
            return unexpected(rv_error(rv, "C_Login"));
        } catch (...) {
            return unexpected(fail(errc::unavailable, "C_Login"));
        }
    }

    expected<void, error> session::logout() const noexcept {
        try {
            const ck::RV rv = with_session(*_s, [&](ck::FUNCTION_LIST& fl, ck::SESSION_HANDLE h) { return fl.C_Logout(h); });
            if (rv == ck::OK || rv == ck::USER_NOT_LOGGED_IN) {
                return {};
            }
            return unexpected(rv_error(rv, "C_Logout"));
        } catch (...) {
            return unexpected(fail(errc::unavailable, "C_Logout"));
        }
    }

    namespace {
        expected<vector<object>, error> list(const tracked_ptr<SessionState>& sp, const object_class* only) {
            vector<object> out;
            std::vector<std::tuple<ck::OBJECT_CLASS, std::string, std::vector<uint8_t>, x509::key_kind>> found;
            const ck::RV rv = with_session(*sp, [&](ck::FUNCTION_LIST& fl, ck::SESSION_HANDLE h) {
                ck::OBJECT_CLASS cls = only ? ck::OBJECT_CLASS(*only) : 0;
                ck::ATTRIBUTE t{ck::A_CLASS, &cls, sizeof cls};
                std::vector<ck::OBJECT_HANDLE> handles;
                const ck::RV r = find(fl, h, only ? &t : nullptr, only ? 1 : 0, handles);
                if (r != ck::OK) {
                    return r;
                }
                for (auto o : handles) {
                    auto c = ulong_attribute(fl, h, o, ck::A_CLASS);
                    if (!c || *c > ck::O_SECRET_KEY) {
                        continue;   // a class this listing does not name (a vendor's, a domain parameter set)
                    }
                    auto label = attribute(fl, h, o, ck::A_LABEL);
                    auto id = attribute(fl, h, o, ck::A_ID);
                    x509::key_kind k = x509::key_kind::none;
                    if (*c == ck::O_PRIVATE_KEY || *c == ck::O_PUBLIC_KEY) {
                        k = kind_of_object(fl, h, o);
                    }
                    found.emplace_back(*c, label ? std::string(label->begin(), label->end()) : std::string(), id ? *id : std::vector<uint8_t>(), k);
                }
                return ck::OK;
            });
            if (rv != ck::OK) {
                return unexpected(rv_error(rv, "C_FindObjects"));
            }
            for (auto& [c, label, id, k] : found) {
                object o;
                o.kind = object_class(c);
                o.label = string(label);
                o.id = vector<byte>(reinterpret_cast<const byte*>(id.data()), reinterpret_cast<const byte*>(id.data()) + id.size());
                o.key = k;
                out.push_back(std::move(o));
            }
            return out;
        }

        // The handles of the objects of a class with the label or the id
        expected<std::vector<ck::OBJECT_HANDLE>, error> lookup(SessionState& s, ck::OBJECT_CLASS cls, const std::string* label, const span<const byte>* id) {
            std::vector<ck::OBJECT_HANDLE> handles;
            const ck::RV rv = with_session(s, [&](ck::FUNCTION_LIST& fl, ck::SESSION_HANDLE h) {
                ck::ATTRIBUTE t[3];
                ck::ULONG n = 0;
                t[n++] = ck::ATTRIBUTE{ck::A_CLASS, &cls, sizeof cls};
                if (label) {
                    t[n++] = ck::ATTRIBUTE{ck::A_LABEL, const_cast<char*>(label->data()), ck::ULONG(label->size())};
                }
                if (id) {
                    t[n++] = ck::ATTRIBUTE{ck::A_ID, const_cast<byte*>(id->data()), ck::ULONG(id->size())};
                }
                return find(fl, h, t, n, handles);
            });
            if (rv != ck::OK) {
                return unexpected(rv_error(rv, "C_FindObjects"));
            }
            return handles;
        }
    }

    expected<vector<object>, error> session::objects() const {
        return list(_s, nullptr);
    }

    expected<vector<object>, error> session::objects(object_class kind) const {
        return list(_s, &kind);
    }

    expected<pkcs11::private_key, error> session::key(string_view label) const {
        const std::string l(label);
        auto found = lookup(*_s, ck::O_PRIVATE_KEY, &l, nullptr);
        if (!found) {
            return unexpected(found.error());
        }
        if (found->empty()) {
            return unexpected(fail(errc::not_found, "no private key of the label " + l));
        }
        if (found->size() > 1) {
            return unexpected(fail(errc::invalid_key, "two private keys of the label " + l));
        }
        return key_of(*this, *_s, (*found)[0]);
    }

    expected<pkcs11::private_key, error> session::key_by_id(span<const byte> id) const {
        auto found = lookup(*_s, ck::O_PRIVATE_KEY, nullptr, &id);
        if (!found) {
            return unexpected(found.error());
        }
        if (found->empty()) {
            return unexpected(fail(errc::not_found, "no private key of the id"));
        }
        if (found->size() > 1) {
            return unexpected(fail(errc::invalid_key, "two private keys of the id"));
        }
        return key_of(*this, *_s, (*found)[0]);
    }

    expected<x509::certificate, error> session::certificate(string_view label) const {
        const std::string l(label);
        auto found = lookup(*_s, ck::O_CERTIFICATE, &l, nullptr);
        if (!found) {
            return unexpected(found.error());
        }
        if (found->empty()) {
            return unexpected(fail(errc::not_found, "no certificate of the label " + l));
        }
        std::optional<std::vector<uint8_t>> der;
        const ck::RV rv = with_session(*_s, [&](ck::FUNCTION_LIST& fl, ck::SESSION_HANDLE h) {
            der = attribute(fl, h, (*found)[0], ck::A_VALUE);
            return ck::OK;
        });
        if (rv != ck::OK || !der) {
            return unexpected(fail(errc::unavailable, "a certificate whose value does not read"));
        }
        return x509::certificate::parse(span<const byte>(reinterpret_cast<const byte*>(der->data()), der->size()));
    }

    expected<x509::chain, error> session::certificates() const {
        auto found = lookup(*_s, ck::O_CERTIFICATE, nullptr, nullptr);
        if (!found) {
            return unexpected(found.error());
        }
        std::vector<std::vector<uint8_t>> ders;
        const ck::RV rv = with_session(*_s, [&](ck::FUNCTION_LIST& fl, ck::SESSION_HANDLE h) {
            for (auto o : *found) {
                if (auto v = attribute(fl, h, o, ck::A_VALUE)) {
                    ders.push_back(std::move(*v));
                }
            }
            return ck::OK;
        });
        if (rv != ck::OK) {
            return unexpected(rv_error(rv, "C_GetAttributeValue"));
        }
        x509::chain out;
        for (const auto& d : ders) {
            if (auto c = x509::certificate::parse(span<const byte>(reinterpret_cast<const byte*>(d.data()), d.size()))) {
                out.push_back(std::move(*c));
            }
        }
        return out;
    }

    expected<private_key, error> session::generate(x509::key_kind kind, const generate_options& o) const {
        // the kinds a token is asked to make (PKCS #11 3.0: CKM_RSA_PKCS_KEY_PAIR_GEN,
        // CKM_EC_KEY_PAIR_GEN of a named curve, CKM_EC_EDWARDS_KEY_PAIR_GEN of
        // Ed25519); any other (Ed448, none) refused before the token is asked
        switch (kind) {
            case x509::key_kind::rsa:
            case x509::key_kind::p256:
            case x509::key_kind::p384:
            case x509::key_kind::p521:
            case x509::key_kind::ed25519: break;
            case x509::key_kind::ed448: return unexpected(fail(errc::unsupported, "an Ed448 key is not made on a token"));
            default: return unexpected(fail(errc::unsupported, "a key of no kind"));
        }
        const std::string label(o.label.as_string_view());
        const std::vector<uint8_t> given(reinterpret_cast<const uint8_t*>(o.id.data()), reinterpret_cast<const uint8_t*>(o.id.data()) + o.id.size());
        ck::OBJECT_HANDLE pub = 0, priv = 0;
        ck::BBOOL yes = 1, no = 0, token = o.token ? 1 : 0;
        ck::ULONG bits = ck::ULONG(o.bits);
        const uint8_t e65537[] = {0x01, 0x00, 0x01};
        std::vector<uint8_t> id;
        const ck::RV rv = with_session(*_s, [&](ck::FUNCTION_LIST& fl, ck::SESSION_HANDLE h) {
            ck::MECHANISM m{kind == x509::key_kind::rsa ? ck::M_RSA_PKCS_KEY_PAIR_GEN : kind == x509::key_kind::ed25519 ? ck::M_EC_EDWARDS_KEY_PAIR_GEN : ck::M_EC_KEY_PAIR_GEN,
                            nullptr, 0};
            const auto& params = params_of(kind);
            std::vector<ck::ATTRIBUTE> pt{{ck::A_TOKEN, &token, 1}, {ck::A_VERIFY, &yes, 1}};
            std::vector<ck::ATTRIBUTE> kt{{ck::A_TOKEN, &token, 1}, {ck::A_PRIVATE, &yes, 1}, {ck::A_SENSITIVE, &yes, 1}, {ck::A_SIGN, &yes, 1},
                                          {ck::A_EXTRACTABLE, &no, 1}};
            if (kind == x509::key_kind::rsa) {
                pt.push_back({ck::A_MODULUS_BITS, &bits, sizeof bits});
                pt.push_back({ck::A_PUBLIC_EXPONENT, const_cast<uint8_t*>(e65537), sizeof e65537});
                pt.push_back({ck::A_ENCRYPT, &yes, 1});
                kt.push_back({ck::A_DECRYPT, &yes, 1});
            } else {
                pt.push_back({ck::A_EC_PARAMS, const_cast<uint8_t*>(params.data()), ck::ULONG(params.size())});
                if (kind != x509::key_kind::ed25519) {
                    kt.push_back({ck::A_DERIVE, &yes, 1});
                }
            }
            if (!label.empty()) {
                pt.push_back({ck::A_LABEL, const_cast<char*>(label.data()), ck::ULONG(label.size())});
                kt.push_back({ck::A_LABEL, const_cast<char*>(label.data()), ck::ULONG(label.size())});
            }
            if (!given.empty()) {
                pt.push_back({ck::A_ID, const_cast<uint8_t*>(given.data()), ck::ULONG(given.size())});
                kt.push_back({ck::A_ID, const_cast<uint8_t*>(given.data()), ck::ULONG(given.size())});
            }
            ck::RV r = fl.C_GenerateKeyPair(h, &m, pt.data(), ck::ULONG(pt.size()), kt.data(), ck::ULONG(kt.size()), &pub, &priv);
            if (r != ck::OK) {
                return r;
            }
            id = given;
            if (id.empty()) {
                // the SHA-1 of the public key's value (the modulus, the
                // point), as OpenSC and p11-kit make a key's id
                auto v = attribute(fl, h, pub, kind == x509::key_kind::rsa ? ck::A_MODULUS : ck::A_EC_POINT);
                if (v) {
                    std::vector<uint8_t> value = *v;
                    if (kind != x509::key_kind::rsa) {
                        if (auto p = ec_point_of(*v, kind == x509::key_kind::ed25519 ? 32 : 1 + 2 * field_size(kind))) {
                            value = *p;
                        }
                    }
                    auto d = sha1::of(span<const byte>(reinterpret_cast<const byte*>(value.data()), value.size()));
                    id.assign(reinterpret_cast<const uint8_t*>(d.data()), reinterpret_cast<const uint8_t*>(d.data()) + d.size());
                    ck::ATTRIBUTE a{ck::A_ID, id.data(), ck::ULONG(id.size())};
                    fl.C_SetAttributeValue(h, pub, &a, 1);
                    fl.C_SetAttributeValue(h, priv, &a, 1);
                }
            }
            return ck::OK;
        });
        if (rv != ck::OK) {
            return unexpected(rv_error(rv, "C_GenerateKeyPair"));
        }
        return key_of(*this, *_s, priv);
    }

    async::task<expected<private_key, error>> session::async_generate(x509::key_kind kind, generate_options o) const noexcept {
        session self = *this;
        co_return co_await async::spawn_blocking([self, kind, o] { return self.generate(kind, o); });
    }

    expected<void, error> session::store(const x509::certificate& c, string_view label, span<const byte> id) const {
        const std::string l(label);
        auto subject = c.raw_subject(), issuer = c.raw_issuer(), value = c.raw();
        // the serial number as a DER INTEGER (CKA_SERIAL_NUMBER)
        const auto& serial = c.serial_number();
        std::vector<uint8_t> sn{0x02};
        if (serial.size() < 0x80) {
            sn.push_back(uint8_t(serial.size()));
        } else {
            sn.push_back(0x81);
            sn.push_back(uint8_t(serial.size()));
        }
        sn.insert(sn.end(), reinterpret_cast<const uint8_t*>(serial.data()), reinterpret_cast<const uint8_t*>(serial.data()) + serial.size());
        const ck::RV rv = with_session(*_s, [&](ck::FUNCTION_LIST& fl, ck::SESSION_HANDLE h) {
            ck::OBJECT_CLASS cls = ck::O_CERTIFICATE;
            ck::ULONG type = ck::C_X_509;
            ck::BBOOL yes = 1;
            ck::ATTRIBUTE t[] = {{ck::A_CLASS, &cls, sizeof cls},
                                 {ck::A_CERTIFICATE_TYPE, &type, sizeof type},
                                 {ck::A_TOKEN, &yes, 1},
                                 {ck::A_LABEL, const_cast<char*>(l.data()), ck::ULONG(l.size())},
                                 {ck::A_ID, const_cast<byte*>(id.data()), ck::ULONG(id.size())},
                                 {ck::A_SUBJECT, const_cast<byte*>(subject.data()), ck::ULONG(subject.size())},
                                 {ck::A_ISSUER, const_cast<byte*>(issuer.data()), ck::ULONG(issuer.size())},
                                 {ck::A_SERIAL_NUMBER, sn.data(), ck::ULONG(sn.size())},
                                 {ck::A_VALUE, const_cast<byte*>(value.data()), ck::ULONG(value.size())}};
            ck::OBJECT_HANDLE o = 0;
            return fl.C_CreateObject(h, t, ck::ULONG(sizeof t / sizeof t[0]), &o);
        });
        if (rv != ck::OK) {
            return unexpected(rv_error(rv, "C_CreateObject"));
        }
        return {};
    }

    expected<void, error> session::destroy(const object& o) const {
        const std::string l(o.label.as_string_view());
        const span<const byte> id = o.id;
        auto found = lookup(*_s, ck::OBJECT_CLASS(o.kind), &l, &id);
        if (!found) {
            return unexpected(found.error());
        }
        if (found->empty()) {
            return unexpected(fail(errc::not_found, "no object of the label and id"));
        }
        const ck::RV rv = with_session(*_s, [&](ck::FUNCTION_LIST& fl, ck::SESSION_HANDLE h) {
            for (auto handle : *found) {
                if (ck::RV r = fl.C_DestroyObject(h, handle); r != ck::OK) {
                    return r;
                }
            }
            return ck::OK;
        });
        if (rv != ck::OK) {
            return unexpected(rv_error(rv, "C_DestroyObject"));
        }
        return {};
    }

    expected<secret_bytes, error> session::random(size_t n) const {
        secret_bytes out(n);
        const ck::RV rv = with_session(*_s, [&](ck::FUNCTION_LIST& fl, ck::SESSION_HANDLE h) {
            return n == 0 ? ck::OK : fl.C_GenerateRandom(h, reinterpret_cast<ck::BYTE*>(out.as_span().data()), ck::ULONG(n));
        });
        if (rv != ck::OK) {
            return unexpected(rv_error(rv, "C_GenerateRandom"));
        }
        return out;
    }

    expected<void, error> session::close() const noexcept {
        std::lock_guard<std::mutex> lock(_s->mutex);
        if (_s->closed) {
            return {};
        }
        _s->closed = true;
        const Call call(*_s->init);
        if (!call) {
            return {};
        }
        const ck::RV rv = _s->init->fl->C_CloseSession(_s->handle);
        if (rv != ck::OK && rv != ck::SESSION_HANDLE_INVALID && rv != ck::SESSION_CLOSED) {
            return unexpected(rv_error(rv, "C_CloseSession"));
        }
        return {};
    }

    // --- private_key ----------------------------------------------------------

    namespace {
        // One operation of the key's mechanism over the input, its output's
        // length asked first, into plain memory (a secret's) or a vector
        template<class Init, class Run>
        ck::RV one_shot_unparked(SessionState& s, Init& init, Run& run, span<const byte> in, std::vector<uint8_t>& out) {
            return with_session(s, [&](ck::FUNCTION_LIST& fl, ck::SESSION_HANDLE h) {
                ck::RV r = init(fl, h);
                if (r != ck::OK) {
                    return r;
                }
                ck::ULONG n = 0;
                auto* data = reinterpret_cast<ck::BYTE*>(const_cast<byte*>(in.data()));
                r = run(fl, h, data, ck::ULONG(in.size()), nullptr, &n);
                if (r != ck::OK) {
                    return r;
                }
                if (n > MaxAttribute) {
                    return ck::DEVICE_MEMORY;
                }
                out.resize(n);
                r = run(fl, h, data, ck::ULONG(in.size()), out.data(), &n);
                if (r == ck::OK) {
                    out.resize(std::min<size_t>(n, out.size()));
                }
                return r;
            });
        }

        // The same, the session's lock and the module's calls waited for
        // parked (RULES 3.15a, DESIGN 598): a card signs in 100 to 500 ms, and
        // the calls of one session queue on its lock. What the block touches
        // is plain memory (the lock, the Call guard, the mechanism, out, the
        // input's bytes); the session's state and the input's owner stay
        // reachable from the frames above the published pointer
        template<class Init, class Run>
        ck::RV one_shot(SessionState& s, Init&& init, Run&& run, span<const byte> in, std::vector<uint8_t>& out) {
            ck::RV result = ck::OK;
            sgcl::detail::parked([&] { result = one_shot_unparked(s, init, run, in, out); });
            return result;
        }

        expected<vector<byte>, error> sign_raw(KeyState& ks, ck::MECHANISM m, span<const byte> data) {
            std::vector<uint8_t> sig;
            const ck::RV rv = one_shot(
                *Pkcs11Access::state(ks.sess), [&](ck::FUNCTION_LIST& fl, ck::SESSION_HANDLE h) { return fl.C_SignInit(h, &m, ks.handle); },
                [](ck::FUNCTION_LIST& fl, ck::SESSION_HANDLE h, ck::BYTE* d, ck::ULONG n, ck::BYTE* o, ck::ULONG* on) { return fl.C_Sign(h, d, n, o, on); }, data, sig);
            if (rv != ck::OK) {
                return unexpected(rv_error(rv, "C_Sign"));
            }
            if (m.mechanism == ck::M_ECDSA) {
                const size_t f = field_size(ks.kind);
                if (sig.size() != 2 * f) {
                    return unexpected(fail(errc::invalid_signature, "an ECDSA signature of another length than the curve's"));
                }
                return ecdsa_der_of_raw(sig.data(), sig.size());
            }
            return vector<byte>(reinterpret_cast<const byte*>(sig.data()), reinterpret_cast<const byte*>(sig.data()) + sig.size());
        }
    }

    namespace {
        // A URI of an object that is not a private key
        bool not_private(const Uri& u) noexcept {
            return !u.type.empty() && u.type != "private";
        }

        error not_private_error(const Uri& u) {
            return fail(errc::unsupported, "a PKCS #11 URI of an object that is not a private key: type=" + u.type);
        }

        // The key a read URI names in module m: the slots with a token (the
        // one of the URI's token label, or each in turn), a session, the
        // login with pin, the private key of the URI's label and id
        expected<private_key, error> key_of_uri(const module& m, const Uri& u, span<const byte> pin) {
            auto list = m.slots(true);
            if (!list) {
                return unexpected(list.error());
            }
            for (const auto& sl : *list) {
                if (u.has_token) {
                    auto t = m.token(sl.id);
                    if (!t || t->label.as_string_view() != u.token) {
                        continue;
                    }
                }
                auto s = m.open(sl.id, false);
                if (!s) {
                    return unexpected(s.error());
                }
                // The session is the key's when its key is found; on every
                // other way out it is closed at once, logged in or not, never
                // left open to the sweep of its state (RULES 3.13; DESIGN
                // 1082 I)
                auto refused = [&](error e) -> expected<private_key, error> {
                    (void)s->close();
                    return unexpected(std::move(e));
                };
                if (!pin.empty()) {
                    if (auto r = s->login(pin); !r) {
                        return refused(r.error());
                    }
                }
                const std::string* label = u.has_object ? &u.object : nullptr;
                const span<const byte> idv(reinterpret_cast<const byte*>(u.id.data()), u.id.size());
                auto found = lookup(*Pkcs11Access::state(*s), ck::O_PRIVATE_KEY, label, u.has_id ? &idv : nullptr);
                if (!found) {
                    return refused(found.error());
                }
                if (found->size() > 1) {
                    return refused(fail(errc::invalid_key, "two private keys the URI names"));
                }
                if (found->size() == 1) {
                    auto k = key_of(*s, *Pkcs11Access::state(*s), (*found)[0]);
                    if (!k) {
                        return refused(k.error());
                    }
                    return k;
                }
                (void)s->close();   // no key here: the slot's session ends before the next is opened
                if (u.has_token) {
                    break;
                }
            }
            return unexpected(fail(errc::not_found, "no private key the URI names"));
        }
    }

    expected<private_key, error> private_key::from_uri(string_view uri, span<const byte> pin, const uri_options& o) noexcept {
        try {
            Uri u;
            if (const char* why = parse_uri(uri, u)) {
                return unexpected(fail(errc::malformed, std::string("a PKCS #11 URI that does not read: ") + why));
            }
            if (!u.has_module_path) {
                return unexpected(fail(errc::malformed, "a PKCS #11 URI without its module-path (from_uri(module, uri, pin) takes the program's module)"));
            }
            if (not_private(u)) {
                return unexpected(not_private_error(u));
            }
            // the library the URI names is loaded and run in this process:
            // only when the program said so (RULES §4 "Secure defaults")
            if (!o.allow_module_path) {
                return unexpected(fail(errc::unsupported,
                                       "a PKCS #11 URI's module-path loads and runs the library it names: refused unless uri_options::allow_module_path"));
            }
            // the path the URI names and nothing else: absolute, no NUL (a
            // decoded %00 would cut it), loaded as it is, never through the
            // loader's search of a bare name or a join to the working
            // directory (DESIGN 1000)
            if (!io::path::is_abs(u.module_path) || u.module_path.find('\0') != std::string::npos) {
                return unexpected(fail(errc::malformed, "a PKCS #11 URI's module-path that is not an absolute path, or holds a NUL"));
            }
            io::library_options lo;
            lo.path_only = true;
            auto m = load_module(string(u.module_path), lo);
            if (!m) {
                return unexpected(m.error());
            }
            return key_of_uri(*m, u, pin);
        } catch (const std::bad_alloc&) {
            throw;
        } catch (...) {
            return unexpected(fail(errc::malformed, "a PKCS #11 URI that does not read"));
        }
    }

    expected<private_key, error> private_key::from_uri(const module& m, string_view uri, span<const byte> pin) noexcept {
        try {
            Uri u;
            if (const char* why = parse_uri(uri, u)) {
                return unexpected(fail(errc::malformed, std::string("a PKCS #11 URI that does not read: ") + why));
            }
            // the program named the library: a URI naming another one is a
            // contradiction, refused rather than passed over
            if (u.has_module_path) {
                return unexpected(fail(errc::malformed, "a PKCS #11 URI with a module-path given beside its module"));
            }
            if (not_private(u)) {
                return unexpected(not_private_error(u));
            }
            return key_of_uri(m, u, pin);
        } catch (const std::bad_alloc&) {
            throw;
        } catch (...) {
            return unexpected(fail(errc::malformed, "a PKCS #11 URI that does not read"));
        }
    }

    x509::key_kind private_key::kind() const noexcept {
        return _s->kind;
    }

    const x509::public_key& private_key::public_key() const noexcept {
        return _s->pub;
    }

    const string& private_key::label() const noexcept {
        return _s->label;
    }

    const vector<byte>& private_key::id() const noexcept {
        return _s->id;
    }

    expected<vector<byte>, error> private_key::sign(span<const byte> message) const {
        // the hash of a key of the module of this kind (Ed25519's unused)
        const x509::key_kind k = _s->kind;
        return sign(k == x509::key_kind::p384 ? hash_id::sha384 : k == x509::key_kind::p521 ? hash_id::sha512 : hash_id::sha256, message);
    }

    expected<vector<byte>, error> private_key::sign(hash_id h, span<const byte> message) const {
        if (_s->kind == x509::key_kind::ed25519) {
            return sign_raw(*_s, ck::MECHANISM{ck::M_EDDSA, nullptr, 0}, message);
        }
        if (!sha2_or_sha1(h)) {
            return unexpected(fail(errc::unsupported, "a hash the token is not asked to sign"));
        }
        auto d = crypto::digest(h, message);
        return sign_digest(h, d);
    }

    expected<vector<byte>, error> private_key::sign_digest(hash_id h, span<const byte> digest) const {
        if (!sha2_or_sha1(h) || digest.size() != digest_size(h)) {
            return unexpected(fail(errc::unsupported, "a digest of another size than its hash's, or a hash the token is not asked to sign"));
        }
        switch (_s->kind) {
            case x509::key_kind::rsa: {
                auto info = digest_info(h, digest);
                return sign_raw(*_s, ck::MECHANISM{ck::M_RSA_PKCS, nullptr, 0},
                                span<const byte>(reinterpret_cast<const byte*>(info.data()), info.size()));
            }
            case x509::key_kind::p256:
            case x509::key_kind::p384:
            case x509::key_kind::p521: return sign_raw(*_s, ck::MECHANISM{ck::M_ECDSA, nullptr, 0}, digest);
            default: return unexpected(fail(errc::unsupported, "an Ed25519 key signs the message, not a digest"));
        }
    }

    expected<vector<byte>, error> private_key::sign_pss(hash_id h, span<const byte> message) const {
        if (_s->kind != x509::key_kind::rsa) {
            return unexpected(fail(errc::unsupported, "RSASSA-PSS of a key that is not RSA"));
        }
        if (!sha2_or_sha1(h)) {
            return unexpected(fail(errc::unsupported, "a hash the token is not asked to sign"));
        }
        auto d = crypto::digest(h, message);
        ck::RSA_PKCS_PSS_PARAMS p{hash_mechanism(h), mgf_of(h), ck::ULONG(digest_size(h))};
        return sign_raw(*_s, ck::MECHANISM{ck::M_RSA_PKCS_PSS, &p, sizeof p}, d);
    }

    async::task<expected<vector<byte>, error>> private_key::async_sign(hash_id h, vector<byte> message) const noexcept {
        private_key self = *this;
        co_return co_await async::spawn_blocking([self, h, message] { return self.sign(h, message); });
    }

    async::task<expected<vector<byte>, error>> private_key::async_sign(vector<byte> message) const noexcept {
        private_key self = *this;
        co_return co_await async::spawn_blocking([self, message] { return self.sign(message); });
    }

    expected<secret_bytes, error> private_key::decrypt_oaep(hash_id h, span<const byte> ciphertext) const {
        if (_s->kind != x509::key_kind::rsa) {
            return unexpected(fail(errc::unsupported, "RSAES-OAEP of a key that is not RSA"));
        }
        if (!sha2_or_sha1(h)) {
            return unexpected(fail(errc::unsupported, "an OAEP hash the token is not asked for"));
        }
        ck::RSA_PKCS_OAEP_PARAMS p{hash_mechanism(h), mgf_of(h), ck::Z_DATA_SPECIFIED, nullptr, 0};
        ck::MECHANISM m{ck::M_RSA_PKCS_OAEP, &p, sizeof p};
        secret_bytes out;
        const ck::RV rv = with_session(*Pkcs11Access::state(_s->sess), [&](ck::FUNCTION_LIST& fl, ck::SESSION_HANDLE sh) {
            ck::RV r = fl.C_DecryptInit(sh, &m, _s->handle);
            if (r != ck::OK) {
                return r;
            }
            auto* data = reinterpret_cast<ck::BYTE*>(const_cast<byte*>(ciphertext.data()));
            ck::ULONG n = 0;
            r = fl.C_Decrypt(sh, data, ck::ULONG(ciphertext.size()), nullptr, &n);
            if (r != ck::OK) {
                return r;
            }
            if (n > ciphertext.size()) {
                return ck::DEVICE_MEMORY;
            }
            out = secret_bytes(n);
            r = fl.C_Decrypt(sh, data, ck::ULONG(ciphertext.size()), reinterpret_cast<ck::BYTE*>(out.as_span().data()), &n);
            if (r == ck::OK) {
                out.resize(std::min<size_t>(n, out.size()));
            }
            return r;
        });
        if (rv != ck::OK) {
            return unexpected(rv == ck::ENCRYPTED_DATA_INVALID || rv == ck::ENCRYPTED_DATA_LEN_RANGE ? fail(errc::authentication, "a ciphertext that does not decrypt")
                                                                                                    : rv_error(rv, "C_Decrypt"));
        }
        return out;
    }

    namespace {
        expected<secret_bytes, error> derive_with(KeyState& ks, x509::key_kind peer_kind, span<const byte> point) {
            if (ks.kind != peer_kind) {
                return unexpected(fail(errc::invalid_key, "a peer of another curve than the key's"));
            }
            ck::ECDH1_DERIVE_PARAMS p{ck::D_NULL, 0, nullptr, ck::ULONG(point.size()), reinterpret_cast<ck::BYTE*>(const_cast<byte*>(point.data()))};
            ck::MECHANISM m{ck::M_ECDH1_DERIVE, &p, sizeof p};
            const size_t f = field_size(ks.kind);
            secret_bytes out;
            const ck::RV rv = with_session(*Pkcs11Access::state(ks.sess), [&](ck::FUNCTION_LIST& fl, ck::SESSION_HANDLE sh) {
                ck::OBJECT_CLASS cls = ck::O_SECRET_KEY;
                ck::KEY_TYPE type = ck::K_GENERIC_SECRET;
                ck::BBOOL yes = 1, no = 0;
                ck::ULONG len = ck::ULONG(f);
                ck::ATTRIBUTE t[] = {{ck::A_CLASS, &cls, sizeof cls}, {ck::A_KEY_TYPE, &type, sizeof type}, {ck::A_TOKEN, &no, 1},
                                     {ck::A_SENSITIVE, &no, 1},    {ck::A_EXTRACTABLE, &yes, 1},  {ck::A_VALUE_LEN, &len, sizeof len}};
                ck::OBJECT_HANDLE secret = 0;
                ck::RV r = fl.C_DeriveKey(sh, &m, ks.handle, t, ck::ULONG(sizeof t / sizeof t[0]), &secret);
                if (r != ck::OK) {
                    return r;
                }
                out = secret_bytes(f);
                ck::ATTRIBUTE v{ck::A_VALUE, out.as_span().data(), ck::ULONG(f)};
                r = fl.C_GetAttributeValue(sh, secret, &v, 1);
                if (r == ck::OK && v.ulValueLen != f) {
                    r = ck::GENERAL_ERROR;
                }
                fl.C_DestroyObject(sh, secret);
                return r;
            });
            if (rv != ck::OK) {
                return unexpected(rv_error(rv, "C_DeriveKey"));
            }
            return out;
        }
    }

    expected<secret_bytes, error> private_key::_derive(const p256::public_key& peer) const {
        auto b = peer.bytes();
        return derive_with(*_s, x509::key_kind::p256, span<const byte>(b.data(), b.size()));
    }

    expected<secret_bytes, error> private_key::_derive(const p384::public_key& peer) const {
        auto b = peer.bytes();
        return derive_with(*_s, x509::key_kind::p384, span<const byte>(b.data(), b.size()));
    }

    expected<secret_bytes, error> private_key::_derive(const p521::public_key& peer) const {
        auto b = peer.bytes();
        return derive_with(*_s, x509::key_kind::p521, span<const byte>(b.data(), b.size()));
    }
}
