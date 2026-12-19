//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// io::launch, io::reveal and io::move_to_trash. launch and reveal run the
// desktop's command (open, xdg-open), which a test does not let open a
// window: a stub of the same name earlier in PATH records what it was
// given. move_to_trash moves a file of the test's into the user's real
// trash and takes it out again. The Objective-C runtime's symbols of
// src/io/detail/apple_foundation.h are held by dlsym (TheRuntimesSymbols),
// checked against the macOS 26.5 SDK (Xcode's MacOSX.sdk).
#if !defined(_WIN32)

#include <tests/types.h>
#include <tests/common/temp_dir.h>
#include <src/io/detail/apple_foundation.h>   // objc:: read (the library's, DESIGN 571)

#include <cstdlib>
#include <dlfcn.h>
#include <fcntl.h>
#include <unistd.h>
#include <string>

namespace {
    namespace io = sgcl::io;
    using sgcl::string;

    struct IoDesktop_Tests : testing::Test {
        std::string _dir;
        std::string _path;

        void SetUp() override {
            _dir = io::make_temp_dir(sgcl_test::temp_root_str(), "sgcl-desktop-*").value().str();
            _path = std::getenv("PATH") ? std::getenv("PATH") : "";
            // the stubs: their arguments, one per line, into calls.txt
            for (const char* name : {"open", "xdg-open"}) {
                std::string script = "#!/bin/sh\nfor a in \"$@\"; do printf '%s\\n' \"$a\" >> '" + _dir + "/calls.txt'; done\n"
                                     "[ -n \"$SGCL_STUB_FAIL\" ] && exit 3\nexit 0\n";
                ASSERT_TRUE(io::write_file(at(name), string(script), io::permissions(0755)));
            }
            ::setenv("PATH", (_dir + ":" + _path).c_str(), 1);
        }

        void TearDown() override {
            ::setenv("PATH", _path.c_str(), 1);
            ::unsetenv("SGCL_STUB_FAIL");
            io::remove_all(string(_dir));
        }

        string at(const std::string& name) const {
            return io::path::join(string(_dir), string(name));
        }

        std::string calls() const {
            auto t = io::read_text(at("calls.txt"));
            return t ? std::string(t->as_string_view()) : std::string();
        }
    };
}

TEST_F(IoDesktop_Tests, LaunchAFile) {
    ASSERT_TRUE(io::write_file(at("report.html"), "<p>x</p>"));
    ASSERT_TRUE(io::launch(at("report.html")));
    EXPECT_EQ(calls(), std::string(at("report.html").as_string_view()) + "\n");
}

TEST_F(IoDesktop_Tests, LaunchAUrl) {
    for (const char* url : {"https://example.com/a?b=c", "mailto:someone@example.com", "file:///tmp", "x-app+v1.2:open"}) {
        EXPECT_TRUE(io::launch(url)) << url;
    }
    EXPECT_EQ(calls(), "https://example.com/a?b=c\nmailto:someone@example.com\nfile:///tmp\nx-app+v1.2:open\n");
}

TEST_F(IoDesktop_Tests, LaunchNothing) {
    for (const char* bad : {"no-such-file.txt", "", "1http://x", "C:\\x", "a b:c", ":x"}) {
        auto r = io::launch(bad);
        ASSERT_FALSE(r) << bad;
        EXPECT_TRUE(r.error().is_not_found()) << bad;
        EXPECT_EQ(r.error().op(), "launch");
    }
    EXPECT_EQ(calls(), "");
}

TEST_F(IoDesktop_Tests, TheDesktopRefuses) {
    ::setenv("SGCL_STUB_FAIL", "1", 1);
    auto r = io::launch("https://example.com");
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), io::errc::exit_status);
    EXPECT_EQ(r.error().op(), "launch");
    EXPECT_EQ(r.error().path(), "https://example.com");
}

TEST_F(IoDesktop_Tests, Reveal) {
    ASSERT_TRUE(io::write_file(at("shown.txt"), "x"));
    ASSERT_TRUE(io::reveal(at("shown.txt")));
#if defined(__APPLE__)
    EXPECT_EQ(calls(), "-R\n" + std::string(at("shown.txt").as_string_view()) + "\n");
#else
    EXPECT_EQ(calls(), std::string(string(_dir).as_string_view()) + "\n");
#endif
    auto missing = io::reveal(at("missing"));
    ASSERT_FALSE(missing);
    EXPECT_TRUE(missing.error().is_not_found());
    EXPECT_EQ(missing.error().op(), "reveal");
}

#if defined(__APPLE__)
TEST_F(IoDesktop_Tests, TheRuntimesSymbols) {
    namespace objc = io::detail::objc;
    EXPECT_EQ(reinterpret_cast<void*>(&objc::objc_class), ::dlsym(RTLD_DEFAULT, "objc_getClass"));
    EXPECT_EQ(reinterpret_cast<void*>(&objc::objc_selector), ::dlsym(RTLD_DEFAULT, "sel_registerName"));
    EXPECT_EQ(reinterpret_cast<void*>(&objc::objc_send), ::dlsym(RTLD_DEFAULT, "objc_msgSend"));
    EXPECT_EQ(reinterpret_cast<void*>(&objc::objc_pool_push), ::dlsym(RTLD_DEFAULT, "objc_autoreleasePoolPush"));
    EXPECT_EQ(reinterpret_cast<void*>(&objc::objc_pool_pop), ::dlsym(RTLD_DEFAULT, "objc_autoreleasePoolPop"));
    EXPECT_NE(objc::objc_class("NSFileManager"), nullptr);   // Foundation linked
    objc::Pool pool;
    const char* back = objc::chars_of(objc::string_of("zażółć", std::strlen("zażółć")));
    ASSERT_NE(back, nullptr);
    EXPECT_STREQ(back, "zażółć");
    EXPECT_EQ(objc::string_of("\xff\xfe", 2), nullptr);   // no UTF-8
}
#endif

TEST_F(IoDesktop_Tests, MoveToTrash) {
    const std::string name = "sgcl-trash-test-" + std::to_string(::getpid()) + ".txt";
    ASSERT_TRUE(io::write_file(at(name), "to the trash"));
    auto in_trash = io::move_to_trash(at(name));
    if (!in_trash && in_trash.error().code() == std::errc::not_supported) {
        GTEST_SKIP() << "no trash on the volume of " << _dir << ": " << in_trash.error().message().as_string_view();
    }
    ASSERT_TRUE(in_trash) << in_trash.error().message();
    EXPECT_FALSE(io::exists(at(name)));
    EXPECT_TRUE(io::exists(*in_trash)) << in_trash->as_string_view();
    EXPECT_EQ(io::read_text(*in_trash).value(), "to the trash");
    EXPECT_NE(in_trash->as_string_view().find("sgcl-trash-test-"), std::string_view::npos);
    // a directory too
    ASSERT_TRUE(io::mkdir_all(at("tree/inner")));
    auto dir_in_trash = io::move_to_trash(at("tree"));
    ASSERT_TRUE(dir_in_trash) << dir_in_trash.error().message();
    EXPECT_TRUE(io::is_directory(io::path::join(*dir_in_trash, "inner")));
    // the test's own files out of the trash again
    EXPECT_TRUE(io::remove(*in_trash));
    EXPECT_TRUE(io::remove_all(*dir_in_trash));
}

TEST_F(IoDesktop_Tests, MoveToTrashOfNothing) {
    auto r = io::move_to_trash(at("missing"));
    ASSERT_FALSE(r);
    EXPECT_TRUE(r.error().is_not_found());
    EXPECT_EQ(r.error().op(), "move_to_trash");
}

// The audit's case (io-slog 20): a relative path that starts with '-' was
// given to open or xdg-open as it was, an option of theirs ("-R" reveals
// instead of opening, "-a" names an application). Fails before: the stub
// gets "-R"
TEST_F(IoDesktop_Tests, APathThatStartsWithADash) {
    ASSERT_TRUE(io::write_file(at("-R"), "x"));
    ASSERT_TRUE(io::mkdir(at("--dir")));
    bool launched = false;
    bool revealed = false;
    std::string launch_calls;
    std::string reveal_calls;
    {
        // the test's working directory given back on every path out
        struct Back {
            int fd = ::open(".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
            ~Back() {
                (void)::fchdir(fd);
                ::close(fd);
            }
        } back;
        ASSERT_GE(back.fd, 0);
        ASSERT_EQ(::chdir(_dir.c_str()), 0);
        launched = bool(io::launch("-R"));
        launch_calls = calls();
        (void)io::remove(at("calls.txt"));
        revealed = bool(io::reveal("--dir"));
        reveal_calls = calls();
    }
    EXPECT_TRUE(launched);
    EXPECT_EQ(launch_calls, "./-R\n");
    EXPECT_TRUE(revealed);
#if defined(__APPLE__)
    EXPECT_EQ(reveal_calls, "-R\n./--dir\n");
#else
    EXPECT_EQ(reveal_calls, "./--dir\n");
#endif
    // the rule alone: only a leading '-', an absolute path or a URL as given
    using io::detail::not_an_option;
    EXPECT_EQ(not_an_option("-a"), "./-a");
    EXPECT_EQ(not_an_option("--x"), "./--x");
    EXPECT_EQ(not_an_option("a-b"), "a-b");
    EXPECT_EQ(not_an_option("/abs/-x"), "/abs/-x");
    EXPECT_EQ(not_an_option(""), "");
}

TEST(IoDesktopSchemes_Tests, AScheme) {
    using io::detail::has_scheme;
    EXPECT_TRUE(has_scheme("https://x"));
    EXPECT_TRUE(has_scheme("ab:"));
    EXPECT_TRUE(has_scheme("a+b-c.d:x"));
    EXPECT_FALSE(has_scheme("c:\\windows"));
    EXPECT_FALSE(has_scheme("1ab:x"));
    EXPECT_FALSE(has_scheme("a_b:x"));
    EXPECT_FALSE(has_scheme("noscheme"));
    EXPECT_FALSE(has_scheme(""));
    EXPECT_FALSE(has_scheme(":"));
}

#endif
