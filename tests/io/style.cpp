//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// io's terminal styles: the SGR sequences of ECMA-48 a style writes, the
// colours brought down to what a terminal shows (xterm's palette: its cube,
// its grays, its basic sixteen), and what the environment says a stream
// shows (NO_COLOR, FORCE_COLOR, CLICOLOR_FORCE, TERM, COLORTERM).
#if !defined(_WIN32)

#include <tests/types.h>

#include <cstdlib>
#include <string>

namespace {
    namespace io = sgcl::io;
    using sgcl::string;
    using io::color;
    using io::color_support;

    std::string styled(const char* text, const io::style& s, color_support c = color_support::true_color) {
        return std::string(io::styled(string(text), s, c).as_string_view());
    }

    // the environment of the colours set for the scope, put back after
    struct Env {
        std::vector<std::pair<std::string, std::optional<std::string>>> saved;

        void set(const char* name, const char* value) {
            const char* old = std::getenv(name);
            saved.push_back({name, old ? std::optional<std::string>(old) : std::nullopt});
            if (value) {
                ::setenv(name, value, 1);
            } else {
                ::unsetenv(name);
            }
        }

        ~Env() {
            for (auto it = saved.rbegin(); it != saved.rend(); ++it) {
                if (it->second) {
                    ::setenv(it->first.c_str(), it->second->c_str(), 1);
                } else {
                    ::unsetenv(it->first.c_str());
                }
            }
        }
    };
}

TEST(IoStyle_Tests, TheAttributes) {
    EXPECT_EQ(styled("x", {.bold = true}), "\x1b[1mx\x1b[0m");
    EXPECT_EQ(styled("x", {.dim = true}), "\x1b[2mx\x1b[0m");
    EXPECT_EQ(styled("x", {.italic = true}), "\x1b[3mx\x1b[0m");
    EXPECT_EQ(styled("x", {.underline = true}), "\x1b[4mx\x1b[0m");
    EXPECT_EQ(styled("x", {.blink = true}), "\x1b[5mx\x1b[0m");
    EXPECT_EQ(styled("x", {.reverse = true}), "\x1b[7mx\x1b[0m");
    EXPECT_EQ(styled("x", {.strikethrough = true}), "\x1b[9mx\x1b[0m");
    EXPECT_EQ(styled("x", {.bold = true, .italic = true, .underline = true}), "\x1b[1;3;4mx\x1b[0m");
}

TEST(IoStyle_Tests, TheBasicColours) {
    EXPECT_EQ(styled("r", {.foreground = color::red}), "\x1b[31mr\x1b[0m");
    EXPECT_EQ(styled("r", {.foreground = color::black}), "\x1b[30mr\x1b[0m");
    EXPECT_EQ(styled("r", {.foreground = color::white}), "\x1b[37mr\x1b[0m");
    EXPECT_EQ(styled("r", {.foreground = color::bright_black}), "\x1b[90mr\x1b[0m");
    EXPECT_EQ(styled("r", {.foreground = color::bright_white}), "\x1b[97mr\x1b[0m");
    EXPECT_EQ(styled("r", {.background = color::blue}), "\x1b[44mr\x1b[0m");
    EXPECT_EQ(styled("r", {.background = color::bright_cyan}), "\x1b[106mr\x1b[0m");
    EXPECT_EQ(styled("r", {.foreground = color::yellow, .background = color::magenta, .bold = true}), "\x1b[1;33;45mr\x1b[0m");
    EXPECT_EQ(std::string(io::styled("g", color::green, color_support::basic).as_string_view()), "\x1b[32mg\x1b[0m");
}

TEST(IoStyle_Tests, ThePaletteAndRgb) {
    EXPECT_EQ(styled("p", {.foreground = color::index(208)}), "\x1b[38;5;208mp\x1b[0m");
    EXPECT_EQ(styled("p", {.background = color::index(16)}), "\x1b[48;5;16mp\x1b[0m");
    EXPECT_EQ(styled("t", {.foreground = color::rgb(1, 2, 3)}), "\x1b[38;2;1;2;3mt\x1b[0m");
    EXPECT_EQ(styled("t", {.background = color::rgb(255, 128, 0)}), "\x1b[48;2;255;128;0mt\x1b[0m");
    // an index under 16 is a basic colour, written as one
    EXPECT_EQ(styled("p", {.foreground = color::index(9)}), "\x1b[91mp\x1b[0m");
}

TEST(IoStyle_Tests, BroughtDownToTheTerminal) {
    // 24 bits on 256: xterm's cube and gray ramp
    EXPECT_EQ(styled("t", {.foreground = color::rgb(255, 135, 0)}, color_support::palette), "\x1b[38;5;208mt\x1b[0m");
    EXPECT_EQ(styled("t", {.foreground = color::rgb(0, 0, 0)}, color_support::palette), "\x1b[38;5;16mt\x1b[0m");
    EXPECT_EQ(styled("t", {.foreground = color::rgb(255, 255, 255)}, color_support::palette), "\x1b[38;5;231mt\x1b[0m");
    EXPECT_EQ(styled("t", {.foreground = color::rgb(128, 128, 128)}, color_support::palette), "\x1b[38;5;244mt\x1b[0m");
    EXPECT_EQ(styled("t", {.foreground = color::rgb(95, 135, 175)}, color_support::palette), "\x1b[38;5;67mt\x1b[0m");
    // 24 bits and 256 on 16: the nearest of xterm's basic colours
    EXPECT_EQ(styled("t", {.foreground = color::rgb(250, 10, 10)}, color_support::basic), "\x1b[91mt\x1b[0m");
    EXPECT_EQ(styled("t", {.foreground = color::rgb(200, 0, 0)}, color_support::basic), "\x1b[31mt\x1b[0m");
    EXPECT_EQ(styled("t", {.foreground = color::index(196)}, color_support::basic), "\x1b[91mt\x1b[0m");
    EXPECT_EQ(styled("t", {.background = color::index(232)}, color_support::basic), "\x1b[40mt\x1b[0m");
    // the palette's own on 256 stay
    EXPECT_EQ(styled("t", {.foreground = color::index(100)}, color_support::palette), "\x1b[38;5;100mt\x1b[0m");
}

TEST(IoStyle_Tests, PlainWhereNoColourIsShown) {
    EXPECT_EQ(styled("x", {.foreground = color::red, .bold = true}, color_support::none), "x");
    EXPECT_EQ(styled("x", {}), "x");
    EXPECT_EQ(styled("x", {.foreground = color()}), "x");   // the terminal's own colour: nothing to turn on
    EXPECT_EQ(styled("", {.bold = true}), "\x1b[1m\x1b[0m");
}

TEST(IoStyle_Tests, AColourAsAValue) {
    constexpr color c = color::rgb(1, 2, 3);
    static_assert(c.type() == color::kind::rgb && io::detail::ColorAccess::r(c) == 1 && io::detail::ColorAccess::g(c) == 2 && io::detail::ColorAccess::b(c) == 3);
    static_assert(color::red == color::index(1));
    static_assert(color() != color::black);
    static_assert(color().type() == color::kind::none);
    static_assert(sizeof(color) == 4);
    EXPECT_EQ(io::detail::ColorAccess::value(color::index(200)), 200);
    io::style a{.foreground = color::red};
    io::style b{.foreground = color::red};
    EXPECT_EQ(a, b);
    b.bold = true;
    EXPECT_NE(a, b);
}

TEST(IoStyle_Tests, WhatTheEnvironmentSays) {
    using io::detail::colors_of;
    // NO_COLOR above everything
    EXPECT_EQ(colors_of(true, "1", "3", "1", "xterm-256color", "truecolor"), color_support::none);
    EXPECT_EQ(colors_of(true, "", nullptr, nullptr, "xterm", nullptr), color_support::basic);   // an empty NO_COLOR is unset
    // a terminal by its TERM and COLORTERM
    EXPECT_EQ(colors_of(true, nullptr, nullptr, nullptr, "xterm", nullptr), color_support::basic);
    EXPECT_EQ(colors_of(true, nullptr, nullptr, nullptr, "xterm-256color", nullptr), color_support::palette);
    EXPECT_EQ(colors_of(true, nullptr, nullptr, nullptr, "xterm-256color", "truecolor"), color_support::true_color);
    EXPECT_EQ(colors_of(true, nullptr, nullptr, nullptr, "xterm", "24bit"), color_support::true_color);
    EXPECT_EQ(colors_of(true, nullptr, nullptr, nullptr, "xterm-direct", nullptr), color_support::true_color);
    EXPECT_EQ(colors_of(true, nullptr, nullptr, nullptr, "dumb", "truecolor"), color_support::none);
    EXPECT_EQ(colors_of(true, nullptr, nullptr, nullptr, nullptr, nullptr), color_support::none);
    EXPECT_EQ(colors_of(true, nullptr, nullptr, nullptr, "", nullptr), color_support::none);
    // no terminal: none, unless forced
    EXPECT_EQ(colors_of(false, nullptr, nullptr, nullptr, "xterm-256color", "truecolor"), color_support::none);
    EXPECT_EQ(colors_of(false, nullptr, nullptr, "1", "xterm-256color", nullptr), color_support::palette);
    EXPECT_EQ(colors_of(false, nullptr, nullptr, "0", "xterm", nullptr), color_support::none);
    EXPECT_EQ(colors_of(false, nullptr, "1", nullptr, nullptr, nullptr), color_support::basic);
    EXPECT_EQ(colors_of(false, nullptr, "2", nullptr, nullptr, nullptr), color_support::palette);
    EXPECT_EQ(colors_of(false, nullptr, "3", nullptr, nullptr, nullptr), color_support::true_color);
    EXPECT_EQ(colors_of(false, nullptr, "true", nullptr, "xterm-256color", nullptr), color_support::palette);
    // FORCE_COLOR names the level, whatever TERM and COLORTERM say (audit
    // io-rest 9: 1 and 2 gave 24 bits under COLORTERM=truecolor)
    EXPECT_EQ(colors_of(false, nullptr, "1", nullptr, "xterm-256color", "truecolor"), color_support::basic);
    EXPECT_EQ(colors_of(true, nullptr, "1", nullptr, "xterm-256color", "truecolor"), color_support::basic);
    EXPECT_EQ(colors_of(false, nullptr, "2", nullptr, "xterm-256color", "truecolor"), color_support::palette);
    EXPECT_EQ(colors_of(true, nullptr, "2", nullptr, "xterm-direct", nullptr), color_support::palette);
    EXPECT_EQ(colors_of(false, nullptr, "3", nullptr, "xterm", nullptr), color_support::true_color);
    EXPECT_EQ(colors_of(false, nullptr, "true", nullptr, "xterm", "truecolor"), color_support::true_color);   // another value: what they say
    // FORCE_COLOR=0 turns colour off, a terminal or not
    EXPECT_EQ(colors_of(true, nullptr, "0", nullptr, "xterm", nullptr), color_support::none);
    EXPECT_EQ(colors_of(true, nullptr, "false", nullptr, "xterm", nullptr), color_support::none);
}

TEST(IoStyle_Tests, AStreamThatIsNoTerminal) {
    Env env;
    env.set("NO_COLOR", nullptr);
    env.set("FORCE_COLOR", nullptr);
    env.set("CLICOLOR_FORCE", nullptr);
    auto p = io::pipe().value();
    EXPECT_EQ(io::terminal_colors(p.write.fd()), color_support::none);
    env.set("FORCE_COLOR", "1");
    EXPECT_NE(io::terminal_colors(p.write.fd()), color_support::none);
    env.set("NO_COLOR", "1");
    EXPECT_EQ(io::terminal_colors(p.write.fd()), color_support::none);
}

TEST(IoStyle_Tests, ATerminal) {
    Env env;
    env.set("NO_COLOR", nullptr);
    env.set("FORCE_COLOR", nullptr);
    env.set("TERM", "xterm-256color");
    env.set("COLORTERM", nullptr);
    io::pty p = io::open_pty().value();
    io::file t = p.terminal();   // the terminal end of a pty is a terminal
    EXPECT_EQ(io::terminal_colors(t.fd()), color_support::palette);
    env.set("COLORTERM", "truecolor");
    EXPECT_EQ(io::terminal_colors(t.fd()), color_support::true_color);
    env.set("TERM", "dumb");
    EXPECT_EQ(io::terminal_colors(t.fd()), color_support::none);
}

#endif
