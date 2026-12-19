//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The TZID of a calendar's line is a name from outside that reaches
// time::zone::load (content_line::as_datetime): its case variants resolve to
// nothing and leave the registry of the program's zones as it was (the module
// review of math, time and hash, C1: 20 000 lines of the variants of one TZID
// kept 28 MB for the program's life; DESIGN 1015).
#include <tests/encoding/common.h>

#include <sgcl/encoding/content_line.h>
#include <sgcl/time/zone.h>

#include <cctype>
#include <string>

using namespace sgcl::encoding;
namespace stime = sgcl::time;

namespace {
    std::string variant(const std::string& name, unsigned m) {
        std::string n = name;
        unsigned bit = 0;
        for (auto& c : n) {
            if (std::isalpha(static_cast<unsigned char>(c))) {
                if (m >> bit & 1) {
                    c = std::islower(static_cast<unsigned char>(c)) ? char(std::toupper(static_cast<unsigned char>(c)))
                                                                     : char(std::tolower(static_cast<unsigned char>(c)));
                }
                ++bit;
            }
        }
        return n;
    }

    // The lines DTSTART;TZID=<variant m>:20261103T120000 for m in [from, to);
    // how many of them resolve to a time
    size_t resolve(const std::string& name, unsigned from, unsigned to) {
        size_t resolved = 0;
        for (unsigned m = from; m < to; ++m) {
            auto line = content_line::parse(sgcl::string("DTSTART;TZID=" + variant(name, m) + ":20261103T120000"));
            if (line && line->as_datetime()) {
                ++resolved;
            }
        }
        return resolved;
    }
}

TEST(EncodingTzidNames_Tests, CaseVariantsOfATzidResolveToNothingAndKeepNothing) {
    const std::string name = "America/Argentina/ComodRivadavia";
    if (!stime::zone::load(sgcl::string(name))) {
        GTEST_SKIP() << "no " << name << " in the system's database";
    }
    EXPECT_EQ(resolve(name, 0, 1), 1u);   // the database's spelling
    const size_t before = stime::detail::registry().by_name.size();
    constexpr unsigned N = 500;
    EXPECT_EQ(resolve(name, 1, 1 + N), 0u);
    EXPECT_EQ(stime::detail::registry().by_name.size(), before);
    EXPECT_EQ(resolve(name, 1 + N, 1 + 5 * N), 0u);   // 4n more
    EXPECT_EQ(stime::detail::registry().by_name.size(), before);
}
