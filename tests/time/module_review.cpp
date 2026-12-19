//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// What the module review of math, time and hash found in time (DESIGN 1015):
// zone::load admits a name only as the database spells it, so the registry
// of the program's zones holds at most the database's names (C1: on a file
// system that ignores case every case variant of a name opened the same
// file and became a zone of its own, kept for good); a name from outside
// goes into load's message escaped (D8); date_format is a handle of the
// atomic protocol, == by its state (D7).
#include <sgcl/core/atomic.h>
#include <sgcl/time/localized.h>
#include <sgcl/time/time.h>
#include <src/time/detail/files.h>
#include <tests/common/temp_dir.h>
#include <tests/types.h>

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {
    using time::zone;

    std::string text(const sgcl::string& s) {
        return std::string(s.data(), s.size());
    }

    size_t registry_size() {
        return time::detail::registry().by_name.size();
    }

    // The m-th spelling of `name` with the case of its letters flipped by
    // the bits of m (m = 0 is the name itself)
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

    // Loads the variants [from, to) of the name; returns how many loaded
    size_t load_variants(const std::string& name, unsigned from, unsigned to) {
        size_t loaded = 0;
        for (unsigned m = from; m < to; ++m) {
            if (zone::load(sgcl::string(variant(name, m)))) {
                ++loaded;
            }
        }
        return loaded;
    }
}

// C1: a name the database does not spell so is unknown, whatever the file
// system finds under it (the review: "europe/warsaw" loaded as a zone of its
// own, unequal to Europe/Warsaw)
TEST(TimeModuleReview_Tests, ANameIsTheDatabasesSpelling) {
    auto warsaw = zone::load("Europe/Warsaw");
    if (!warsaw) {
        GTEST_SKIP() << "no Europe/Warsaw in the system's database";
    }
    EXPECT_EQ(text(warsaw->name()), "Europe/Warsaw");
    for (const char* name : {"europe/warsaw", "EUROPE/WARSAW", "Europe/warsaw", "europe/Warsaw", "utc", "Etc/utc"}) {
        auto z = zone::load(name);
        ASSERT_FALSE(z) << name;
        EXPECT_EQ(text(z.error().message()), "unknown time zone \"" + std::string(name) + "\"");
        EXPECT_EQ(z.error().offset(), 0u);
    }
    // the database's own spellings load, and load as themselves
    for (const char* name : {"Etc/UTC", "Etc/GMT+5", "America/New_York", "America/Argentina/Buenos_Aires"}) {
        auto z = zone::load(name);
        ASSERT_TRUE(z) << name;
        EXPECT_EQ(text(z->name()), name);
    }
    EXPECT_TRUE(zone::load("UTC"));
}

// C1: n and 4n case variants leave the registry as it was (the review: 20 000
// variants kept 24 MB for the program's life)
TEST(TimeModuleReview_Tests, CaseVariantsLeaveTheRegistryAsItWas) {
    const std::string name = "America/Argentina/ComodRivadavia";   // 28 letters: 2^28 spellings
    if (!zone::load(sgcl::string(name))) {
        GTEST_SKIP() << "no " << name << " in the system's database";
    }
    const size_t before = registry_size();
    constexpr unsigned N = 500;
    EXPECT_EQ(load_variants(name, 1, 1 + N), 0u);
    EXPECT_EQ(registry_size(), before);
    EXPECT_EQ(load_variants(name, 1 + N, 1 + 5 * N), 0u);   // 4n more
    EXPECT_EQ(registry_size(), before);
    EXPECT_TRUE(zone::load(sgcl::string(name)));
    EXPECT_EQ(registry_size(), before);
}

// C1: every name the database lists loads under its own name, and the
// registry then holds no more than the database's names (and the names
// loaded before, all of them the database's)
TEST(TimeModuleReview_Tests, TheRegistryHoldsAtMostTheDatabasesNames) {
    auto names = zone::available();
    if (names.empty()) {
        GTEST_SKIP() << "no database on the system";
    }
    for (const auto& n : names) {
        auto z = zone::load(n);
        ASSERT_TRUE(z) << text(n);
        EXPECT_EQ(z->name(), n);
    }
    EXPECT_LE(registry_size(), time::detail::database_size());
}

// C1's listing, made at the first load: files_under reads the directories
// itself (readdir, its entry types) where std::filesystem's iterator and
// relative() took 60 ms for the database; the two are held equal, on the
// system's database and on a tree with the cases (a skipped directory at
// the top, a link to a directory, a link to a file, depth). The oracle takes
// each path lexically relative to the root: relative() made it canonical,
// so a link to a zone (US/Eastern -> ../America/New_York, as Linux databases
// spell their aliases) was listed under its target's name, twice, and its
// own name was lost to available()
namespace {
    std::vector<std::string> files_by_std(const std::string& root, const std::vector<std::string>& skip) {
        namespace fs = std::filesystem;
        std::vector<std::string> out;
        std::error_code ec;
        fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec), end;
        for (; !ec && it != end; it.increment(ec)) {
            std::error_code tec;
            auto status = it->symlink_status(tec);
            std::string relative = it->path().lexically_relative(root).generic_string();
            if (fs::is_directory(status)) {
                if (it.depth() == 0 && std::find(skip.begin(), skip.end(), relative) != skip.end()) {
                    it.disable_recursion_pending();
                }
                continue;
            }
            if (!fs::is_symlink(status) || !fs::is_directory(it->status(tec))) {
                out.push_back(relative);
            }
        }
        std::sort(out.begin(), out.end());
        return out;
    }

    std::vector<std::string> files_by_library(const std::string& root, const std::vector<std::string>& skip) {
        auto out = time::detail::files_under(root, skip);
        std::sort(out.begin(), out.end());
        return out;
    }
}

TEST(TimeModuleReview_Tests, TheListingIsStdFilesystems) {
    for (const char* root : {"/usr/share/zoneinfo/", "/var/db/timezone/zoneinfo"}) {
        if (std::filesystem::is_directory(root)) {
            EXPECT_EQ(files_by_library(root, {"posix", "right"}), files_by_std(root, {"posix", "right"})) << root;
        }
    }
    sgcl_test::TempDir dir("sgcl-zones");
    namespace fs = std::filesystem;
    fs::create_directories(dir / "Area" / "Deeper" / "Deepest");
    fs::create_directories(dir / "posix" / "Area");
    fs::create_directories(dir / "Other" / "posix");
    for (const char* f : {"Top", "Area/One", "Area/Deeper/Two", "Area/Deeper/Deepest/Three", "posix/Area/Skipped", "Other/posix/Kept"}) {
        std::ofstream(dir / f) << "TZif";
    }
    fs::create_directory_symlink(dir / "Area", dir / "LinkToArea");
    fs::create_symlink(dir / "Top", dir / "Area" / "LinkToTop");
    const std::vector<std::string> want{"Area/Deeper/Deepest/Three", "Area/Deeper/Two", "Area/LinkToTop", "Area/One",
                                        "Other/posix/Kept", "Top"};
    EXPECT_EQ(files_by_std(dir.str(), {"posix", "right"}), want);
    EXPECT_EQ(files_by_library(dir.str(), {"posix", "right"}), want);
    EXPECT_EQ(files_by_library(dir.str() + "/", {"posix", "right"}), want);
    EXPECT_TRUE(time::detail::files_under((dir / "absent").string(), {}).empty());
}

// D8: a name from outside goes into the message escaped: a newline, ESC and a
// byte that is not UTF-8 as \x0A, \x1B and \xFF
TEST(TimeModuleReview_Tests, ANameGoesIntoTheMessageEscaped) {
    const std::string name = "x\n\x1b[31mINJECTED\xff";
    auto z = zone::load(sgcl::string(name));
    ASSERT_FALSE(z);
    const std::string m = text(z.error().message());
    EXPECT_EQ(m, "not a name of a time zone: \"x\\x0A\\x1B[31mINJECTED\\xFF\"");
    for (unsigned char c : m) {
        EXPECT_TRUE(c >= 0x20 && c < 0x7F) << int(c);
    }
    // valid UTF-8 outside ASCII stays readable (RULES §4 "Errors")
    auto u = zone::load(sgcl::string("Europe/Kraków"));
    ASSERT_FALSE(u);
    EXPECT_EQ(text(u.error().message()), "not a name of a time zone: \"Europe/Kraków\"");
}

// D7: date_format joins the handle protocol; == by its state
static_assert(sgcl::req::handle<time::date_format>);

TEST(TimeModuleReview_Tests, DateFormatIsAHandle) {
    time::date_format a(txt::locale("en"), time::style::medium);
    time::date_format b = a;
    time::date_format c(txt::locale("en"), time::style::medium);
    EXPECT_TRUE(a == b);
    EXPECT_FALSE(a == c);   // made alike, two states
    EXPECT_EQ(a.pattern(), c.pattern());
    sgcl::atomic<time::date_format> at(a);
    EXPECT_TRUE(at.load() == a);
    at.store(c);
    EXPECT_TRUE(at.load() == c);
    EXPECT_TRUE(at.exchange(a) == c);
    EXPECT_TRUE(at.load() == a);
    time::date_format moved = std::move(b);   // a move copies the word: the same handle
    EXPECT_TRUE(moved == a);
    EXPECT_TRUE(b == a);
}
