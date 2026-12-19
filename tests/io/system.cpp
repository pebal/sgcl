//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// io's system information against the system's own tools (sysctl, vm_stat,
// sw_vers, uname, uptime) and Python's os and platform modules.
#if !defined(_WIN32)

#include <tests/types.h>
#include <tests/io/capped_command.h>

#include <algorithm>
#include <cstdlib>
#include <sstream>
#include <string>
#include <thread>

namespace {
    namespace io = sgcl::io;
    using sgcl::string;

    // A reference program's output (a command of io_capped::command, under
    // the query's cap)
    std::string run(io::command c) {
        auto out = c.output();
        io_capped::dropped(c, io_capped::query_cap);
        EXPECT_TRUE(out) << out.error().message();
        std::string text = out ? std::string(out->as_string_view()) : std::string();
        while (!text.empty() && (text.back() == '\n' || text.back() == ' ')) {
            text.pop_back();
        }
        return text;
    }

    std::string python(const char* code) {
        return run(io_capped::command(io_capped::query_cap, "python3", "-c", code));
    }
}

TEST(IoSystem_Tests, TheCores) {
    EXPECT_EQ(io::logical_cores(), unsigned(std::stoul(python("import os; print(os.cpu_count())"))));
    EXPECT_GE(io::logical_cores(), io::physical_cores());
    EXPECT_GE(io::physical_cores(), 1u);
#if defined(__APPLE__)
    EXPECT_EQ(io::physical_cores(), unsigned(std::stoul(run(io_capped::command(io_capped::query_cap, "sysctl", "-n", "hw.physicalcpu")))));
    EXPECT_EQ(io::logical_cores(), unsigned(std::stoul(run(io_capped::command(io_capped::query_cap, "sysctl", "-n", "hw.logicalcpu")))));
#endif
}

// The count is made once and kept: after the first call the word the inline
// logical_cores() reads holds it, never the 0 that means "not counted", and
// every later call answers it, on this thread and on others
TEST(IoSystem_Tests, TheCoresAreCountedOnce) {
    const unsigned n = io::logical_cores();
    EXPECT_GE(n, 1u);
    EXPECT_EQ(io::detail::logical_cores_counted.load(std::memory_order_relaxed), n);
    EXPECT_EQ(io::detail::count_logical_cores(), n);
    EXPECT_EQ(io::detail::count_logical_cores_once(), n);   // a second count stores the same
    unsigned seen = 0;
    std::thread([&] { seen = io::logical_cores(); }).join();
    EXPECT_EQ(seen, n);
}

// The available memory against vm_stat's free, speculative, inactive and purgeable
// pages, read just before and just after it: a live machine (fuzzers,
// builds) moves gigabytes between two readings, so the value is held to
// the range of the two, widened by 5% of the total, and taken again (five
// tries) while the machine moves faster than that. A wrong unit (pages for
// bytes) or a wrong field stays out of it every time
TEST(IoSystem_Tests, TheMemory) {
    auto m = io::memory();
    ASSERT_TRUE(m) << m.error().message();
#if defined(__APPLE__)
    EXPECT_EQ(m->total, std::stoull(run(io_capped::command(io_capped::query_cap, "sysctl", "-n", "hw.memsize"))));
    const uint64_t page = uint64_t(::sysconf(_SC_PAGESIZE));
    auto vm_available = [&] {
        std::string text = run(io_capped::command(io_capped::query_cap, "vm_stat"));
        auto pages = [&](const char* name) -> uint64_t {
            auto at = text.find(name);
            if (at == std::string::npos) {
                return 0;
            }
            at = text.find(':', at) + 1;
            return std::stoull(text.substr(at));
        };
        // vm_stat prints "Pages free" without the speculative pages (free_count - speculative_count),
        // which the kernel's free_count and so io::memory() count among the free ones
        return (pages("Pages free") + pages("Pages speculative") + pages("Pages inactive") + pages("Pages purgeable")) * page;
    };
    const double slack = double(m->total) * 0.05;
    bool within = false;
    std::string seen;
    for (int attempt = 0; attempt < 5 && !within; ++attempt) {
        const uint64_t before = vm_available();
        auto now = io::memory();
        const uint64_t after = vm_available();
        ASSERT_TRUE(now) << now.error().message();
        const double low = double(std::min(before, after)) - slack;
        const double high = double(std::max(before, after)) + slack;
        within = double(now->available) >= low && double(now->available) <= high;
        seen += std::to_string(before) + " <= " + std::to_string(now->available) + " <= " + std::to_string(after) + "; ";
    }
    EXPECT_TRUE(within) << "vm_stat before <= io::memory().available <= after, within 5% of the total: " << seen;
#else
    EXPECT_EQ(m->total / 1024, std::stoull(python("print([l.split()[1] for l in open('/proc/meminfo') if l.startswith('MemTotal')][0])")));
#endif
    EXPECT_GT(m->available, 0u);
    EXPECT_LE(m->available, m->total);
}

TEST(IoSystem_Tests, TheLoad) {
    auto l = io::load_average();
    ASSERT_TRUE(l) << l.error().message();
    std::istringstream in(python("import os; print(*os.getloadavg())"));
    double one, five, fifteen;
    in >> one >> five >> fifteen;
    EXPECT_NEAR(l->one, one, std::max(2.0, one * 0.3));
    EXPECT_NEAR(l->five, five, std::max(2.0, five * 0.3));
    EXPECT_NEAR(l->fifteen, fifteen, std::max(2.0, fifteen * 0.3));
    EXPECT_GE(l->one, 0.0);
}

TEST(IoSystem_Tests, TheUptime) {
    auto u = io::uptime();
    ASSERT_TRUE(u) << u.error().message();
#if defined(__APPLE__)
    // kern.boottime as sysctl prints it: { sec = 1759700000, usec = 123 } ...
    std::string text = run(io_capped::command(io_capped::query_cap, "sysctl", "-n", "kern.boottime"));
    auto at = text.find("sec = ");
    ASSERT_NE(at, std::string::npos) << text;
    const long boot = std::stol(text.substr(at + 6));
    const long expected = long(std::time(nullptr)) - boot;
    EXPECT_NEAR(double(u->seconds()), double(expected), 2.0);
#endif
    EXPECT_GT(u->seconds(), 0.0);
}

TEST(IoSystem_Tests, TheOperatingSystem) {
    auto o = io::operating_system();
    ASSERT_TRUE(o) << o.error().message();
    EXPECT_EQ(o->kernel, string(run(io_capped::command(io_capped::query_cap, "uname", "-r"))));
    EXPECT_EQ(o->architecture, string(run(io_capped::command(io_capped::query_cap, "uname", "-m"))));
#if defined(__APPLE__)
    EXPECT_EQ(o->name, "macOS");
    EXPECT_EQ(o->version, string(run(io_capped::command(io_capped::query_cap, "sw_vers", "-productVersion"))));
#else
    EXPECT_FALSE(o->name.empty());
#endif
}

TEST(IoSystem_Tests, TheFieldsOfOsRelease) {
    using io::detail::os_release_value;
    const char* text =
        "NAME=\"Ubuntu\"\n"
        "VERSION_ID=\"24.04\"\n"
        "ID=ubuntu\n"
        "PRETTY_NAME='Ubuntu 24.04 LTS'\n"
        "QUOTED=\"a \\\"b\\\" \\$c \\\\\"\n"
        "BROKEN=\"open\n"
        "TRAILING=x  \r\n"
        "# a comment\n"
        "ID=later\n";
    EXPECT_EQ(os_release_value(text, "NAME").value(), "Ubuntu");
    EXPECT_EQ(os_release_value(text, "VERSION_ID").value(), "24.04");
    EXPECT_EQ(os_release_value(text, "ID").value(), "later");
    EXPECT_EQ(os_release_value(text, "PRETTY_NAME").value(), "Ubuntu 24.04 LTS");
    EXPECT_EQ(os_release_value(text, "QUOTED").value(), "a \"b\" $c \\");
    EXPECT_FALSE(os_release_value(text, "BROKEN"));
    EXPECT_EQ(os_release_value(text, "TRAILING").value(), "x");
    EXPECT_FALSE(os_release_value(text, "MISSING"));
    EXPECT_FALSE(os_release_value(text, "NAM"));
    EXPECT_FALSE(os_release_value("", "NAME"));
    EXPECT_EQ(os_release_value("NAME=", "NAME").value(), "");
}

TEST(IoSystem_Tests, ValuesCompared) {
    EXPECT_EQ(io::memory_info{}, (io::memory_info{0, 0}));
    EXPECT_NE((io::load_info{1, 2, 3}), io::load_info{});
}

#endif
