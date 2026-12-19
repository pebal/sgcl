//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The directories the platform names: data_dir, state_dir, runtime_dir and
// the user's documents, downloads, desktop and pictures. On macOS against
// the system (sysdir, getconf DARWIN_USER_TEMP_DIR); the XDG rules, which
// Linux takes, through their helpers here on every system: the variables of
// the base directory specification and the file of xdg-user-dirs. Audit
// io-rest 12: cache_dir and config_dir ignore a relative XDG variable as
// the others do (Linux); home_dir without HOME from the reentrant lookup.
#if !defined(_WIN32)

#include <tests/types.h>
#include <tests/io/capped_command.h>
#include <tests/common/refused_start.h>
#include <tests/common/temp_dir.h>
#include <tests/common/waiting_path.h>

#include <cstdlib>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

#include <pwd.h>

namespace {
    namespace io = sgcl::io;
    using sgcl::string;

    // HOME set for the scope, put back after
    struct Home {
        std::string old;
        bool had;

        explicit Home(const std::string& to) {
            const char* h = std::getenv("HOME");
            had = h != nullptr;
            old = h ? h : "";
            ::setenv("HOME", to.c_str(), 1);
        }

        ~Home() {
            if (had) {
                ::setenv("HOME", old.c_str(), 1);
            } else {
                ::unsetenv("HOME");
            }
        }
    };

    std::string home() {
        return std::string(io::home_dir().value().as_string_view());
    }
}

#if defined(__APPLE__)
TEST(IoKnownDirs_Tests, AsMacOSNamesThem) {
    EXPECT_EQ(io::documents_dir().value(), home() + "/Documents");
    EXPECT_EQ(io::downloads_dir().value(), home() + "/Downloads");
    EXPECT_EQ(io::desktop_dir().value(), home() + "/Desktop");
    EXPECT_EQ(io::pictures_dir().value(), home() + "/Pictures");
    EXPECT_EQ(io::data_dir().value(), home() + "/Library/Application Support");
    EXPECT_EQ(io::state_dir().value(), home() + "/Library/Application Support");
    EXPECT_EQ(io::data_dir().value(), io::config_dir().value());
}

TEST(IoKnownDirs_Tests, TheRuntimeDirectoryIsTheUsersTemporaryOne) {
    io::command c = io_capped::command(io_capped::query_cap, "getconf", "DARWIN_USER_TEMP_DIR");
    auto said = c.output();
    ASSERT_FALSE(io_capped::dropped(c, io_capped::query_cap));
    std::string expected(said.value().as_string_view());
    while (!expected.empty() && (expected.back() == '\n' || expected.back() == '/')) {
        expected.pop_back();
    }
    EXPECT_EQ(io::runtime_dir().value(), expected);
    EXPECT_TRUE(io::is_directory(io::runtime_dir().value()));
}

TEST(IoKnownDirs_Tests, UnderTheHomeOfHOME) {
    Home h("/Users/sgcl-test-home");
    EXPECT_EQ(io::documents_dir().value(), "/Users/sgcl-test-home/Documents");
    EXPECT_EQ(io::pictures_dir().value(), "/Users/sgcl-test-home/Pictures");
    EXPECT_EQ(io::data_dir().value(), "/Users/sgcl-test-home/Library/Application Support");
}

TEST(IoKnownDirs_Tests, AHomeJoinedAsJoinJoinsIt) {
    // the joined path cleaned as path::join cleans it, whatever $HOME holds
    for (const char* h : {"/Users/x/", "/Users//x", "/", "/Users/x/../y", "/Users/./x", ".", "relative/home", "../up"}) {
        Home home(h);
        const string want = io::path::join(string(h), "Library/Application Support");
        EXPECT_EQ(io::data_dir().value(), want) << h;
        EXPECT_EQ(io::documents_dir().value(), io::path::join(string(h), "Documents")) << h;
    }
    // asked many times: the same answer (the system's names asked once)
    for (int i = 0; i < 3; ++i) {
        EXPECT_EQ(io::downloads_dir().value(), home() + "/Downloads");
    }
}
#else
TEST(IoKnownDirs_Tests, TheXdgVariables) {
    Home h("/home/sgcl");
    ::setenv("XDG_DATA_HOME", "/data", 1);
    ::setenv("XDG_STATE_HOME", "relative/ignored", 1);
    ::unsetenv("XDG_RUNTIME_DIR");
    EXPECT_EQ(io::data_dir().value(), "/data");
    EXPECT_EQ(io::state_dir().value(), "/home/sgcl/.local/state");
    EXPECT_FALSE(io::runtime_dir());
    ::setenv("XDG_RUNTIME_DIR", "/run/user/1000", 1);
    EXPECT_EQ(io::runtime_dir().value(), "/run/user/1000");
    ::unsetenv("XDG_DATA_HOME");
    ::unsetenv("XDG_STATE_HOME");
    EXPECT_EQ(io::data_dir().value(), "/home/sgcl/.local/share");
    EXPECT_EQ(io::documents_dir().value(), "/home/sgcl/Documents");
}

// Audit io-rest 12: XDG_CACHE_HOME and XDG_CONFIG_HOME that are no absolute
// paths ignored, as the specification says and data_dir does (they were
// taken as they were, and config_dir and data_dir disagreed)
TEST(IoKnownDirs_Tests, TheCacheAndConfigVariables) {
    Home h("/home/sgcl");
    ::setenv("XDG_CACHE_HOME", "rel", 1);
    ::setenv("XDG_CONFIG_HOME", "rel/config", 1);
    EXPECT_EQ(io::cache_dir().value(), "/home/sgcl/.cache");
    EXPECT_EQ(io::config_dir().value(), "/home/sgcl/.config");
    ::setenv("XDG_CACHE_HOME", "/var/cache/me", 1);
    ::setenv("XDG_CONFIG_HOME", "/etc/me", 1);
    EXPECT_EQ(io::cache_dir().value(), "/var/cache/me");
    EXPECT_EQ(io::config_dir().value(), "/etc/me");
    ::unsetenv("XDG_CACHE_HOME");
    ::unsetenv("XDG_CONFIG_HOME");
    EXPECT_EQ(io::cache_dir().value(), "/home/sgcl/.cache");
}
#endif

// Audit io-rest 12: without HOME the home is the password database's, read
// by the reentrant lookup of the process's own user (getpwuid's static
// buffer was shared with every other thread's lookup), the same from many
// threads at once
TEST(IoKnownDirs_Tests, TheHomeWithoutHOME) {
    const char* h = std::getenv("HOME");
    const std::string old = h ? h : "";
    ::unsetenv("HOME");
    auto own = io::current_user();
    auto home = io::home_dir();
    std::vector<std::string> seen(8);
    std::vector<std::thread> threads;
    for (int t = 0; t < 8; ++t) {
        threads.emplace_back([t, &seen] {
            for (int i = 0; i < 200; ++i) {
                auto mine = io::home_dir();
                seen[size_t(t)] = mine ? std::string(mine->as_string_view()) : std::string("<error>");
                (void)::getpwnam("root");   // another lookup through the static buffer
            }
        });
    }
    for (auto& t : threads) {
        t.join();
    }
    if (h) {
        ::setenv("HOME", old.c_str(), 1);
    }
    ASSERT_TRUE(own);
    ASSERT_TRUE(home);
    EXPECT_EQ(*home, own->home);
    for (auto& s : seen) {
        EXPECT_EQ(s, std::string(home->as_string_view()));
    }
}

TEST(IoKnownDirs_Tests, TheBaseDirectoryVariables) {
    Home h("/home/someone");
    ::setenv("SGCL_TEST_XDG", "/absolute/dir", 1);
    EXPECT_EQ(io::detail::xdg_home("SGCL_TEST_XDG", ".local/share", "t").value(), "/absolute/dir");
    ::setenv("SGCL_TEST_XDG", "relative/dir", 1);   // the specification: a relative path is ignored
    EXPECT_EQ(io::detail::xdg_home("SGCL_TEST_XDG", ".local/share", "t").value(), "/home/someone/.local/share");
    ::setenv("SGCL_TEST_XDG", "", 1);
    EXPECT_EQ(io::detail::xdg_home("SGCL_TEST_XDG", ".local/state", "t").value(), "/home/someone/.local/state");
    ::unsetenv("SGCL_TEST_XDG");
    EXPECT_EQ(io::detail::xdg_home("SGCL_TEST_XDG", ".cache", "t").value(), "/home/someone/.cache");
}

TEST(IoKnownDirs_Tests, TheFileOfXdgUserDirs) {
    // as xdg-user-dirs-update writes it
    const char* text =
        "# This file is written by xdg-user-dirs-update\n"
        "# If you want to change or add directories, just edit the line you're\n"
        "XDG_DESKTOP_DIR=\"$HOME/Desktop\"\n"
        "XDG_DOWNLOAD_DIR=\"$HOME/Pobrane\"\n"
        "XDG_DOCUMENTS_DIR=\"/srv/docs\"\n"
        "XDG_PICTURES_DIR=\"$HOME/My \\\"Pictures\\\"\"\n"
        "XDG_MUSIC_DIR=\"$HOME/\"\n"
        "  XDG_VIDEOS_DIR = \"$HOME/Videos\"\n"
        "XDG_TEMPLATES_DIR=$HOME/Templates\n"
        "XDG_PUBLICSHARE_DIR=\"relative\"\n"
        "XDG_BROKEN_DIR=\"$HOME/open\n"
        "XDG_DESKTOP_DIR=\"$HOME/Biurko\"\n";
    auto get = [&](const char* key) { return io::detail::xdg_user_dir(text, key, "/home/u"); };
    EXPECT_EQ(get("XDG_DESKTOP_DIR").value(), "/home/u/Biurko");   // the last line of a key
    EXPECT_EQ(get("XDG_DOWNLOAD_DIR").value(), "/home/u/Pobrane");
    EXPECT_EQ(get("XDG_DOCUMENTS_DIR").value(), "/srv/docs");
    EXPECT_EQ(get("XDG_PICTURES_DIR").value(), "/home/u/My \"Pictures\"");
    EXPECT_EQ(get("XDG_MUSIC_DIR").value(), "/home/u");   // disabled: the home
    EXPECT_EQ(get("XDG_VIDEOS_DIR").value(), "/home/u/Videos");
    EXPECT_FALSE(get("XDG_TEMPLATES_DIR"));   // no quotes
    EXPECT_FALSE(get("XDG_PUBLICSHARE_DIR"));   // neither $HOME nor absolute
    EXPECT_FALSE(get("XDG_BROKEN_DIR"));
    EXPECT_FALSE(get("XDG_MISSING_DIR"));
    EXPECT_FALSE(io::detail::xdg_user_dir("", "XDG_DESKTOP_DIR", "/h"));
    EXPECT_FALSE(io::detail::xdg_user_dir("XDG_DESKTOP_DIRX=\"$HOME/x\"", "XDG_DESKTOP_DIR", "/h"));
    EXPECT_EQ(io::detail::xdg_user_dir("XDG_DESKTOP_DIR=\"$HOME\"", "XDG_DESKTOP_DIR", "/h").value(), "/h");
    EXPECT_FALSE(io::detail::xdg_user_dir("XDG_DESKTOP_DIR=\"$HOMEX/a\"", "XDG_DESKTOP_DIR", "/h"));
    EXPECT_EQ(io::detail::xdg_user_dir("XDG_DESKTOP_DIR=\"$HOME/a\"\r\n", "XDG_DESKTOP_DIR", "/h/").value(), "/h/a");
}

TEST(IoKnownDirs_Tests, WithoutAHome) {
    Home h("");
    ::unsetenv("HOME");
    // the password database's home then, as home_dir finds it
    auto d = io::documents_dir();
    ASSERT_TRUE(d) << d.error().message();
    EXPECT_FALSE(d->empty());
}

// The file of xdg-user-dirs on a path whose reads wait on the reactor (a
// link to WaitingPath: a socket's /dev/fd/N on macOS, a FIFO on Linux),
// where the reactor's thread cannot be made: read_file's std::system_error
// is a file not read, the directory the fallback under the home, as for a
// file that cannot be opened, and the file is closed (no descriptor more,
// no collection between). The function is noexcept, and the throw ended
// the program (DESIGN 1151)
TEST(IoKnownDirs_Tests, AFileOfXdgUserDirsWhoseReadWaitsWhereTheReactorCannotStart) {
    sgcl_test::TempDir dir("xdg-wait");
    sgcl_test::WaitingPath waits(dir.path());
    ASSERT_TRUE(waits.ok());
    std::filesystem::create_symlink(waits.path(), dir.path() / "user-dirs.dirs");
    Home h("/home/sgcl");
    const char* c = std::getenv("XDG_CONFIG_HOME");
    const bool had = c != nullptr;
    const std::string old = c ? c : "";
    ::setenv("XDG_CONFIG_HOME", dir.path().string().c_str(), 1);
    {
        sgcl_test::RefusedReactorStart no_reactor;
        const int before = sgcl_test::descriptors_open();
        auto d = io::detail::xdg_user_directory("XDG_DOCUMENTS_DIR", "Documents", "documents_dir");
        ASSERT_TRUE(d) << d.error().message();
        EXPECT_EQ(*d, "/home/sgcl/Documents");
        EXPECT_GE(sgcl_test::refused_starts.load(), 1) << "the read waited on no reactor: the case was not reached";
        EXPECT_EQ(sgcl_test::descriptors_open(), before) << "the refused read left its file open";
    }
    if (had) {
        ::setenv("XDG_CONFIG_HOME", old.c_str(), 1);
    } else {
        ::unsetenv("XDG_CONFIG_HOME");
    }
    sgcl::async::scheduler::stop();
}

#endif
