//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/io/style.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/string.h>
#include <sgcl/io/style.h>

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>

namespace sgcl::inline v1::io {
    namespace detail {
        color_support colors_of(bool terminal, const char* no_color, const char* force, const char* clicolor_force,
                                       const char* term, const char* colorterm) noexcept {
            if (no_color && *no_color) {
                return color_support::none;
            }
            auto from_term = [&]() {
                if (colorterm && (!std::strcmp(colorterm, "truecolor") || !std::strcmp(colorterm, "24bit"))) {
                    return color_support::true_color;
                }
                if (term && std::strstr(term, "-direct")) {
                    return color_support::true_color;
                }
                if (term && std::strstr(term, "256color")) {
                    return color_support::palette;
                }
                return color_support::basic;
            };
            if (force && *force) {
                if (!std::strcmp(force, "0") || !std::strcmp(force, "false")) {
                    return color_support::none;
                }
                if (!std::strcmp(force, "3")) {
                    return color_support::true_color;
                }
                if (!std::strcmp(force, "2")) {
                    return color_support::palette;
                }
                if (!std::strcmp(force, "1")) {
                    return color_support::basic;
                }
                return from_term();
            }
            if (!terminal) {
                if (clicolor_force && *clicolor_force && std::strcmp(clicolor_force, "0") != 0) {
                    return from_term();
                }
                return color_support::none;
            }
            if (term && !std::strcmp(term, "dumb")) {
                return color_support::none;
            }
#if !defined(_WIN32)
            if (!term || !*term) {
                return color_support::none;   // no TERM: no terminal type known (a service's descriptor that is a tty)
            }
#endif
            return from_term();
        }

#if (defined(_WIN32))
        bool enable_virtual_terminal(int fd) noexcept {
            win::Handle h = win::GetStdHandle(fd == 2 ? win::Dword(-12) : win::Dword(-11));
            win::Dword mode = 0;
            if (!win::GetConsoleMode(h, &mode)) {
                return false;
            }
            constexpr win::Dword VirtualTerminalProcessing = 0x0004;   // ENABLE_VIRTUAL_TERMINAL_PROCESSING
            return (mode & VirtualTerminalProcessing) || win::SetConsoleMode(h, mode | VirtualTerminalProcessing);
        }
#endif
    }

    color_support terminal_colors(int fd) noexcept {
        bool terminal = ::isatty(fd) == 1;
#if defined(_WIN32)
        terminal = terminal && detail::enable_virtual_terminal(fd);
#endif
        return detail::colors_of(terminal, ::getenv("NO_COLOR"), ::getenv("FORCE_COLOR"), ::getenv("CLICOLOR_FORCE"),
                                 ::getenv("TERM"), ::getenv("COLORTERM"));
    }
}

namespace sgcl::inline v1::io {
    namespace detail {
        uint8_t nearest_basic(uint8_t r, uint8_t g, uint8_t b) noexcept {
            static constexpr uint8_t table[16][3] = {
                {0, 0, 0}, {205, 0, 0}, {0, 205, 0}, {205, 205, 0}, {0, 0, 238}, {205, 0, 205}, {0, 205, 205}, {229, 229, 229},
                {127, 127, 127}, {255, 0, 0}, {0, 255, 0}, {255, 255, 0}, {92, 92, 255}, {255, 0, 255}, {0, 255, 255}, {255, 255, 255}};
            unsigned best = 0;
            unsigned best_distance = ~0u;
            for (unsigned i = 0; i < 16; ++i) {
                const int dr = int(table[i][0]) - r;
                const int dg = int(table[i][1]) - g;
                const int db = int(table[i][2]) - b;
                const unsigned d = unsigned(dr * dr + dg * dg + db * db);
                best = d < best_distance ? i : best;
                best_distance = d < best_distance ? d : best_distance;
            }
            return uint8_t(best);
        }

        uint8_t nearest_palette(uint8_t r, uint8_t g, uint8_t b) noexcept {
            auto level = [](uint8_t v) -> unsigned { return v < 48 ? 0 : v < 115 ? 1 : (v - 35) / 40; };
            const unsigned cr = level(r), cg = level(g), cb = level(b);
            const uint8_t cube = uint8_t(16 + 36 * cr + 6 * cg + cb);
            const unsigned average = (unsigned(r) + g + b) / 3;
            const uint8_t gray = uint8_t(average > 238 ? 255 : 232 + (average > 8 ? (average - 8) / 10 : 0));
            auto distance = [&](uint8_t n) {
                uint8_t pr, pg, pb;
                palette_rgb(n, pr, pg, pb);
                const int dr = int(pr) - r, dg = int(pg) - g, db = int(pb) - b;
                return unsigned(dr * dr + dg * dg + db * db);
            };
            return distance(gray) < distance(cube) ? gray : cube;
        }

        void append_color(std::string& out, const color& c, bool background, color_support support) noexcept {
            if (c.type() == color::kind::none) {
                return;
            }
            uint8_t index = ColorAccess::value(c);
            bool rgb = c.type() == color::kind::rgb;
            if (rgb && support != color_support::true_color) {
                index = support == color_support::palette ? nearest_palette(ColorAccess::r(c), ColorAccess::g(c), ColorAccess::b(c)) : nearest_basic(ColorAccess::r(c), ColorAccess::g(c), ColorAccess::b(c));
                rgb = false;
            }
            if (!rgb && index >= 16 && support == color_support::basic) {
                uint8_t r, g, b;
                palette_rgb(index, r, g, b);
                index = nearest_basic(r, g, b);
            }
            if (!out.empty() && out.back() != '[') {
                out += ';';
            }
            if (rgb) {
                out += background ? "48;2;" : "38;2;";
                append_number(out, ColorAccess::r(c));
                out += ';';
                append_number(out, ColorAccess::g(c));
                out += ';';
                append_number(out, ColorAccess::b(c));
            } else if (index < 16) {
                append_number(out, (index < 8 ? 30u + index : 90u + index - 8) + (background ? 10u : 0u));
            } else {
                out += background ? "48;5;" : "38;5;";
                append_number(out, index);
            }
        }

        std::string sgr_of(const style& s, color_support support) noexcept {
            std::string out;
            if (support == color_support::none || s == style{}) {
                return out;
            }
            out = "\x1b[";
            static constexpr const char* codes[] = {"1", "2", "3", "4", "5", "7", "9"};
            const bool on[] = {s.bold, s.dim, s.italic, s.underline, s.blink, s.reverse, s.strikethrough};
            for (size_t i = 0; i < sizeof on; ++i) {
                if (on[i]) {
                    if (out.back() != '[') {
                        out += ';';
                    }
                    out += codes[i];
                }
            }
            append_color(out, s.foreground, false, support);
            append_color(out, s.background, true, support);
            if (out.size() == 2) {   // only colours the terminal's own: nothing to turn on
                return std::string();
            }
            out += 'm';
            return out;
        }
    }

    string styled(const string& text, const style& s, color_support support) noexcept {
        std::string on = detail::sgr_of(s, support);
        if (on.empty()) {
            return text;
        }
        on.append(text.data(), text.size());
        on += "\x1b[0m";
        return string(on);
    }
}

namespace sgcl::inline v1::io {
    namespace detail {
        const char* env_value(const char* name) noexcept {
            const char* v = ::getenv(name);
            return v && *v ? v : nullptr;
        }

        void palette_rgb(uint8_t n, uint8_t& r, uint8_t& g, uint8_t& b) noexcept {
            static constexpr uint8_t basic[16][3] = {
                {0, 0, 0}, {205, 0, 0}, {0, 205, 0}, {205, 205, 0}, {0, 0, 238}, {205, 0, 205}, {0, 205, 205}, {229, 229, 229},
                {127, 127, 127}, {255, 0, 0}, {0, 255, 0}, {255, 255, 0}, {92, 92, 255}, {255, 0, 255}, {0, 255, 255}, {255, 255, 255}};
            if (n < 16) {
                r = basic[n][0];
                g = basic[n][1];
                b = basic[n][2];
            } else if (n < 232) {
                static constexpr uint8_t level[6] = {0, 95, 135, 175, 215, 255};
                const unsigned i = n - 16u;
                r = level[i / 36];
                g = level[(i / 6) % 6];
                b = level[i % 6];
            } else {
                r = g = b = uint8_t(8 + 10 * (n - 232));
            }
        }

        void append_number(std::string& out, unsigned n) noexcept {
            char digits[4];
            int len = 0;
            do {
                digits[len++] = char('0' + n % 10);
                n /= 10;
            } while (n);
            while (len) {
                out += digits[--len];
            }
        }
    }
}
