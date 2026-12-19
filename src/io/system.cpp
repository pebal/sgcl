//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/io/system.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/io/error.h>
#include <sgcl/io/file.h>   // IWYU pragma: keep (detail::_block_read_file of the Linux branch)
#include <sgcl/io/system.h>
#include <src/io/detail/apple_foundation.h>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>

namespace sgcl::inline v1::io {
    namespace detail {
        optional<string> os_release_value(std::string_view text, std::string_view key) noexcept {
            optional<string> found;
            size_t pos = 0;
            while (pos < text.size()) {
                size_t end = text.find('\n', pos);
                if (end == std::string_view::npos) {
                    end = text.size();
                }
                std::string_view line = text.substr(pos, end - pos);
                pos = end + 1;
                if (line.size() <= key.size() || line.substr(0, key.size()) != key || line[key.size()] != '=') {
                    continue;
                }
                std::string_view v = line.substr(key.size() + 1);
                while (!v.empty() && (v.back() == ' ' || v.back() == '\t' || v.back() == '\r')) {
                    v.remove_suffix(1);
                }
                std::string value;
                if (!v.empty() && (v.front() == '"' || v.front() == '\'')) {
                    const char q = v.front();
                    size_t i = 1;
                    bool closed = false;
                    for (; i < v.size(); ++i) {
                        if (q == '"' && v[i] == '\\' && i + 1 < v.size()) {
                            value += v[++i];
                        } else if (v[i] == q) {
                            closed = true;
                            break;
                        } else {
                            value += v[i];
                        }
                    }
                    if (!closed) {
                        continue;
                    }
                } else {
                    value.assign(v);
                }
                found = string(value);
            }
            return found;
        }

        unsigned count_logical_cores() noexcept {
#if defined(__APPLE__)
            int32_t n = 0;
            if (detail::mach::sysctl_value("hw.logicalcpu", n) && n > 0) {
                return unsigned(n);
            }
#elif defined(__linux__)
            cpu_set_t set;
            CPU_ZERO(&set);
            if (::sched_getaffinity(0, sizeof set, &set) == 0) {
                const int n = CPU_COUNT(&set);
                if (n > 0) {
                    return unsigned(n);
                }
            }
#endif
            const unsigned threads = std::thread::hardware_concurrency();
            return threads ? threads : 1;
        }

        unsigned count_physical_cores() noexcept {
#if defined(__APPLE__)
            int32_t n = 0;
            if (detail::mach::sysctl_value("hw.physicalcpu", n) && n > 0) {
                return unsigned(n);
            }
#elif defined(__linux__)
            std::string seen;
            unsigned count = 0;
            for (unsigned cpu = 0; cpu < 4096; ++cpu) {
                std::string base = "/sys/devices/system/cpu/cpu" + std::to_string(cpu) + "/topology/";
                auto package = detail::_block_read_file(string(base + "physical_package_id"));
                auto core = detail::_block_read_file(string(base + "core_id"));
                if (!package || !core) {
                    if (cpu > 0 && !package) {
                        break;
                    }
                    continue;
                }
                std::string key = "," + std::string(detail::chars_of(as_bytes(package->as_slice()))) + ":" +
                                  std::string(detail::chars_of(as_bytes(core->as_slice())));
                for (auto& c : key) {
                    c = c == '\n' ? ' ' : c;
                }
                key += ",";
                if (seen.find(key) == std::string::npos) {
                    seen += key;
                    ++count;
                }
            }
            if (count > 0) {
                return count;
            }
#endif
            return count_logical_cores();
        }
    }

    namespace detail {
        // a word of its own, not a static local: no guard on the way (0: not counted yet)
        constinit std::atomic<unsigned> logical_cores_counted = 0;

        unsigned count_logical_cores_once() noexcept {
            const unsigned n = count_logical_cores();   // at least 1: never the 0 that means "not counted"
            logical_cores_counted.store(n, std::memory_order_relaxed);
            return n;
        }
    }

    unsigned physical_cores() noexcept {
        static constinit std::atomic<unsigned> counted = 0;
        unsigned n = counted.load(std::memory_order_relaxed);
        if (!n) [[unlikely]] {
            n = detail::count_physical_cores();
            counted.store(n, std::memory_order_relaxed);
        }
        return n;
    }

    expected<memory_info, error> memory() noexcept {
#if defined(__APPLE__)
        namespace mach = detail::mach;
        memory_info m;
        if (!mach::sysctl_value("hw.memsize", m.total)) {
            return detail::fail(last_error("memory"));
        }
        static const unsigned host = mach::sgcl_mach_host_self();   // a send right kept for the process, not one per call
        mach::VmStatistics64 vm = {};
        unsigned count = sizeof vm / sizeof(int);
        if (mach::sgcl_host_statistics64(host, mach::HostVmInfo64, reinterpret_cast<int*>(&vm), &count) != 0) {
            return detail::fail(error(std::make_error_code(std::errc::io_error), "memory"));
        }
        const uint64_t page = uint64_t(::sysconf(_SC_PAGESIZE));
        // speculative pages are counted among the free ones already
        m.available = (uint64_t(vm.free_count) + vm.inactive_count + vm.purgeable_count) * page;
        if (m.available > m.total) {
            m.available = m.total;
        }
        return m;
#else
        auto text = detail::_block_read_file("/proc/meminfo");
        if (!text) {
            return detail::fail(error(text.error().code(), "memory", "/proc/meminfo"));
        }
        std::string_view s = detail::chars_of(as_bytes(text->as_slice()));
        auto field = [&](std::string_view name) -> uint64_t {
            size_t at = s.find(name);
            if (at == std::string_view::npos) {
                return 0;
            }
            at += name.size();
            while (at < s.size() && (s[at] == ' ' || s[at] == ':')) {
                ++at;
            }
            uint64_t v = 0;
            while (at < s.size() && s[at] >= '0' && s[at] <= '9') {
                v = v * 10 + uint64_t(s[at++] - '0');
            }
            return v * 1024;   // kB
        };
        memory_info m;
        m.total = field("MemTotal:");
        m.available = field("MemAvailable:");
        if (!m.total) {
            return detail::fail(error(std::make_error_code(std::errc::io_error), "memory", "/proc/meminfo"));
        }
        return m;
#endif
    }

    expected<load_info, error> load_average() noexcept {
        double loads[3];
        if (::getloadavg(loads, 3) != 3) {
            return detail::fail(error(std::make_error_code(std::errc::not_supported), "load_average"));
        }
        return load_info{loads[0], loads[1], loads[2]};
    }

    expected<duration, error> uptime() noexcept {
#if defined(__APPLE__)
        detail::mach::TimeValue boot = {};
        if (!detail::mach::sysctl_value("kern.boottime", boot)) {
            return detail::fail(last_error("uptime"));
        }
        const auto since = std::chrono::system_clock::now().time_since_epoch() -
                           (std::chrono::seconds(boot.tv_sec) + std::chrono::microseconds(boot.tv_usec));
        return duration(std::chrono::duration_cast<std::chrono::nanoseconds>(since));
#else
        struct timespec t;
        if (::clock_gettime(CLOCK_BOOTTIME, &t) != 0) {
            return detail::fail(last_error("uptime"));
        }
        return duration(std::chrono::seconds(t.tv_sec) + std::chrono::nanoseconds(t.tv_nsec));
#endif
    }

    expected<os_info, error> operating_system() noexcept {
        struct ::utsname u;
        if (::uname(&u) != 0) {
            return detail::fail(last_error("operating_system"));
        }
        os_info o;
        o.kernel = string(u.release);
        o.architecture = string(u.machine);
#if defined(__APPLE__)
        o.name = "macOS";
        // NSProcessInfo's operatingSystemVersion: three NSIntegers
        namespace objc = detail::objc;
        struct Version {
            long major, minor, patch;
        };
        objc::Pool pool;
        if (objc::Object cls = objc::objc_class("NSProcessInfo")) {
            objc::Object info = objc::send<objc::Object>(cls, "processInfo");
#if defined(__x86_64__)
            Version v = objc::send_struct<Version>(info, "operatingSystemVersion");
#else
            Version v = objc::send<Version>(info, "operatingSystemVersion");
#endif
            std::string text = std::to_string(v.major) + "." + std::to_string(v.minor);
            if (v.patch) {
                text += "." + std::to_string(v.patch);
            }
            o.version = string(text);
        }
#else
        auto text = detail::_block_read_file("/etc/os-release");
        if (!text) {
            text = detail::_block_read_file("/usr/lib/os-release");
        }
        if (text) {
            std::string_view s = detail::chars_of(as_bytes(text->as_slice()));
            if (auto n = detail::os_release_value(s, "NAME")) {
                o.name = *n;
            }
            if (auto v = detail::os_release_value(s, "VERSION_ID")) {
                o.version = *v;
            }
        }
        if (o.name.empty()) {
            o.name = string(u.sysname);
        }
#endif
        return o;
    }
}
