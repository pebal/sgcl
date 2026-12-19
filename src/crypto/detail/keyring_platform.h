//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/secret.h>

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#if defined(_WIN32)
#include <sgcl/core/detail/os.h>
#else
#include <src/crypto/detail/dbus.h>
#endif
#if defined(__APPLE__)
#include <src/crypto/detail/apple_security.h>
#endif

// The system's keyrings behind crypto::keyring (keyring.h), each as three
// calls of (service, account): set, get, remove, with the result a status
// the public functions turn into an expected.
//
// - macOS: the Keychain's generic passwords (SecItemAdd, SecItemCopyMatching,
//   SecItemUpdate, SecItemDelete), declared here with asm labels as
//   apple_security.h declares the roots' calls: no SDK header.
//   tests/crypto/keyring_platform.cpp holds the declarations, the constants
//   and the symbols against the SDK's headers (checked against the macOS
//   26.5 SDK).
// - Windows: Credential Manager's generic credentials (CredWriteW,
//   CredReadW, CredDeleteW, CredFree), found in advapi32.dll at run time
//   with the structure declared here: no wincred.h, and no declaration that
//   could clash with one a program includes itself.
// - Linux and the other systems with a session D-Bus: the Secret Service
//   of freedesktop.org over the client of dbus.h.
namespace sgcl::inline v1::crypto::detail::keyring_os {
    // What a call ended with
    struct Status {
        errc code = errc{};   // errc{} (0): success
        std::string why;      // the system's own words when it failed

        SGCL_INLINE_HOT bool ok() const noexcept {
            return code == errc{};
        }
    };

    inline Status fail(errc code, std::string why) {
        return Status{code, std::move(why)};
    }

    // The target of Credential Manager's item of (service, account): Python
    // keyring's account@service, so that the two read each other's items.
    // That text is one for ("a@b", "c") and ("b", "c@a"): a service with an
    // '@' (or a '%') is written with them as %40 and %25, so that the last
    // '@' of a target always ends the account and two pairs never share an
    // item (such a service is one Python keyring writes otherwise). Every
    // system's text, to be tested where it is not used
    SGCL_API std::string credential_target(std::string_view service, std::string_view account);

#if !defined(_WIN32)
    // The Secret Service API 0.2 (freedesktop.org) on the session bus
    class SecretService {
    public:
        static constexpr std::string_view bus_name = "org.freedesktop.secrets";
        static constexpr std::string_view service_path = "/org/freedesktop/secrets";
        static constexpr std::string_view service_iface = "org.freedesktop.Secret.Service";

        // The session bus (DBUS_SESSION_BUS_ADDRESS, else the runtime
        // directory's bus) and a session of the plain algorithm: the secret
        // goes over the user's own local socket as it is. Compiled on every
        // system with unix sockets (the tests run it on macOS against a bus
        // of their own), the keyring of Linux and the BSDs
        SGCL_API Status open();

        // The items of the service and the account, unlocked first
        SGCL_API Status search(std::string_view service, std::string_view account, std::vector<std::string>& items);

        SGCL_API Status get(const std::string& item, secret_bytes& out);

        // CreateItem in the default collection (the login one where there
        // is no default alias), replacing an item of the same attributes
        SGCL_API Status set(std::string_view service, std::string_view account, const unsigned char* secret, size_t n);

        SGCL_API Status remove(const std::string& item);

    private:
        dbus::Connection _c;
        std::string _session;

        // Python keyring's and secret-tool's attributes: service, username
        // (and the generic schema's name when an item is made)
        SGCL_API static void _attributes(dbus::Writer& w, std::string_view service, std::string_view account, bool schema);

        SGCL_API static bool _paths(dbus::Reader& r, std::vector<std::string>& out);

        SGCL_API Status _unlock(const std::vector<std::string>& paths);

        // A prompt of the service (the desktop asks the user): its
        // Completed signal waited for, five minutes at most
        SGCL_API Status _prompt(std::string_view prompt);
    };

#endif

#if defined(__APPLE__)
    namespace sec {
        using apple::Index;
        using apple::Owned;
        using apple::Ref;

        extern "C" {
            // the types of codec's declarations (apple_imageio.h): one C function, one type
            Ref dictionary_create(Ref allocator, const Ref* keys, const Ref* values, Index count, const void* key_callbacks,
                                  const void* value_callbacks) __asm__("_CFDictionaryCreate");
            extern const unsigned char dictionary_key_callbacks[] __asm__("_kCFTypeDictionaryKeyCallBacks");
            extern const unsigned char dictionary_value_callbacks[] __asm__("_kCFTypeDictionaryValueCallBacks");
            Ref data_create(Ref allocator, const uint8_t* bytes, Index length) __asm__("_CFDataCreate");
            Ref string_create_bytes(Ref allocator, const uint8_t* bytes, Index n, uint32_t encoding, bool external) __asm__("_CFStringCreateWithBytes");
            bool string_get_cstring(Ref string, char* buffer, Index size, uint32_t encoding) __asm__("_CFStringGetCString");
            extern const Ref boolean_true __asm__("_kCFBooleanTrue");

            apple::Status item_add(Ref attributes, Ref* result) __asm__("_SecItemAdd");
            apple::Status item_copy_matching(Ref query, Ref* result) __asm__("_SecItemCopyMatching");
            apple::Status item_update(Ref query, Ref attributes) __asm__("_SecItemUpdate");
            apple::Status item_delete(Ref query) __asm__("_SecItemDelete");
            Ref copy_error_message(apple::Status status, void* reserved) __asm__("_SecCopyErrorMessageString");

            extern const Ref k_class __asm__("_kSecClass");
            extern const Ref k_class_generic_password __asm__("_kSecClassGenericPassword");
            extern const Ref k_attr_service __asm__("_kSecAttrService");
            extern const Ref k_attr_account __asm__("_kSecAttrAccount");
            extern const Ref k_value_data __asm__("_kSecValueData");
            extern const Ref k_return_data __asm__("_kSecReturnData");
            extern const Ref k_match_limit __asm__("_kSecMatchLimit");
            extern const Ref k_match_limit_one __asm__("_kSecMatchLimitOne");
        }

        inline constexpr apple::Status success = 0;
        inline constexpr apple::Status duplicate_item = -25299;   // errSecDuplicateItem
        inline constexpr apple::Status item_not_found = -25300;   // errSecItemNotFound

        inline Ref text(std::string_view s) noexcept {
            return string_create_bytes(nullptr, reinterpret_cast<const uint8_t*>(s.data()), Index(s.size()), apple::Utf8, false);
        }

        SGCL_API Status failed(apple::Status status, const char* what);

        // The query of the item: the class, the service and the account,
        // and what more is asked
        struct Query {
            Owned service, account, dictionary;

            SGCL_API Query(std::string_view s, std::string_view a, std::initializer_list<pair<Ref, Ref>> more) noexcept;
        };
    }

    SGCL_API Status set(std::string_view service, std::string_view account, const unsigned char* secret, size_t n);

    SGCL_API Status get(std::string_view service, std::string_view account, secret_bytes& out);

    inline Status remove(std::string_view service, std::string_view account) {
        sec::Query query(service, account, {});
        const apple::Status st = sec::item_delete(query.dictionary.get());
        return st == sec::success ? Status{} : sec::failed(st, "keyring remove");
    }

#elif defined(_WIN32)
    namespace cred {
        // CREDENTIALW of wincred.h, its fields as they are laid out
        struct Credential {
            uint32_t flags;
            uint32_t type;
            wchar_t* target_name;
            wchar_t* comment;
            uint32_t last_written_low, last_written_high;   // FILETIME
            uint32_t blob_size;
            unsigned char* blob;
            uint32_t persist;
            uint32_t attribute_count;
            void* attributes;
            wchar_t* target_alias;
            wchar_t* user_name;
        };

        inline constexpr uint32_t type_generic = 1;            // CRED_TYPE_GENERIC
        inline constexpr uint32_t persist_local_machine = 2;   // CRED_PERSIST_LOCAL_MACHINE
        inline constexpr unsigned long not_found = 1168;       // ERROR_NOT_FOUND

        using Write = int(__stdcall*)(Credential*, uint32_t);
        using Read = int(__stdcall*)(const wchar_t*, uint32_t, uint32_t, Credential**);
        using Delete = int(__stdcall*)(const wchar_t*, uint32_t, uint32_t);
        using Free = void(__stdcall*)(void*);

        struct Calls {
            Write write = nullptr;
            Read read = nullptr;
            Delete del = nullptr;
            Free free = nullptr;
        };

        // advapi32's four, found once
        SGCL_API const Calls& calls() noexcept;

        SGCL_API std::wstring wide(std::string_view s);

        // Python keyring's target, account@service (credential_target)
        inline std::wstring target(std::string_view service, std::string_view account) {
            return wide(credential_target(service, account));
        }

        inline Status failed(const char* what) {
            const unsigned long e = GetLastError();
            return fail(e == not_found ? errc::not_found : errc::unavailable, std::string(what) + ": Windows error " + std::to_string(e));
        }
    }

    SGCL_API Status set(std::string_view service, std::string_view account, const unsigned char* secret, size_t n);

    SGCL_API Status get(std::string_view service, std::string_view account, secret_bytes& out);

    SGCL_API Status remove(std::string_view service, std::string_view account);

#else
    SGCL_API Status set(std::string_view service, std::string_view account, const unsigned char* secret, size_t n);

    SGCL_API Status get(std::string_view service, std::string_view account, secret_bytes& out);

    SGCL_API Status remove(std::string_view service, std::string_view account);
#endif
}
