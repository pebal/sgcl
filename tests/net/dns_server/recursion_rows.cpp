//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The rows of the rules lint's G2 in dns_server (package 1213, DESIGN 545,
// 1213): a master file's $INCLUDEs read by a loop over the files open, 8
// files below the zone's, on a thread of exactly 128 KB
// (tests/common/small_stack.h), a ninth refused with every file's place in
// the error; a blocklist's name of Unicode read once more as IDNA's ASCII,
// without a call back.
#include <tests/net/dns_server/name_server_common.h>
#include <tests/common/small_stack.h>

#include <filesystem>
#include <fstream>
#include <string>

using namespace ns_test;

namespace {
    std::filesystem::path temp_dir(const char* name) {
        auto d = std::filesystem::temp_directory_path() / (std::string("sgcl_dns_rows_") + name + "_" + std::to_string(::getpid()));
        std::filesystem::create_directories(d);
        return d;
    }
}

// main.zone includes c1.zone, c1 c2, ... c8: c8 is the eighth file below
// the zone's and reads; an $INCLUDE in it is the ninth, refused. Each file's
// record found, the origin of an $INCLUDE kept to its file
TEST(DnsRecursionRows, IncludesAtTheLimitOnASmallStack) {
    auto d = temp_dir("include_rows");
    const std::string main_path = (d / "main.zone").string();
    auto chain = [&](bool ninth) {
        std::ofstream(d / "main.zone") << "$ORIGIN rows.test.\n@ SOA ns h 1 2 3 4 5\n$INCLUDE c1.zone sub\nafter A 192.0.2.99\n";
        for (int k = 1; k <= 8; ++k) {
            std::ofstream f(d / ("c" + std::to_string(k) + ".zone"));
            f << "r" << k << " A 192.0.2." << k << "\n";
            if (k < 8) {
                f << "$INCLUDE c" << (k + 1) << ".zone\n";
            } else if (ninth) {
                f << "$INCLUDE c9.zone\n";
            }
        }
        std::ofstream(d / "c9.zone") << "r9 A 192.0.2.9\n";
    };
    size_t found = 0;
    bool after = false, ok8 = false, ok9 = true;
    std::string why9;
    chain(false);
    small_stack::on_stack([&] {
        auto z = dns::zone::load(sgcl::string(main_path));
        ok8 = bool(z);
        if (z) {
            for (int k = 1; k <= 8; ++k) {
                found += z->find(std::string("r" + std::to_string(k) + ".sub.rows.test."), dns::type::a).size();
            }
            after = z->find("after.rows.test.", dns::type::a).size() == 1;
        }
    }, 128 * 1024);
    chain(true);
    small_stack::on_stack([&] {
        auto z = dns::zone::load(sgcl::string(main_path));
        ok9 = bool(z);
        if (!z) {
            why9 = str(z.error().message());
        }
    }, 128 * 1024);
    EXPECT_TRUE(ok8);
    EXPECT_EQ(found, 8u);
    EXPECT_TRUE(after);   // the origin restored after the file
    EXPECT_FALSE(ok9);
    // each file's line and path, outermost first, then the reason
    std::string want = "line 3: " + (d / "c1.zone").string() + ": ";
    for (int k = 2; k <= 8; ++k) {
        want += "line 2: " + (d / ("c" + std::to_string(k) + ".zone")).string() + ": ";
    }
    want += "line 2: $INCLUDE nested past 8 files";
    EXPECT_NE(why9.find(want), std::string::npos) << why9;
    // a file that includes itself: the same refusal, on the same stack
    std::ofstream(d / "loop.zone") << "$ORIGIN l.test.\n@ SOA ns h 1 2 3 4 5\n$INCLUDE loop.zone\n";
    bool loop = true;
    small_stack::on_stack([&] {
        loop = bool(dns::zone::load(sgcl::string((d / "loop.zone").string())));
    }, 128 * 1024);
    EXPECT_FALSE(loop);
    std::filesystem::remove_all(d);
}

// A name of Unicode in a list: IDNA's ASCII, read as a
// name once more; a name IDNA refuses is no entry
TEST(DnsRecursionRows, UnicodeNamesOfABlocklist) {
    auto b = dns::blocklist::parse("||bücher.example.test^\nwww.bücher.test\n||a\xc3.test^\n");
    EXPECT_TRUE(b.contains("xn--bcher-kva.example.test."));
    EXPECT_TRUE(b.contains("sub.xn--bcher-kva.example.test."));
    EXPECT_TRUE(b.contains("www.xn--bcher-kva.test."));
    EXPECT_FALSE(b.contains("xn--bcher-kva.test."));
    EXPECT_EQ(b.size(), 2u);
    EXPECT_EQ(b.invalid(), 1u);
}
