//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/io/limits.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/detail/resource_limit.h>
#include <sgcl/core/expected.h>
#include <sgcl/io/error.h>
#include <sgcl/io/limits.h>

#include <cstdint>
#include <system_error>

namespace sgcl::inline v1::io {
    expected<resource_limit, error> get_limit(resource r) noexcept {
#if defined(_WIN32)
        (void)r;
        return detail::fail(error(std::make_error_code(std::errc::not_supported), "getrlimit"));
#else
        const int n = detail::resource_number(r);
        if (n < 0) {
            return detail::fail(error(std::make_error_code(std::errc::invalid_argument), "getrlimit"));
        }
        sgcl::detail::os::ResourceLimit l;
        if (sgcl::detail::os::sgcl_getrlimit(n, &l) != 0) {
            return detail::fail(last_error("getrlimit"));
        }
        return resource_limit{detail::from_system_limit(l.soft), detail::from_system_limit(l.hard)};
#endif
    }

    expected<void, error> set_limit(resource r, const resource_limit& limit) noexcept {
#if defined(_WIN32)
        (void)r;
        (void)limit;
        return detail::fail(error(std::make_error_code(std::errc::not_supported), "setrlimit"));
#else
        const int n = detail::resource_number(r);
        if (n < 0) {
            return detail::fail(error(std::make_error_code(std::errc::invalid_argument), "setrlimit"));
        }
        const sgcl::detail::os::ResourceLimit l{detail::to_system_limit(limit.soft), detail::to_system_limit(limit.hard)};
        if (sgcl::detail::os::sgcl_setrlimit(n, &l) != 0) {
            return detail::fail(last_error("setrlimit"));
        }
        if (r == resource::open_files) {
            sgcl::detail::os::forget_open_files_original();
        }
        return {};
#endif
    }

    expected<void, error> set_limit(resource r, uint64_t soft) noexcept {
        auto now = get_limit(r);
        if (!now) {
            return detail::fail(error(now.error().code(), "setrlimit"));
        }
        return set_limit(r, resource_limit{soft, now->hard});
    }
}

namespace sgcl::inline v1::io {
    namespace detail {
#if (!defined(_WIN32))
        int resource_number(resource r) noexcept {
            namespace os = sgcl::detail::os;
            static constexpr int numbers[] = {os::LimitCpu, os::LimitFileSize, os::LimitData, os::LimitStack, os::LimitCore,
                                              os::LimitResident, os::LimitProcesses, os::LimitOpenFiles, os::LimitLocked, os::LimitAddressSpace};
            const auto i = static_cast<unsigned>(r);
            return i < sizeof numbers / sizeof numbers[0] ? numbers[i] : -1;
        }
#endif
    }
}
