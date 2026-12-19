//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/io/user.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/root_ptr.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>
#include <sgcl/io/fs.h>
#include <sgcl/io/user.h>
#include <sgcl/core/detail/park.h>
#include <sgcl/core/detail/settings.h>   // SGCL_SIMULATION
#include <src/io/detail/c_text.h>
#include <src/io/detail/user.h>

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string_view>
#include <system_error>
#include <vector>
#if SGCL_SIMULATION
#include <src/io/user_test.h>
#include <src/sim/hooks.h>

#include <atomic>
#endif

namespace sgcl::inline v1::io {
    namespace detail {
#if SGCL_SIMULATION
        // In a run of sgcl::sim, on its thread, the accounts are the
        // machine's (sim::machine_options::users and groups), never the
        // system's database nor the process's ids, on every platform: the
        // same seed answers alike whoever runs it (DESIGN 1585). Each
        // function of the file asks first, before any call of the system
        static bool in_run() noexcept {
            return sim::detail::running() && sim::detail::on_world_thread();
        }

        static user run_user() {
            user u;
            (void)sim::detail::machine_current_user(u);   // every machine has its first account
            return u;
        }

        constinit std::atomic<bool (*)(user&)> process_account_test_hook = {nullptr};

        // The account a test made the process (process_account_test_hook)
        static bool hooked(user& u) {
            auto hook = process_account_test_hook.load(std::memory_order_acquire);
            return hook && hook(u);
        }
#endif

#if (!defined(_WIN32))
        // A call of the user and group database (getpwnam_r, getgrouplist,
        // ...): a directory service (LDAP, NIS, Open Directory) may take
        // seconds to answer, so the thread waits parked (DESIGN 598 point 8)
        template<class F>
        static int parked_lookup(F call) noexcept {
            int r;
            sgcl::detail::parked([&] { r = call(); });
            return r;
        }

        user user_of(const passwd& p) noexcept {
            user u;
            u.uid = static_cast<uint32_t>(p.pw_uid);
            u.gid = static_cast<uint32_t>(p.pw_gid);
            u.name = string(p.pw_name ? p.pw_name : "");
            u.full_name = full_name_of(p.pw_gecos);
            u.home = string(p.pw_dir ? p.pw_dir : "");
            u.shell = string(p.pw_shell ? p.pw_shell : "");
            return u;
        }

        group group_of(const struct ::group& g) noexcept {
            io::group out;
            out.gid = static_cast<uint32_t>(g.gr_gid);
            out.name = string(g.gr_name ? g.gr_name : "");
            return out;
        }

        const tracked_ptr<OwnUser>& own_user() noexcept {
            static const root_ptr<OwnUser>* own = [] {
                auto found = lookup_user_entry(static_cast<uint32_t>(::getuid()));
                tracked_ptr<OwnUser> o;
                if (found) {
                    o = make_tracked<OwnUser>();
                    o->u = *found;
                }
                return new root_ptr<OwnUser>(o);
            }();
            return *own;
        }
#endif
    }

    expected<user, error> lookup_user(string_view name) noexcept {
#if SGCL_SIMULATION
        if (detail::in_run()) [[unlikely]] {
            user u;
            if (!detail::holds_nul_or<0>(name) && sim::detail::machine_user(name, u)) {
                return u;
            }
            return detail::fail(error(errc::unknown_user, "lookup_user", string(name)));
        }
        if (user h; detail::hooked(h) && h.name == name) [[unlikely]] {
            return h;
        }
#endif
#if defined(_WIN32)
        (void)name;
        return detail::users_unsupported("lookup_user");
#else
        if (detail::holds_nul_or<0>(name)) [[unlikely]] {   // names no account: getpwnam_r would look up the name cut at the NUL (DESIGN 1512)
            return detail::fail(error(errc::unknown_user, "lookup_user", string(name)));
        }
        if (const auto& own = detail::own_user(); own && own->u.name == name) {
            return own->u;
        }
        return detail::lookup_user_entry(name);
#endif
    }

    expected<user, error> lookup_user(uint32_t uid) noexcept {
#if SGCL_SIMULATION
        if (detail::in_run()) [[unlikely]] {
            user u;
            if (sim::detail::machine_user(uid, u)) {
                return u;
            }
            return detail::fail(error(errc::unknown_user, "lookup_user", string(std::to_string(uid))));
        }
        if (user h; detail::hooked(h) && h.uid == uid) [[unlikely]] {
            return h;
        }
#endif
#if defined(_WIN32)
        (void)uid;
        return detail::users_unsupported("lookup_user");
#else
        if (const auto& own = detail::own_user(); own && own->u.uid == uid) {
            return own->u;
        }
        return detail::lookup_user_entry(uid);
#endif
    }

    expected<group, error> lookup_group(string_view name) noexcept {
#if SGCL_SIMULATION
        if (detail::in_run()) [[unlikely]] {
            group g;
            if (!detail::holds_nul_or<0>(name) && sim::detail::machine_group(name, g)) {
                return g;
            }
            return detail::fail(error(errc::unknown_group, "lookup_group", string(name)));
        }
#endif
#if defined(_WIN32)
        (void)name;
        return detail::users_unsupported("lookup_group");
#else
        if (detail::holds_nul_or<0>(name)) [[unlikely]] {   // names no group: getgrnam_r would look up the name cut at the NUL (DESIGN 1512)
            return detail::fail(error(errc::unknown_group, "lookup_group", string(name)));
        }
        const detail::CText c_name(name);
        return detail::lookup_entry<struct ::group>(_SC_GETGR_R_SIZE_MAX, "lookup_group", name, errc::unknown_group,
            [&](struct ::group* e, char* b, size_t n, struct ::group** r) { return detail::parked_lookup([&] { return ::getgrnam_r(c_name.c_str(), e, b, n, r); }); },
            [](const struct ::group& g) { return detail::group_of(g); });
#endif
    }

    expected<group, error> lookup_group(uint32_t gid) noexcept {
#if SGCL_SIMULATION
        if (detail::in_run()) [[unlikely]] {
            group g;
            if (sim::detail::machine_group(gid, g)) {
                return g;
            }
            return detail::fail(error(errc::unknown_group, "lookup_group", string(std::to_string(gid))));
        }
#endif
#if defined(_WIN32)
        (void)gid;
        return detail::users_unsupported("lookup_group");
#else
        return detail::lookup_entry<struct ::group>(_SC_GETGR_R_SIZE_MAX, "lookup_group", detail::number_text(gid), errc::unknown_group,
            [&](struct ::group* e, char* b, size_t n, struct ::group** r) { return detail::parked_lookup([&] { return ::getgrgid_r(static_cast<gid_t>(gid), e, b, n, r); }); },
            [](const struct ::group& g) { return detail::group_of(g); });
#endif
    }

    expected<user, error> current_user() noexcept {
#if SGCL_SIMULATION
        if (detail::in_run()) [[unlikely]] {
            return detail::run_user();
        }
#endif
#if defined(_WIN32)
        return detail::users_unsupported("current_user");
#else
        auto found = lookup_user(uid());
        if (found || found.error().code() != errc::unknown_user) {
            return found;
        }
        const char* name = std::getenv("USER");
        const char* home = std::getenv("HOME");
        if (!name || !*name || !home || !*home) {
            return detail::fail(error(errc::unknown_user, "current_user", detail::number_text(uid())));
        }
        user u;
        u.uid = uid();
        u.gid = gid();
        u.name = string(name);
        u.home = string(home);
        return u;
#endif
    }

    expected<vector<uint32_t>, error> group_ids(const user& u) noexcept {
#if SGCL_SIMULATION
        if (detail::in_run()) [[unlikely]] {   // a machine's accounts have no supplementary groups: the primary alone
            vector<uint32_t> own;
            own.push_back(u.gid);
            return own;
        }
#endif
#if defined(_WIN32)
        (void)u;
        return detail::users_unsupported("group_ids");
#else
#if defined(__APPLE__)
        using Id = int;   // macOS declares the list as int
#else
        using Id = gid_t;
#endif
        if (detail::holds_nul_or<0>(u.name)) [[unlikely]] {   // names no account: getgrouplist would take the name cut at the NUL; a user the database does not know has its primary group alone (DESIGN 1512)
            vector<uint32_t> own;
            own.push_back(u.gid);
            return own;
        }
        std::vector<Id> ids(64);
        for (;;) {
            int count = static_cast<int>(ids.size());
            if (detail::parked_lookup([&] { return ::getgrouplist(u.name.c_str(), static_cast<Id>(u.gid), ids.data(), &count); }) >= 0) {
                ids.resize(static_cast<size_t>(count));
                break;
            }
            // too small: the size it needs (Linux), or twice (macOS says nothing)
            if (ids.size() >= (size_t(1) << 16)) {
                return detail::fail(error(std::make_error_code(std::errc::value_too_large), "group_ids", u.name));
            }
            ids.resize(count > static_cast<int>(ids.size()) ? static_cast<size_t>(count) : ids.size() * 2);
        }
        vector<uint32_t> out;
        out.push_back(u.gid);
        for (Id id : ids) {
            const auto g = static_cast<uint32_t>(id);
            bool seen = g == uint32_t(-1);   // no group: macOS gives one for a user it does not know ((gid_t)-1 is never an id)
            for (uint32_t have : out) {
                seen |= have == g;
            }
            if (!seen) {
                out.push_back(g);
            }
        }
        return out;
#endif
    }

    expected<vector<uint32_t>, error> group_ids() noexcept {
#if SGCL_SIMULATION
        if (detail::in_run()) [[unlikely]] {
            vector<uint32_t> own;
            own.push_back(detail::run_user().gid);
            return own;
        }
        if (user h; detail::hooked(h)) [[unlikely]] {
            vector<uint32_t> own;
            own.push_back(h.gid);
            return own;
        }
#endif
#if defined(_WIN32)
        return detail::users_unsupported("group_ids");
#else
        int n = ::getgroups(0, nullptr);
        if (n < 0) {
            return detail::fail(last_error("group_ids"));
        }
        std::vector<gid_t> ids(static_cast<size_t>(n) + 1);
        n = ::getgroups(static_cast<int>(ids.size()), ids.data());
        if (n < 0) {
            return detail::fail(last_error("group_ids"));
        }
        vector<uint32_t> out;
        out.push_back(egid());
        for (int i = 0; i < n; ++i) {
            const auto g = static_cast<uint32_t>(ids[static_cast<size_t>(i)]);
            bool seen = false;
            for (uint32_t have : out) {
                seen |= have == g;
            }
            if (!seen) {
                out.push_back(g);
            }
        }
        return out;
#endif
    }
}

namespace sgcl::inline v1::io {
    namespace detail {
#if (!defined(_WIN32))
        expected<user, error> lookup_user_entry(std::string_view name) noexcept {
            const CText c_name(name);
            return lookup_entry<passwd>(_SC_GETPW_R_SIZE_MAX, "lookup_user", name, errc::unknown_user,
                [&](passwd* e, char* b, size_t n, passwd** r) { return parked_lookup([&] { return ::getpwnam_r(c_name.c_str(), e, b, n, r); }); },
                [](const passwd& p) { return user_of(p); });
        }

        expected<user, error> lookup_user_entry(uint32_t uid) noexcept {
            return lookup_entry<passwd>(_SC_GETPW_R_SIZE_MAX, "lookup_user", number_text(uid), errc::unknown_user,
                [&](passwd* e, char* b, size_t n, passwd** r) { return parked_lookup([&] { return ::getpwuid_r(static_cast<uid_t>(uid), e, b, n, r); }); },
                [](const passwd& p) { return user_of(p); });
        }
#endif
    }
}

namespace sgcl::inline v1::io {
    uint32_t uid() noexcept {
#if SGCL_SIMULATION
        if (detail::in_run()) [[unlikely]] {
            return detail::run_user().uid;
        }
        if (user h; detail::hooked(h)) [[unlikely]] {
            return h.uid;
        }
#endif
#if defined(_WIN32)
        return uint32_t(-1);
#else
        return static_cast<uint32_t>(::getuid());
#endif
    }

    uint32_t euid() noexcept {
#if SGCL_SIMULATION
        if (detail::in_run()) [[unlikely]] {
            return detail::run_user().uid;
        }
        if (user h; detail::hooked(h)) [[unlikely]] {
            return h.uid;
        }
#endif
#if defined(_WIN32)
        return uint32_t(-1);
#else
        return static_cast<uint32_t>(::geteuid());
#endif
    }

    uint32_t gid() noexcept {
#if SGCL_SIMULATION
        if (detail::in_run()) [[unlikely]] {
            return detail::run_user().gid;
        }
        if (user h; detail::hooked(h)) [[unlikely]] {
            return h.gid;
        }
#endif
#if defined(_WIN32)
        return uint32_t(-1);
#else
        return static_cast<uint32_t>(::getgid());
#endif
    }

    uint32_t egid() noexcept {
#if SGCL_SIMULATION
        if (detail::in_run()) [[unlikely]] {
            return detail::run_user().gid;
        }
        if (user h; detail::hooked(h)) [[unlikely]] {
            return h.gid;
        }
#endif
#if defined(_WIN32)
        return uint32_t(-1);
#else
        return static_cast<uint32_t>(::getegid());
#endif
    }

    permissions umask(permissions mask) noexcept {
#if defined(_WIN32)
        (void)mask;
        return permissions::none;
#else
        return static_cast<permissions>(::umask(static_cast<mode_t>(static_cast<unsigned>(mask) & 0777)));
#endif
    }

    namespace detail {
#if (!defined(_WIN32))
        string full_name_of(const char* gecos) noexcept {
            if (!gecos) {
                return string();
            }
            std::string_view g(gecos);
            return string(g.substr(0, g.find(',')));
        }
#endif
    }
}
