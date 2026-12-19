//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// io's users and groups (Go's os/user) against Python's pwd, grp and os
// modules, which read the same database through the C library.
#if !defined(_WIN32)

#include <tests/types.h>
#include <tests/io/capped_command.h>
#include <tests/common/temp_dir.h>
#include <src/io/detail/user.h>   // full_name_of (the library's, DESIGN 1585)

#include <algorithm>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace {
    namespace io = sgcl::io;
    using sgcl::string;

    std::string python(const std::string& code) {
        io::command c = io_capped::command(io_capped::query_cap, "python3", "-c", string(code));
        auto out = c.output();
        io_capped::dropped(c, io_capped::query_cap);
        EXPECT_TRUE(out) << out.error().message();
        std::string text = out ? std::string(out->as_string_view()) : std::string();
        while (!text.empty() && text.back() == '\n') {
            text.pop_back();
        }
        return text;
    }

    std::vector<uint32_t> numbers(const std::string& text) {
        std::vector<uint32_t> out;
        std::istringstream in(text);
        uint32_t n;
        while (in >> n) {
            out.push_back(n);
        }
        return out;
    }

    std::vector<uint32_t> plain(const sgcl::vector<uint32_t>& v) {
        return std::vector<uint32_t>(v.begin(), v.end());
    }
}

TEST(IoUser_Tests, TheIdsOfTheProcess) {
    auto ids = numbers(python("import os; print(os.getuid(), os.geteuid(), os.getgid(), os.getegid())"));
    ASSERT_EQ(ids.size(), 4u);
    EXPECT_EQ(io::uid(), ids[0]);
    EXPECT_EQ(io::euid(), ids[1]);
    EXPECT_EQ(io::gid(), ids[2]);
    EXPECT_EQ(io::egid(), ids[3]);
}

TEST(IoUser_Tests, TheCurrentUser) {
    auto me = io::current_user();
    ASSERT_TRUE(me) << me.error().message();
    EXPECT_EQ(me->uid, io::uid());
    std::string expected = python("import pwd, os; p = pwd.getpwuid(os.getuid()); print(p.pw_name); print(p.pw_gid); "
                                  "print(p.pw_gecos.split(',')[0]); print(p.pw_dir); print(p.pw_shell)");
    std::string got = std::string(me->name.as_string_view()) + "\n" + std::to_string(me->gid) + "\n" + std::string(me->full_name.as_string_view()) +
                      "\n" + std::string(me->home.as_string_view()) + "\n" + std::string(me->shell.as_string_view());
    EXPECT_EQ(got, expected);
}

TEST(IoUser_Tests, ByNameAndById) {
    auto root = io::lookup_user(0u);
    ASSERT_TRUE(root) << root.error().message();
    EXPECT_EQ(root->uid, 0u);
    EXPECT_EQ(std::string(root->name.as_string_view()), python("import pwd; print(pwd.getpwuid(0).pw_name)"));
    auto again = io::lookup_user(root->name);
    ASSERT_TRUE(again);
    EXPECT_EQ(again->uid, 0u);
    EXPECT_EQ(again->home, root->home);
    EXPECT_EQ(again->shell, root->shell);
    auto me = io::lookup_user(io::current_user().value().name);
    ASSERT_TRUE(me);
    EXPECT_EQ(me->uid, io::uid());
}

TEST(IoUser_Tests, TheOwnUserIsKept) {
    // looked up once, as Go's os/user keeps user.Current: by id and by name
    // the same entry, its strings the same objects
    const io::user a = io::lookup_user(io::uid()).value();
    const io::user b = io::lookup_user(io::uid()).value();
    const io::user c = io::lookup_user(a.name).value();
    EXPECT_EQ(a.name.data(), b.name.data());
    EXPECT_EQ(a.home.data(), c.home.data());
    EXPECT_EQ(c.uid, io::uid());
    EXPECT_EQ(io::current_user().value().shell.data(), a.shell.data());
    // another user is looked up in the database: root, uid 0, is on every system
    if (io::uid() != 0) {
        const io::user root = io::lookup_user(0u).value();
        EXPECT_EQ(root.uid, 0u);
        EXPECT_EQ(io::lookup_user(root.name).value().uid, 0u);
    }
}

TEST(IoUser_Tests, AnUnknownUser) {
    for (const char* name : {"sgcl-no-such-user", ""}) {
        auto u = io::lookup_user(string(name));
        ASSERT_FALSE(u) << name;
        EXPECT_EQ(u.error().code(), io::errc::unknown_user);
        EXPECT_EQ(u.error().op(), "lookup_user");
        EXPECT_EQ(u.error().path(), name);
    }
    auto by_id = io::lookup_user(3999999999u);
    ASSERT_FALSE(by_id);
    EXPECT_EQ(by_id.error().code(), io::errc::unknown_user);
    EXPECT_EQ(by_id.error().message(), "lookup_user 3999999999: unknown user");
}

TEST(IoUser_Tests, Groups) {
    auto zero = io::lookup_group(0u);
    ASSERT_TRUE(zero) << zero.error().message();
    EXPECT_EQ(zero->gid, 0u);
    EXPECT_EQ(std::string(zero->name.as_string_view()), python("import grp; print(grp.getgrgid(0).gr_name)"));
    auto by_name = io::lookup_group(zero->name);
    ASSERT_TRUE(by_name);
    EXPECT_EQ(by_name->gid, 0u);
    auto primary = io::lookup_group(io::gid());
    ASSERT_TRUE(primary);
    EXPECT_EQ(std::string(primary->name.as_string_view()), python("import grp, os; print(grp.getgrgid(os.getgid()).gr_name)"));
}

TEST(IoUser_Tests, AnUnknownGroup) {
    auto g = io::lookup_group(string("sgcl-no-such-group"));
    ASSERT_FALSE(g);
    EXPECT_EQ(g.error().code(), io::errc::unknown_group);
    EXPECT_EQ(g.error().message(), "lookup_group sgcl-no-such-group: unknown group");
    auto by_id = io::lookup_group(3999999999u);
    ASSERT_FALSE(by_id);
    EXPECT_EQ(by_id.error().code(), io::errc::unknown_group);
    EXPECT_EQ(by_id.error().path(), "3999999999");
}

// A name with a NUL inside names no account and no group: unknown_user and
// unknown_group, the whole name in the path, before the database, which
// would look up the name cut at the NUL. On the old code "<me>\0x" gave the
// process's own user and "<group 0>\0x" group 0 (DESIGN 1512)
TEST(IoUser_Tests, ANameWithANulNamesNoEntry) {
    auto me = io::lookup_user(io::uid());
    ASSERT_TRUE(me) << me.error().message();
    const std::string user_cut = std::string(me->name.as_string_view()) + std::string("\0x", 2);
    for (const std::string& name : {user_cut, std::string("root\0", 5), std::string("\0root", 5)}) {
        auto u = io::lookup_user(string(name));
        ASSERT_FALSE(u) << "found through the cut name";
        EXPECT_EQ(u.error().code(), io::errc::unknown_user);
        EXPECT_EQ(u.error().op(), "lookup_user");
        EXPECT_EQ(std::string(u.error().path().as_string_view()), name);
    }
    auto zero = io::lookup_group(0u);
    ASSERT_TRUE(zero);
    const std::string group_cut = std::string(zero->name.as_string_view()) + std::string("\0x", 2);
    auto g = io::lookup_group(string(group_cut));
    ASSERT_FALSE(g) << "found through the cut name";
    EXPECT_EQ(g.error().code(), io::errc::unknown_group);
    EXPECT_EQ(std::string(g.error().path().as_string_view()), group_cut);
    EXPECT_EQ(std::string(g.error().message().as_string_view()), "lookup_group " + std::string(zero->name.as_string_view()) + "\\x00x: unknown group");   // the NUL escaped
    // an empty group name: no group on this machine either (macOS)
    EXPECT_EQ(io::lookup_group(string("")).error().code(), io::errc::unknown_group);
}

TEST(IoUser_Tests, TheGroupsOfAUser) {
    io::user me = io::current_user().value();
    auto ids = io::group_ids(me);
    ASSERT_TRUE(ids) << ids.error().message();
    auto got = plain(*ids);
    ASSERT_FALSE(got.empty());
    EXPECT_EQ(got.front(), me.gid);
    auto oracle = numbers(python("import os, pwd; p = pwd.getpwuid(os.getuid()); print(*os.getgrouplist(p.pw_name, p.pw_gid))"));
    EXPECT_EQ(std::set<uint32_t>(got.begin(), got.end()), std::set<uint32_t>(oracle.begin(), oracle.end()));
    EXPECT_EQ(std::set<uint32_t>(got.begin(), got.end()).size(), got.size());   // no repeats
    // a user the database does not know: its primary group alone
    io::user nobody_known;
    nobody_known.name = "sgcl-no-such-user";
    nobody_known.gid = 12345;
    auto alone = io::group_ids(nobody_known);
    ASSERT_TRUE(alone);
    EXPECT_EQ(plain(*alone), std::vector<uint32_t>{12345});
}

// A user's name is a field the program sets: one with a NUL inside names no
// account, so the user has its primary group alone, as one the database does
// not know, before getgrouplist, which would take the name cut at the NUL.
// On the old code "root\0x" with gid 12345 gave root's groups (DESIGN 1512)
TEST(IoUser_Tests, TheGroupsOfANameWithANul) {
    auto root = io::lookup_user(0u);
    ASSERT_TRUE(root) << root.error().message();
    auto roots = io::group_ids(*root);
    ASSERT_TRUE(roots) << roots.error().message();
    ASSERT_GT(roots->size(), 1u) << "root is in more groups than its primary one: the test sees the cut name";
    for (const std::string& name : {std::string(root->name.as_string_view()) + std::string("\0x", 2), std::string("\0", 1)}) {
        io::user u;
        u.name = string(name);
        u.gid = 12345;
        auto ids = io::group_ids(u);
        ASSERT_TRUE(ids) << ids.error().message();
        EXPECT_EQ(plain(*ids), std::vector<uint32_t>{12345}) << "the groups of the name cut at the NUL";
    }
}

TEST(IoUser_Tests, TheGroupsOfTheProcess) {
    auto ids = io::group_ids();
    ASSERT_TRUE(ids) << ids.error().message();
    auto got = plain(*ids);
    ASSERT_FALSE(got.empty());
    EXPECT_EQ(got.front(), io::egid());
    auto oracle = numbers(python("import os; print(os.getegid(), *os.getgroups())"));
    EXPECT_EQ(std::set<uint32_t>(got.begin(), got.end()), std::set<uint32_t>(oracle.begin(), oracle.end()));
    EXPECT_EQ(std::set<uint32_t>(got.begin(), got.end()).size(), got.size());
}

TEST(IoUser_Tests, Umask) {
    auto before = io::umask(io::permissions(077));
    EXPECT_EQ(io::umask(io::permissions(027)), io::permissions(077));
    // the bits outside rwxrwxrwx are dropped
    EXPECT_EQ(io::umask(io::permissions(07777)), io::permissions(027));
    EXPECT_EQ(io::umask(before), io::permissions(0777));
    auto dir = io::make_temp_dir(sgcl_test::temp_root_str(), "sgcl-umask-*").value();
    auto restore = io::umask(io::permissions(077));
    ASSERT_TRUE(io::write_file(io::path::join(dir, "f"), "x"));
    EXPECT_EQ(io::stat(io::path::join(dir, "f")).value().mode & io::permissions::all, io::permissions(0600));
    io::umask(restore);
    io::remove_all(dir);
}

TEST(IoUser_Tests, TheFullNameIsTheGecosUpToAComma) {
    EXPECT_EQ(io::detail::full_name_of("Ada Lovelace,Room 1,555"), "Ada Lovelace");
    EXPECT_EQ(io::detail::full_name_of("Ada"), "Ada");
    EXPECT_EQ(io::detail::full_name_of(""), "");
    EXPECT_EQ(io::detail::full_name_of(",x"), "");
    EXPECT_EQ(io::detail::full_name_of(nullptr), "");
}

TEST(IoUser_Tests, FromManyThreads) {
    std::vector<std::thread> threads;
    std::atomic<int> failures = 0;
    for (int t = 0; t < 8; ++t) {
        threads.emplace_back([&] {
            for (int i = 0; i < 200; ++i) {
                auto r = io::lookup_user(0u);
                auto g = io::lookup_group(0u);
                auto n = io::lookup_user(string("sgcl-no-such-user"));
                if (!r || r->uid != 0 || !g || n) {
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

#endif
