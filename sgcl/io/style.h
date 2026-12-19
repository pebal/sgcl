//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/core/string.h>

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unistd.h>
#if defined(_WIN32)
#include <sgcl/io/detail/win_terminal.h>
#endif

namespace sgcl::inline v1::io {
    // Text in colour on a terminal: the SGR sequences of ECMA-48 (ESC [ …
    // m) every terminal of the last thirty years reads, and what a stream
    // can show of them. A program asks once (terminal_colors) and styles
    // its text for that (styled), so that output to a file, a pipe, a dumb
    // terminal or a user who set NO_COLOR is plain text; a colour the
    // terminal cannot show is brought down to the nearest one it can.

    // How many colours a stream shows: none (a file, a pipe, NO_COLOR,
    // TERM=dumb), the 16 of the basic palette, the 256 of xterm's, or any
    // colour in 24 bits
    enum class color_support { none, basic, palette, true_color };

    class color;

    namespace detail {
        // The bytes of a colour: the index (palette) or red (rgb), green, blue
        struct ColorAccess {
            static constexpr uint8_t value(const color& c) noexcept;
            static constexpr uint8_t r(const color& c) noexcept;
            static constexpr uint8_t g(const color& c) noexcept;
            static constexpr uint8_t b(const color& c) noexcept;
        };
    }

    // A colour: the terminal's default, one of the 16 named (black … white
    // and their bright forms, the basic palette), an index into the 256 of
    // xterm's palette, or red, green and blue in 24 bits. A value of four
    // bytes, compared as such
    class color {
    public:
        enum class kind : uint8_t { none, palette, rgb };

        // The terminal's own colour (SGR 39 and 49)
        SGCL_INLINE_HOT constexpr color() noexcept = default;

        // An index of xterm's palette: 0–7 the basic colours, 8–15 their
        // bright forms, 16–231 a cube of 6 x 6 x 6, 232–255 grays
        SGCL_INLINE_HOT static constexpr color index(uint8_t n) noexcept {
            return color(kind::palette, n, 0, 0);
        }

        SGCL_INLINE_HOT static constexpr color rgb(uint8_t r, uint8_t g, uint8_t b) noexcept {
            return color(kind::rgb, r, g, b);
        }

        static const color black, red, green, yellow, blue, magenta, cyan, white;
        static const color bright_black, bright_red, bright_green, bright_yellow, bright_blue, bright_magenta, bright_cyan, bright_white;

        // What the colour is: the terminal's own, an index of the palette, RGB
        SGCL_INLINE_HOT constexpr kind type() const noexcept {
            return _kind;
        }

        friend constexpr bool operator==(const color&, const color&) noexcept = default;

    private:
        friend struct detail::ColorAccess;

        SGCL_INLINE_HOT constexpr color(kind k, uint8_t a, uint8_t b, uint8_t c) noexcept
        : _kind(k), _a(a), _b(b), _c(c) {
        }

        kind _kind = kind::none;
        uint8_t _a = 0;
        uint8_t _b = 0;
        uint8_t _c = 0;
    };

    namespace detail {
        constexpr uint8_t ColorAccess::value(const color& c) noexcept {
            return c._a;
        }

        constexpr uint8_t ColorAccess::r(const color& c) noexcept {
            return c._a;
        }

        constexpr uint8_t ColorAccess::g(const color& c) noexcept {
            return c._b;
        }

        constexpr uint8_t ColorAccess::b(const color& c) noexcept {
            return c._c;
        }
    }

    inline constexpr color color::black = color::index(0);
    inline constexpr color color::red = color::index(1);
    inline constexpr color color::green = color::index(2);
    inline constexpr color color::yellow = color::index(3);
    inline constexpr color color::blue = color::index(4);
    inline constexpr color color::magenta = color::index(5);
    inline constexpr color color::cyan = color::index(6);
    inline constexpr color color::white = color::index(7);
    inline constexpr color color::bright_black = color::index(8);
    inline constexpr color color::bright_red = color::index(9);
    inline constexpr color color::bright_green = color::index(10);
    inline constexpr color color::bright_yellow = color::index(11);
    inline constexpr color color::bright_blue = color::index(12);
    inline constexpr color color::bright_magenta = color::index(13);
    inline constexpr color color::bright_cyan = color::index(14);
    inline constexpr color color::bright_white = color::index(15);

    // A style of text: the colours of the characters and of their
    // background, and the attributes; the default is plain text
    struct style {
        color foreground;
        color background;
        bool bold = false;
        bool dim = false;
        bool italic = false;
        bool underline = false;
        bool blink = false;
        bool reverse = false;
        bool strikethrough = false;

        friend constexpr bool operator==(const style&, const style&) noexcept = default;
    };

    namespace detail {
        // A variable of the environment set and not empty
        SGCL_API const char* env_value(const char* name) noexcept;

        // What the environment says, the descriptor aside: NO_COLOR
        // (no-color.org: set and not empty, no colour); FORCE_COLOR (0 or
        // false: none; 1: basic; 2: 256; 3: 24 bits, each the level it
        // names, as supports-color has them, whatever TERM and COLORTERM
        // say; anything else, true among them: what TERM and COLORTERM
        // say, as a terminal's; audit io-rest 9: 1 and 2 gave 24 bits)
        // and CLICOLOR_FORCE (not 0: colour) where the stream is no
        // terminal; TERM=dumb none; COLORTERM truecolor or 24bit, or a TERM
        // naming -direct, 24 bits; a TERM naming 256color the palette
        SGCL_API color_support colors_of(bool terminal, const char* no_color, const char* force, const char* clicolor_force,
                                       const char* term, const char* colorterm) noexcept;

#if defined(_WIN32)
        // A console's virtual terminal processing turned on, which makes it
        // read the sequences (Windows 10 1511 and later); false where the
        // console refuses
        SGCL_API bool enable_virtual_terminal(int fd) noexcept;
#endif

        // The nearest of the 16 basic colours to an RGB one (xterm's
        // values of them), by squared distance
        SGCL_API uint8_t nearest_basic(uint8_t r, uint8_t g, uint8_t b) noexcept;

        // An index of the palette as RGB (xterm's cube and ramp)
        SGCL_API void palette_rgb(uint8_t n, uint8_t& r, uint8_t& g, uint8_t& b) noexcept;

        // The nearest index of the palette's cube or gray ramp to an RGB
        // colour (the 16 basic ones left out: terminals redefine them)
        SGCL_API uint8_t nearest_palette(uint8_t r, uint8_t g, uint8_t b) noexcept;

        SGCL_API void append_number(std::string& out, unsigned n) noexcept;

        // The parameters of one colour, brought down to what is supported:
        // 30–37 and 90–97 (40–47, 100–107 for a background), 38;5;n,
        // 38;2;r;g;b
        SGCL_API void append_color(std::string& out, const color& c, bool background, color_support support) noexcept;

        // The sequence that turns the style on, empty for plain text or no colour
        SGCL_API std::string sgr_of(const style& s, color_support support) noexcept;
    }

    // How many colours the stream on the descriptor shows (standard output
    // by default), from whether it is a terminal and the environment:
    // NO_COLOR set means none, whatever else; FORCE_COLOR and
    // CLICOLOR_FORCE give colour to a stream that is no terminal (a pipe
    // into less -R, a CI log); a terminal with TERM=dumb, or without a TERM,
    // none; COLORTERM=truecolor or 24bit 24 bits, a TERM of 256color the
    // palette, any other terminal the 16 basic colours. On Windows a console
    // has its virtual terminal processing turned on here, the colours
    // basic unless the environment says more
    SGCL_API color_support terminal_colors(int fd = 1) noexcept;

    // The text in the style: the sequence that turns the style on, the
    // text, SGR 0 after it; the text as it is for plain text or a stream
    // without colour. The support by default is standard output's, asked
    // at each call; a program that writes much asks terminal_colors once
    SGCL_API string styled(const string& text, const style& s, color_support support = terminal_colors()) noexcept;

    // The text in a colour, the one-line form: styled(text, {.foreground = c})
    SGCL_INLINE_HOT string styled(const string& text, const color& c, color_support support = terminal_colors()) noexcept {
        return styled(text, style{.foreground = c}, support);
    }
}
