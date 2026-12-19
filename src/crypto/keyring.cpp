//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/crypto/keyring.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/crypto/detail/bytes.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/keyring.h>
#include <sgcl/crypto/secret.h>
#include <src/crypto/detail/keyring_platform.h>
#if SGCL_SIMULATION
#include <src/crypto/keyring_test.h>
#include <src/sim/hooks.h>

#include <atomic>
#endif

#include <cstddef>
#include <string>
#include <string_view>


namespace sgcl::inline v1::crypto::keyring {
    namespace detail {
        // A service's or an account's text: not empty, no NUL, UTF-8 (each
        // system takes text, D-Bus refuses anything else); a broken
        // contract otherwise
        SGCL_API void check_name(string_view s, const char* what);

        SGCL_API expected<void, error> result(const crypto::detail::keyring_os::Status& s);
    }
}

namespace sgcl::inline v1::crypto::keyring {
    namespace detail {
#if SGCL_SIMULATION
        constinit std::atomic<PlatformTestHook> platform_test_hook = {nullptr};
#endif

        void check_name(string_view s, const char* what) {
            const std::string_view v = s;
            if (v.empty()) {
                throw invalid_argument(std::string("sgcl::crypto::keyring: an empty ") + what);
            }
            size_t i = 0;
            while (i < v.size()) {
                const unsigned char c = (unsigned char)v[i];
                size_t n = c < 0x80 ? 1 : (c >> 5) == 0x6 ? 2 : (c >> 4) == 0xe ? 3 : (c >> 3) == 0x1e ? 4 : 0;
                bool ok = n != 0 && c != 0 && i + n <= v.size() && !(n == 2 && c < 0xc2);
                for (size_t k = 1; ok && k < n; ++k) {
                    ok = ((unsigned char)v[i + k] >> 6) == 0x2;
                }
                if (ok && n == 3) {
                    const unsigned char d = (unsigned char)v[i + 1];
                    ok = !(c == 0xe0 && d < 0xa0) && !(c == 0xed && d >= 0xa0);
                }
                if (ok && n == 4) {
                    const unsigned char d = (unsigned char)v[i + 1];
                    ok = c <= 0xf4 && !(c == 0xf0 && d < 0x90) && !(c == 0xf4 && d >= 0x90);
                }
                if (!ok) {
                    throw invalid_argument(std::string("sgcl::crypto::keyring: a ") + what + " that is not UTF-8 text without NUL");
                }
                i += n;
            }
        }

        expected<void, error> result(const crypto::detail::keyring_os::Status& s) {
            if (s.ok()) {
                return {};
            }
            return unexpected(error(s.code, string(s.why)));
        }
    }

    namespace {
        namespace os = crypto::detail::keyring_os;

#if SGCL_SIMULATION
        // The tests' hook in place of the system's keyring, when one is set
        // (src/crypto/keyring_test.h): true when it answered, into `s`
        bool hooked(detail::PlatformCall call, string_view service, string_view account, os::Status& s) {
            const auto hook = detail::platform_test_hook.load(std::memory_order_acquire);
            if (hook == nullptr) {
                return false;
            }
            const errc e = hook(call, service, account);
            s = e == errc{} ? os::Status{} : os::fail(e, "keyring: the test's hook");
            return true;
        }
#endif

        // In a run of sgcl::sim, on its thread: a machine has no keyring of
        // its own, and the process's is the store of the account that
        // started the run, which a run must neither change nor depend on.
        // The three calls answer errc::unsupported there, once the names
        // are checked and before anything of the store or of the secret is
        // touched; a thread outside the run keeps the process's store
        // (DESIGN 909, 1592)
        bool in_a_run() noexcept {
#if SGCL_SIMULATION
            return sim::detail::running() && sim::detail::on_world_thread();
#else
            return false;
#endif
        }

        error no_keyring(std::string_view what) {
            return error(errc::unsupported, string(what));
        }

        // The three calls of the system's keyring
        os::Status platform_get(string_view service, string_view account, secret_bytes& out) {
#if SGCL_SIMULATION
            if (os::Status s; hooked(detail::PlatformCall::Get, service, account, s)) [[unlikely]] {
                return s;
            }
#endif
            return os::get(service, account, out);
        }

        os::Status platform_set(string_view service, string_view account, span<const byte> secret) {
#if SGCL_SIMULATION
            if (os::Status s; hooked(detail::PlatformCall::Set, service, account, s)) [[unlikely]] {
                return s;
            }
#endif
            return os::set(service, account, crypto::detail::bytes(secret.data()), secret.size());
        }

        os::Status platform_remove(string_view service, string_view account) {
#if SGCL_SIMULATION
            if (os::Status s; hooked(detail::PlatformCall::Remove, service, account, s)) [[unlikely]] {
                return s;
            }
#endif
            return os::remove(service, account);
        }
    }

    expected<secret_bytes, error> get(string_view service, string_view account) {
        detail::check_name(service, "service");
        detail::check_name(account, "account");
        if (in_a_run()) [[unlikely]] {
            return unexpected(no_keyring("keyring get: a simulated run has no keyring"));
        }
        secret_bytes out;
        auto s = platform_get(service, account, out);
        if (!s.ok()) {
            return unexpected(error(s.code, string(s.why)));
        }
        return out;
    }
}

namespace sgcl::inline v1::crypto::keyring {
    expected<void, error> set(string_view service, string_view account, span<const byte> secret) {
        detail::check_name(service, "service");
        detail::check_name(account, "account");
        if (in_a_run()) [[unlikely]] {   // nothing of the secret read or copied
            return unexpected(no_keyring("keyring set: a simulated run has no keyring"));
        }
        return detail::result(platform_set(service, account, secret));
    }

    expected<void, error> remove(string_view service, string_view account) {
        detail::check_name(service, "service");
        detail::check_name(account, "account");
        if (in_a_run()) [[unlikely]] {
            return unexpected(no_keyring("keyring remove: a simulated run has no keyring"));
        }
        return detail::result(platform_remove(service, account));
    }
}
