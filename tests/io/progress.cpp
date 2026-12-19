//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// io::progress: the line it draws (the bar, the percent, the counts, the
// speed, the time left) from given numbers, its drawing on a terminal (a
// pty's terminal end) and its silence elsewhere, and counts from threads.
#if !defined(_WIN32)

#include <tests/types.h>
#include <src/io/detail/columns.h>   // the column widths read (the library's, DESIGN 571)

#include <string>
#include <thread>
#include <vector>

namespace {
    namespace io = sgcl::io;
    using sgcl::string;
    using io::detail::progress_line;
    using namespace std::chrono_literals;
}

TEST(IoProgress_Tests, TheLine) {
    EXPECT_EQ(progress_line("get", 50 << 20, 100 << 20, 10, true, 80),
              "get [===============>              ]   50%  50.0 MiB/100.0 MiB  5.0 MiB/s  0:10");
    EXPECT_EQ(progress_line("", 0, 1000, 0, false, 40), "[>                      ]    0%  0/1000");
    EXPECT_EQ(progress_line("", 1000, 1000, 2, false, 60), "[=================================]  100%  1000/1000  500/s");
    // more than the total: the bar full, the count as it is
    EXPECT_EQ(progress_line("", 1500, 1000, 1, false, 60), "[================================]  100%  1500/1000  1500/s");
    // a total not known: the count and the speed alone
    EXPECT_EQ(progress_line("x", 3 << 10, 0, 1, true, 80), "x 3.0 KiB  3.0 KiB/s");
    EXPECT_EQ(progress_line("x", 999, 0, 0, true, 80), "x 999 B");
    // too narrow for a bar: none, the line cut to the columns
    EXPECT_EQ(progress_line("name", 1, 2, 1, false, 30), "name  50%  1/2  1/s  0:01");
    EXPECT_EQ(progress_line("a long label", 1, 2, 1, false, 12).size(), 11u);
    // an hour and more left (cut here to the columns)
    EXPECT_EQ(progress_line("", 1, 10000, 1, false, 80), "[>                                               ]    0%  1/10000  1/s  2:46:39");
    EXPECT_EQ(progress_line("", 1, 10000, 1, false, 20), "  0%  1/10000  1/s ");
}

// Audit io-rest 10: a label from elsewhere (a server's file name) reached
// the terminal raw at every draw: its controls now \xHH; the widths in
// columns, the line cut at the end of a code point
TEST(IoProgress_Tests, TheLabelEscapedAndMeasured) {
    std::string osc = progress_line("a\x1b]0;x\x07", 1, 2, 1, false, 80);
    EXPECT_EQ(osc.find('\x1b'), std::string::npos) << osc;
    EXPECT_EQ(osc.find('\x07'), std::string::npos) << osc;
    EXPECT_EQ(osc.substr(0, 15), "a\\x1B]0;x\\x07 [");
    std::string c1 = progress_line("x\xc2\x9b" "2J\xe2\x80\xae", 1, 0, 0, false, 80);
    EXPECT_EQ(c1, "x\\xC2\\x9B2J\\xE2\\x80\\xAE 1");
    // thirty euro signs (3 bytes, 1 column each): at twenty columns the line
    // is cut inside the label, on a whole code point (it was cut at the
    // 19th byte, inside the 7th sign); at forty it takes 39 columns
    std::string euro;
    for (int i = 0; i < 30; ++i) {
        euro += "€";
    }
    std::string short_cut = progress_line(euro, 1, 2, 1, false, 20);
    EXPECT_TRUE(sgcl::utf8::valid(short_cut)) << short_cut;
    EXPECT_EQ(short_cut, euro.substr(0, 19 * 3));
    std::string cut = progress_line(euro, 1, 2, 1, false, 40);
    EXPECT_TRUE(sgcl::utf8::valid(cut)) << cut;
    EXPECT_EQ(io::detail::text_columns(cut), 39);
    EXPECT_EQ(cut.substr(0, 90), euro);   // the label whole: 30 columns, then the tail cut
    // a wide label measured by its columns: two each, the bar fitted to what is left
    std::string wide = progress_line("日本語", 1, 2, 1, false, 60);
    EXPECT_LE(io::detail::text_columns(wide), 59);
    EXPECT_NE(wide.find('['), std::string::npos) << wide;
    std::string narrow = progress_line("日本語日本語日本語日本語", 1, 2, 1, false, 20);
    EXPECT_TRUE(sgcl::utf8::valid(narrow)) << narrow;
    EXPECT_EQ(io::detail::text_columns(narrow), 18);   // nine wide characters: 18 columns, the tenth would pass 19
}

TEST(IoProgress_Tests, Units) {
    using io::detail::progress_count;
    EXPECT_EQ(progress_count(0, true), "0 B");
    EXPECT_EQ(progress_count(1023, true), "1023 B");
    EXPECT_EQ(progress_count(1024, true), "1.0 KiB");
    EXPECT_EQ(progress_count(1536, true), "1.5 KiB");
    EXPECT_EQ(progress_count(double(5ull << 30), true), "5.0 GiB");
    EXPECT_EQ(progress_count(double(1ull << 62), true), "4096.0 PiB");
    EXPECT_EQ(progress_count(12345, false), "12345");
    EXPECT_EQ(io::detail::progress_time(59.4), "0:59");
    EXPECT_EQ(io::detail::progress_time(3600), "1:00:00");
    EXPECT_EQ(io::detail::progress_time(-5), "0:00");
}

TEST(IoProgress_Tests, CountsAndLines) {
    io::progress p(200, {.label = "copy", .bytes = false, .fd = -1, .columns = 60});
    EXPECT_EQ(p.total(), 200u);
    p.add(50);
    p.add(50);
    EXPECT_EQ(p.done(), 100u);
    EXPECT_NE(p.line().as_string_view().find(" 50%  100/200"), std::string_view::npos) << p.line().str();
    p.set(10);
    EXPECT_EQ(p.done(), 10u);
    p.set_total(0);
    EXPECT_EQ(p.line().as_string_view().find('%'), std::string_view::npos);
    EXPECT_LE(p.line(20).size(), 19u);
    p.finish();
    p.finish();   // once
}

TEST(IoProgress_Tests, FromThreads) {
    io::progress p(8000, {.fd = -1});
    sgcl::box<io::progress> shared(p);
    std::vector<std::thread> threads;
    for (int t = 0; t < 8; ++t) {
        threads.emplace_back([&shared] {
            for (int i = 0; i < 1000; ++i) {
                shared->add(1);
            }
        });
    }
    for (auto& t : threads) {
        t.join();
    }
    EXPECT_EQ(p.done(), 8000u);
}

TEST(IoProgress_Tests, DrawnOnATerminalOnly) {
    // a pipe is no terminal: nothing written to it
    auto pipe = io::pipe().value();
    {
        io::progress p(10, {.fd = pipe.write.fd(), .interval = 0ms});
        p.add(5);
        p.finish();
    }
    ASSERT_TRUE(pipe.write.close());
    EXPECT_EQ(io::read_all_text(pipe.read).value(), "");
    // a terminal: a line drawn again at each step, the last one and a new line at finish
    io::pty t = io::open_pty().value();
    io::file end = t.terminal();
    {
        io::progress p(4, {.label = "x", .bytes = false, .fd = end.fd(), .interval = 0ms, .columns = 40});
        for (int i = 0; i < 4; ++i) {
            p.add(1);
            std::this_thread::sleep_for(1ms);
        }
        p.finish();
    }
    std::string screen;
    while (screen.find("100%") == std::string::npos || screen.find('\n') == std::string::npos) {
        sgcl::byte b[512];
        auto n = t.read(sgcl::span<sgcl::byte>(b, sizeof b));
        ASSERT_TRUE(n && *n > 0);
        screen.append(reinterpret_cast<const char*>(b), *n);
    }
    EXPECT_NE(screen.find("\rx [=====>"), std::string::npos) << screen;
    EXPECT_NE(screen.find("\x1b[K"), std::string::npos);
    EXPECT_NE(screen.find(" 25%"), std::string::npos) << screen;
}

TEST(IoProgress_Tests, TheInterval) {
    io::pty t = io::open_pty().value();
    io::file end = t.terminal();
    io::progress p(1000, {.bytes = false, .fd = end.fd(), .interval = std::chrono::hours(1), .columns = 40});
    for (int i = 0; i < 1000; ++i) {
        p.add(1);   // one draw in the hour: the first
    }
    p.finish();
    std::string screen;
    while (screen.find('\n') == std::string::npos) {
        sgcl::byte b[512];
        auto n = t.read(sgcl::span<sgcl::byte>(b, sizeof b));
        ASSERT_TRUE(n && *n > 0);
        screen.append(reinterpret_cast<const char*>(b), *n);
    }
    size_t draws = 0;
    for (char c : screen) {
        draws += c == '\r';
    }
    EXPECT_LE(draws, 4u) << screen;   // the first draw and the last (a terminal's \n may add \r)
}

#endif
