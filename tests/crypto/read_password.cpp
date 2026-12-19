//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// crypto::read_password: a password typed on the process's own terminal,
// read with the echo off into secret bytes. The terminal is this program's
// /dev/tty, so the reading side runs in this program started again as a
// child on a pseudo-terminal (io::pty), which it then has for its controlling
// terminal; a child in a session without one gets ENXIO. The child reads
// under the quarantine (freed_watch.h): what it prints after the password
// says how many blocks of operator new were freed meanwhile with the password
// in some form, and how many went unsearched (the secret surface's row of
// read_password, tests/crypto/secret_surface.cpp, package 1271).
#include <tests/types.h>
#include <tests/crypto/freed_watch.h>
#include <tests/common/eventually.h>
#include <sgcl/io.h>

#include <chrono>
#include <cstdlib>
#include <string>
#include <thread>

#include <termios.h>

namespace {
    namespace io = sgcl::io;
    namespace crypto = sgcl::crypto;
    using namespace std::chrono_literals;
    using sgcl::string;

    const char* const Filter = "--gtest_filter=CryptoReadPassword_Tests.FromTheTerminal";   // one test: one password read

    // The child's side: the password read and printed back as hex with its
    // length, so that a byte the terminal mangled shows
    bool child() {
        if (!std::getenv("SGCL_CRYPTO_PASSWORD_CHILD")) {
            return false;
        }
        crypto_test::begin_quarantine();
        auto pw = crypto::read_password("Password: ");
        const crypto_test::quarantine_secret typed{pw ? pw->as_span().data() : nullptr, pw ? pw->size() : 0};
        const crypto_test::quarantine_result q = crypto_test::end_quarantine(&typed, typed.size ? 1 : 0);
        std::string out;
        if (pw) {
            out = "got:" + std::to_string(pw->size()) + ":";
            out.append(pw->as_string_view());   // a secret_text: read where it is used
            out += " quarantine:" + std::to_string(q.with_secret) + ":" + std::to_string(q.missed);
        } else {
            out = "error:" + std::string(pw.error().message().as_string_view());
        }
        out += "\n";
        (void)io::stdout.write(string(out));
        return true;
    }

    io::command self() {
        io::command c(io::executable().value(), Filter);
        auto env = io::environ();
        env.push_back({"SGCL_CRYPTO_PASSWORD_CHILD", "1"});
        c.env = env;
        return c;
    }

    // The child on a terminal: the prompt awaited, `typed` written, the
    // screen to the end
    std::string typed_into(const char* typed) {
        io::pty p = io::open_pty().value();
        io::command c = self();
        EXPECT_TRUE(p.start(c));
        std::string seen;
        auto deadline = std::chrono::steady_clock::now() + 20s;
        while (seen.find("Password: ") == std::string::npos && std::chrono::steady_clock::now() < deadline) {
            sgcl::byte b[256];
            auto n = p.read(sgcl::span<sgcl::byte>(b, sizeof b));
            if (!n || *n == 0) {
                break;
            }
            seen.append(reinterpret_cast<const char*>(b), *n);
        }
        // the echo off after the prompt: read from the terminal's modes
        // (the master's are the pair's), not slept for (100 ms before, after
        // which a child not yet past the prompt echoed what was typed)
        EXPECT_TRUE(test_wait::eventually([&] {
            struct termios modes = {};
            return ::tcgetattr(p.fd(), &modes) == 0 && !(modes.c_lflag & ECHO);
        }));
        EXPECT_TRUE(p.write(typed));
        seen += std::string(io::read_all_text(p).value().as_string_view());
        (void)c.wait();
        return seen;
    }
}

TEST(CryptoReadPassword_Tests, FromTheTerminal) {
    if (child()) {
        return;
    }
    std::string screen = typed_into("hunter2\n");
    EXPECT_NE(screen.find("Password: \r\ngot:7:hunter2"), std::string::npos) << screen;   // the new line after the hidden input
    EXPECT_EQ(screen.find("hunter2"), screen.find("got:7:hunter2") + 6) << screen;       // never echoed
    EXPECT_NE(screen.find("got:7:hunter2 quarantine:0:0"), std::string::npos) << screen;  // no block let go with it
}

TEST(CryptoReadPassword_Tests, EditingAndTheEnd) {
    if (child()) {
        return;
    }
    // a backspace and a DEL take the last byte back; "\r" ends the line too
    EXPECT_NE(typed_into("abx\bq\x7f" "c\r").find("got:3:abc"), std::string::npos);
    // a password longer than the bytes the secret holds in itself (64)
    std::string long_one(150, 'k');
    EXPECT_NE(typed_into((long_one + "\n").c_str()).find("got:150:" + long_one + " quarantine:0:0"), std::string::npos);
    // an empty line is an empty password; ^D before anything, the input's end
    EXPECT_NE(typed_into("\n").find("got:0:"), std::string::npos);
    EXPECT_NE(typed_into("\x04").find("error:read_password /dev/tty: unexpected end of stream"), std::string::npos);
}

// A session of its own and no controlling terminal: a pty's start with
// none of the three streams the terminal; the child's read is ENXIO. The
// child is this program started again: on a loaded machine (fuzzers, an
// ASan build's start) its start can fail for reasons of its own (integration
// run 5: the wait false in 34 ms, the child's output not kept), so a child
// that printed nothing of read_password's is started again, three times at
// most, its exit and its standard error kept for the message; a wrong
// answer of read_password fails at once
TEST(CryptoReadPassword_Tests, WithoutATerminal) {
    if (child()) {
        return;
    }
    std::string why;
    for (int attempt = 0; attempt < 3; ++attempt) {
        io::pty p = io::open_pty().value();
        io::command c = self();
        io::buffer in;
        io::buffer out;
        io::buffer err;
        c.in = in;
        c.out = out;
        c.err = err;
        ASSERT_TRUE(p.start(c));
        auto waited = c.wait();
        const std::string ended = c.state ? std::string(c.state->to_string().as_string_view()) : std::string("not waited: ") + std::string(waited ? "" : waited.error().message().as_string_view());
        const std::string printed(out.text().as_string_view());
        if (printed.find("error:read_password ") == std::string::npos && printed.find("got:") == std::string::npos) {
            why += "try " + std::to_string(attempt + 1) + ": " + ended + ", stdout [" + printed +
                   "], stderr [" + std::string(err.text().as_string_view()).substr(0, 2000) + "]\n";
            continue;   // the child never came to read_password: started again
        }
        EXPECT_TRUE(waited) << ended << " " << std::string(err.text().as_string_view());
        EXPECT_NE(printed.find("error:read_password /dev/tty: Device not configured"), std::string::npos) << printed;
        return;
    }
    ADD_FAILURE() << "the child never reached read_password:\n" << why;
}
