//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/crypto/detail/keyring_platform.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/secret.h>
#include <src/crypto/detail/apple_security.h>
#include <src/crypto/detail/dbus.h>
#include <src/crypto/detail/keyring_platform.h>

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <initializer_list>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::crypto::detail::keyring_os {
    std::string credential_target(std::string_view service, std::string_view account) {
        std::string t(account);
        t += '@';
        if (service.find_first_of("@%") == std::string_view::npos) {
            t += service;
            return t;
        }
        for (char c : service) {
            if (c == '@') {
                t += "%40";
            } else if (c == '%') {
                t += "%25";
            } else {
                t += c;
            }
        }
        return t;
    }

#if (!defined(_WIN32))
    auto SecretService::open() -> Status {
            std::string address;
            if (const char* a = std::getenv("DBUS_SESSION_BUS_ADDRESS")) {
                address = a;
            } else if (const char* d = std::getenv("XDG_RUNTIME_DIR")) {
                address = std::string("unix:path=") + d + "/bus";
            } else {
                return fail(errc::unavailable, "keyring: no session D-Bus (DBUS_SESSION_BUS_ADDRESS is not set)");
            }
            std::string why;
            if (!_c.open(address, why)) {
                return fail(errc::unavailable, "keyring: " + why);
            }
            dbus::Writer w;
            w.string("plain");
            w.signature("s");
            w.string("");
            dbus::Message reply;
            if (!_c.call(bus_name, service_path, service_iface, "OpenSession", "sv", w, reply, why) || reply.signature != "vo") {
                return fail(errc::unavailable, "keyring: no Secret Service on the session bus: " + why);
            }
            dbus::Reader r = reply.body_reader();
            std::string_view sig = "v", path;
            if (!r.skip(sig) || !r.string(path)) {
                return fail(errc::unavailable, "keyring: the Secret Service's OpenSession could not be read");
            }
            _session = path;
            return Status{};
        }

    auto SecretService::search(std::string_view service, std::string_view account, std::vector<std::string>& items) -> Status {
        dbus::Writer w;
        _attributes(w, service, account, false);
        dbus::Message reply;
        std::string why;
        if (!_c.call(bus_name, service_path, service_iface, "SearchItems", "a{ss}", w, reply, why) || reply.signature != "aoao") {
            return fail(errc::unavailable, "keyring: SearchItems: " + why);
        }
        dbus::Reader r = reply.body_reader();
        std::vector<std::string> unlocked, locked;
        if (!_paths(r, unlocked) || !_paths(r, locked)) {
            return fail(errc::unavailable, "keyring: SearchItems' answer could not be read");
        }
        if (!locked.empty()) {
            Status s = _unlock(locked);
            if (!s.ok()) {
                return s;
            }
            unlocked.insert(unlocked.end(), locked.begin(), locked.end());
        }
        items = std::move(unlocked);
        return Status{};
    }

    auto SecretService::get(const std::string& item, secret_bytes& out) -> Status {
        dbus::Writer w;
        w.string(_session);
        dbus::Message reply;
        std::string why;
        if (!_c.call(bus_name, item, "org.freedesktop.Secret.Item", "GetSecret", "o", w, reply, why) || reply.signature != "(oayays)") {
            return fail(errc::unavailable, "keyring: GetSecret: " + why);
        }
        dbus::Reader r = reply.body_reader();
        std::string_view session;
        size_t end;
        if (!r.struct_start() || !r.string(session) || !r.array(1, end)) {
            return fail(errc::unavailable, "keyring: GetSecret's answer could not be read");
        }
        r.at = end;   // the parameters, none for the plain algorithm
        size_t value_end;
        if (!r.array(1, value_end)) {
            return fail(errc::unavailable, "keyring: GetSecret's answer could not be read");
        }
        const size_t n = value_end - r.at;
        out = secret_bytes(n);
        if (n != 0) {
            sgcl::detail::copy_bytes(out.as_span().data(), r.p + r.at, n);
        }
        return Status{};
    }

    auto SecretService::set(std::string_view service, std::string_view account, const unsigned char* secret, size_t n) -> Status {
        const std::string label = "Password for '" + std::string(account) + "' on '" + std::string(service) + "'";
        Status last;
        for (std::string_view collection : {std::string_view("/org/freedesktop/secrets/aliases/default"),
                                            std::string_view("/org/freedesktop/secrets/collection/login")}) {
            dbus::Writer w;
            const size_t properties = w.begin_array(8);
            w.begin_struct();
            w.string("org.freedesktop.Secret.Item.Label");
            w.signature("s");
            w.string(label);
            w.begin_struct();
            w.string("org.freedesktop.Secret.Item.Attributes");
            w.signature("a{ss}");
            _attributes(w, service, account, true);
            w.end_array(properties);
            w.begin_struct();
            w.string(_session);
            w.bytes(nullptr, 0);
            // rules-lint: ok zeroing growth: w's buffer takes the secret and grows only through Writer::need, whose
            // reserve_zeroed zeroes the block it leaves (dbus.cpp), and ~Writer zeroes the last (dbus.h); tested by
            // Crypto_Keyring.TheSecretServiceClientLetsNoBlockGoWithTheSecret
            w.bytes(secret, n);
            w.string("application/octet-stream");
            w.boolean(true);
            dbus::Message reply;
            std::string why;
            // rules-lint: ok no secret: why and last take the bus's error text; the secret goes into w (dbus::Writer, grown through
            // reserve_zeroed and zeroed by its destructor: dbus.h) and from there to the socket
            if (!_c.call(bus_name, collection, "org.freedesktop.Secret.Collection", "CreateItem", "a{sv}(oayays)b", w, reply, why)) {
                // rules-lint: ok no secret: last takes the bus's error text (why); the secret is in w (dbus::Writer, zeroing)
                last = fail(errc::unavailable, "keyring: CreateItem: " + why);
                continue;
            }
            dbus::Reader r = reply.body_reader();
            std::string_view item, prompt;
            if (reply.signature != "oo" || !r.string(item) || !r.string(prompt)) {
                return fail(errc::unavailable, "keyring: CreateItem's answer could not be read");
            }
            return prompt == "/" ? Status{} : _prompt(prompt);
        }
        return last;
    }

    auto SecretService::remove(const std::string& item) -> Status {
        dbus::Writer w;
        dbus::Message reply;
        std::string why;
        if (!_c.call(bus_name, item, "org.freedesktop.Secret.Item", "Delete", "", w, reply, why) || reply.signature != "o") {
            return fail(errc::unavailable, "keyring: Delete: " + why);
        }
        dbus::Reader r = reply.body_reader();
        std::string_view prompt;
        if (!r.string(prompt)) {
            return fail(errc::unavailable, "keyring: Delete's answer could not be read");
        }
        return prompt == "/" ? Status{} : _prompt(prompt);
    }

    void SecretService::_attributes(dbus::Writer& w, std::string_view service, std::string_view account, bool schema) {
        const size_t a = w.begin_array(8);
        w.begin_struct();
        w.string("service");
        w.string(service);
        w.begin_struct();
        w.string("username");
        w.string(account);
        if (schema) {
            w.begin_struct();
            w.string("xdg:schema");
            w.string("org.freedesktop.Secret.Generic");
        }
        w.end_array(a);
    }

    bool SecretService::_paths(dbus::Reader& r, std::vector<std::string>& out) {
        size_t end;
        if (!r.array(4, end)) {
            return false;
        }
        while (r.ok && r.at < end) {
            std::string_view p;
            if (!r.string(p)) {
                return false;
            }
            out.emplace_back(p);
        }
        return r.ok && r.at == end;
    }

    auto SecretService::_unlock(const std::vector<std::string>& paths) -> Status {
        dbus::Writer w;
        const size_t a = w.begin_array(4);
        for (const auto& p : paths) {
            w.string(p);
        }
        w.end_array(a);
        dbus::Message reply;
        std::string why;
        if (!_c.call(bus_name, service_path, service_iface, "Unlock", "ao", w, reply, why) || reply.signature != "aoo") {
            return fail(errc::unavailable, "keyring: Unlock: " + why);
        }
        dbus::Reader r = reply.body_reader();
        std::vector<std::string> unlocked;
        std::string_view prompt;
        if (!_paths(r, unlocked) || !r.string(prompt)) {
            return fail(errc::unavailable, "keyring: Unlock's answer could not be read");
        }
        return prompt == "/" ? Status{} : _prompt(prompt);
    }

    auto SecretService::_prompt(std::string_view prompt) -> Status {
        const std::string path(prompt);
        dbus::Writer rule;
        rule.string("type='signal',interface='org.freedesktop.Secret.Prompt',member='Completed',path='" + path + "'");
        dbus::Message reply;
        std::string why;
        if (!_c.call("org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus", "AddMatch", "s", rule, reply, why)) {
            return fail(errc::unavailable, "keyring: AddMatch: " + why);
        }
        dbus::Writer w;
        w.string("");
        if (!_c.call(bus_name, path, "org.freedesktop.Secret.Prompt", "Prompt", "s", w, reply, why)) {
            return fail(errc::unavailable, "keyring: Prompt: " + why);
        }
        dbus::Message done;
        if (!_c.wait_signal(path, "Completed", done, 300000, why)) {
            return fail(errc::unavailable, "keyring: " + why);
        }
        dbus::Reader r = done.body_reader();
        uint32_t dismissed = 1;
        if (done.signature.rfind("bv", 0) != 0 || !r.u32(dismissed)) {
            return fail(errc::unavailable, "keyring: the prompt's answer could not be read");
        }
        return dismissed ? fail(errc::unavailable, "keyring: the user dismissed the keyring's prompt") : Status{};
    }
#endif

    namespace sec {
#if (defined(__APPLE__))
        Status failed(apple::Status status, const char* what) {
            std::string why = std::string(what) + ": OSStatus " + std::to_string(status);
            Owned message(copy_error_message(status, nullptr));
            char buffer[256];
            if (message.get() && string_get_cstring(message.get(), buffer, sizeof buffer, apple::Utf8)) {
                why += " (" + std::string(buffer) + ")";
            }
            return fail(status == item_not_found ? errc::not_found : errc::unavailable, why);
        }

        Query::Query(std::string_view s, std::string_view a, std::initializer_list<pair<Ref, Ref>> more) noexcept
        : service(text(s)), account(text(a)) {
            Ref keys[8];
            Ref values[8];
            Index n = 0;
            keys[n] = k_class;
            values[n++] = k_class_generic_password;
            keys[n] = k_attr_service;
            values[n++] = service.get();
            keys[n] = k_attr_account;
            values[n++] = account.get();
            for (const auto& kv : more) {
                keys[n] = kv.first;
                values[n++] = kv.second;
            }
            *dictionary.out() = dictionary_create(nullptr, keys, values, n, dictionary_key_callbacks, dictionary_value_callbacks);
        }
#endif
    }

#if (defined(__APPLE__))
    Status set(std::string_view service, std::string_view account, const unsigned char* secret, size_t n) {
        sec::Owned data(sec::data_create(nullptr, secret, sec::Index(n)));
        sec::Query add(service, account, {{sec::k_value_data, data.get()}});
        apple::Status st = sec::item_add(add.dictionary.get(), nullptr);
        if (st == sec::duplicate_item) {
            sec::Query match(service, account, {});
            sec::Ref keys[1] = {sec::k_value_data};
            sec::Ref values[1] = {data.get()};
            sec::Owned change(sec::dictionary_create(nullptr, keys, values, 1, sec::dictionary_key_callbacks, sec::dictionary_value_callbacks));
            st = sec::item_update(match.dictionary.get(), change.get());
        }
        return st == sec::success ? Status{} : sec::failed(st, "keyring set");
    }

    Status get(std::string_view service, std::string_view account, secret_bytes& out) {
        sec::Query query(service, account, {{sec::k_return_data, sec::boolean_true}, {sec::k_match_limit, sec::k_match_limit_one}});
        sec::Owned result;
        const apple::Status st = sec::item_copy_matching(query.dictionary.get(), result.out());
        if (st != sec::success) {
            return sec::failed(st, "keyring get");
        }
        if (!result.get()) {
            return fail(errc::unavailable, "keyring get: the Keychain gave no data");
        }
        const size_t n = size_t(apple::data_length(result.get()));
        out = secret_bytes(n);
        if (n != 0) {
            sgcl::detail::copy_bytes(out.as_span().data(), apple::data_bytes(result.get()), n);
        }
        return Status{};
    }
#endif

    namespace cred {
#if !(defined(__APPLE__)) && (defined(_WIN32))
        const Calls& calls() noexcept {
            static const Calls c = [] {
                Calls k;
                if (HMODULE m = LoadLibraryW(L"advapi32.dll")) {
                    k.write = reinterpret_cast<Write>(reinterpret_cast<void*>(GetProcAddress(m, "CredWriteW")));
                    k.read = reinterpret_cast<Read>(reinterpret_cast<void*>(GetProcAddress(m, "CredReadW")));
                    k.del = reinterpret_cast<Delete>(reinterpret_cast<void*>(GetProcAddress(m, "CredDeleteW")));
                    k.free = reinterpret_cast<Free>(reinterpret_cast<void*>(GetProcAddress(m, "CredFree")));
                }
                return k;
            }();
            return c;
        }

        std::wstring wide(std::string_view s) {
            if (s.empty()) {
                return std::wstring();
            }
            const int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), int(s.size()), nullptr, 0);
            std::wstring w(size_t(n > 0 ? n : 0), L'\0');
            if (n > 0) {
                MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), int(s.size()), w.data(), n);
            }
            return w;
        }
#endif
    }

#if !(defined(__APPLE__)) && (defined(_WIN32))
    Status set(std::string_view service, std::string_view account, const unsigned char* secret, size_t n) {
        const auto& c = cred::calls();
        if (!c.write) {
            return fail(errc::unavailable, "keyring set: no Credential Manager (advapi32.dll)");
        }
        std::wstring target = cred::target(service, account), user = cred::wide(account);
        cred::Credential k{};
        k.type = cred::type_generic;
        k.target_name = target.data();
        k.blob_size = uint32_t(n);
        k.blob = const_cast<unsigned char*>(secret);
        k.persist = cred::persist_local_machine;
        k.user_name = user.data();
        return c.write(&k, 0) ? Status{} : cred::failed("keyring set");
    }

    Status get(std::string_view service, std::string_view account, secret_bytes& out) {
        const auto& c = cred::calls();
        if (!c.read || !c.free) {
            return fail(errc::unavailable, "keyring get: no Credential Manager (advapi32.dll)");
        }
        std::wstring target = cred::target(service, account);
        cred::Credential* k = nullptr;
        if (!c.read(target.c_str(), cred::type_generic, 0, &k)) {
            return cred::failed("keyring get");
        }
        out = secret_bytes(k->blob_size);
        if (k->blob_size != 0) {
            sgcl::detail::copy_bytes(out.as_slice().data(), k->blob, k->blob_size);
            secure_zero(k->blob, k->blob_size);
        }
        c.free(k);
        return Status{};
    }

    Status remove(std::string_view service, std::string_view account) {
        const auto& c = cred::calls();
        if (!c.del) {
            return fail(errc::unavailable, "keyring remove: no Credential Manager (advapi32.dll)");
        }
        std::wstring target = cred::target(service, account);
        return c.del(target.c_str(), cred::type_generic, 0) ? Status{} : cred::failed("keyring remove");
    }
#endif

#if !(defined(__APPLE__)) && !(defined(_WIN32))
    Status set(std::string_view service, std::string_view account, const unsigned char* secret, size_t n) {
        SecretService s;
        Status st = s.open();
        return st.ok() ? s.set(service, account, secret, n) : st;
    }

    Status get(std::string_view service, std::string_view account, secret_bytes& out) {
        SecretService s;
        Status st = s.open();
        std::vector<std::string> items;
        if (st.ok()) {
            st = s.search(service, account, items);
        }
        if (!st.ok()) {
            return st;
        }
        if (items.empty()) {
            return fail(errc::not_found, "keyring get: no item of the service and the account");
        }
        return s.get(items.front(), out);
    }

    Status remove(std::string_view service, std::string_view account) {
        SecretService s;
        Status st = s.open();
        std::vector<std::string> items;
        if (st.ok()) {
            st = s.search(service, account, items);
        }
        if (!st.ok()) {
            return st;
        }
        if (items.empty()) {
            return fail(errc::not_found, "keyring remove: no item of the service and the account");
        }
        for (const auto& item : items) {
            st = s.remove(item);
            if (!st.ok()) {
                return st;
            }
        }
        return Status{};
    }
#endif
}
