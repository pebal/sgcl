//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The tz database built in on a system with none of its own: this program
// is built with SGCL_TIME_NO_SYSTEM_ZONEINFO (tests/CMakeLists.txt), which
// points zone::load at a directory that is not there, as on Windows or in a
// container with no /usr/share/zoneinfo.
#include <sgcl/time/time.h>
#include <sgcl/time/tzdata.h>
#include <tests/types.h>

#include <cstdlib>
#include <string>
#include <thread>
#include <vector>

#if !defined(SGCL_TIME_NO_SYSTEM_ZONEINFO)
#error "built with SGCL_TIME_NO_SYSTEM_ZONEINFO"
#endif

namespace {
    using namespace std::chrono_literals;
    using time::zone;

    std::string text(const sgcl::string& s) {
        return std::string(s.data(), s.size());
    }
}

TEST(Tzdata_NoSystem, LoadsFromTheBuiltInDatabase) {
    zone warsaw = value_of(zone::load("Europe/Warsaw"));
    EXPECT_EQ(text(warsaw.name()), "Europe/Warsaw");
    time::datetime summer = time::date(2026, 7, 1).at(12, 0, warsaw);
    time::datetime winter = time::date(2026, 1, 1).at(12, 0, warsaw);
    EXPECT_EQ(warsaw.offset_at(summer), 2h);
    EXPECT_EQ(warsaw.offset_at(winter), 1h);
    EXPECT_EQ(text(warsaw.abbreviation_at(summer)), "CEST");
    EXPECT_TRUE(warsaw.is_dst_at(summer));
    EXPECT_EQ(text(summer.to_string()), "2026-07-01T12:00:00+02:00");
    // far past the slim table's end: the footer's rule
    time::datetime later = time::date(2090, 7, 1).at(12, 0, warsaw);
    EXPECT_EQ(warsaw.offset_at(later), 2h);
    // and far before it: the history
    time::datetime war = time::date(1944, 7, 1).at(12, 0, warsaw);
    EXPECT_EQ(warsaw.offset_at(war), 2h);
    EXPECT_EQ(text(warsaw.abbreviation_at(war)), "CEST");
    // a second load is the registry's zone
    EXPECT_EQ(value_of(zone::load("Europe/Warsaw")), warsaw);
    EXPECT_EQ(zone("America/New_York").offset_at(time::date(2026, 1, 1).at(0, 0, zone::utc())), -5h);
    EXPECT_EQ(value_of(zone::load("UTC")), zone::utc());
}

TEST(Tzdata_NoSystem, UnknownAndBadNames) {
    auto bad = zone::load("Europe/Atlantis");
    ASSERT_FALSE(bad);
    EXPECT_EQ(text(bad.error().message()), "unknown time zone \"Europe/Atlantis\"");
    auto path = zone::load("../etc/passwd");
    ASSERT_FALSE(path);
    EXPECT_EQ(text(path.error().message()), "not a name of a time zone: \"../etc/passwd\"");
    EXPECT_THROW(zone("Nowhere/Land"), bad_expected_access<time::error>);
}

TEST(Tzdata_NoSystem, AvailableListsTheBuiltInNames) {
    vector<string> names = zone::available();
    EXPECT_GT(names.size(), 590u);
    EXPECT_TRUE(std::is_sorted(names.begin(), names.end()));
    bool warsaw = false;
    for (auto& n : names) {
        warsaw |= n == "Europe/Warsaw";
        ASSERT_TRUE(zone::load(n)) << text(n);
    }
    EXPECT_TRUE(warsaw);
}

// The local zone: TZ naming a zone of the database, read from the built-in
// one; tested in a child so that the zone settled once is this one
TEST(Tzdata_NoSystem, LocalZoneFromTheBuiltInDatabase) {
    if (std::getenv("SGCL_TZDATA_CHILD")) {
        GTEST_SKIP();
    }
    // /etc/localtime of this machine links into the database: its name is
    // found in the built-in one, whose zone local() then is
    zone local = zone::local();
    EXPECT_NE(text(local.name()), "Local");
    EXPECT_TRUE(zone::load(local.name())) << text(local.name());
}

// Many threads load the same zones at once: one zone each
TEST(Tzdata_NoSystem, ConcurrentLoads) {
    std::vector<std::thread> threads;
    std::atomic<int> failures{0};
    for (int i = 0; i < 4; ++i) {
        threads.emplace_back([&failures] {
            for (const char* n : {"Asia/Tokyo", "Europe/Paris", "America/Sao_Paulo", "Australia/Sydney"}) {
                auto a = zone::load(n);
                auto b = zone::load(n);
                if (!a || !b || *a != *b) {
                    ++failures;
                }
            }
        });
    }
    for (auto& t : threads) {
        t.join();
    }
    EXPECT_EQ(failures.load(), 0);
}
