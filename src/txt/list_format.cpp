//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/txt/list_format.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/string.h>
#include <sgcl/txt/list_format.h>
#include <sgcl/txt/locale.h>
#include <src/txt/detail/cldr_lists.h>
#include <sgcl/txt/detail/cldr.h>

#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::txt {
    namespace detail::cldr {
        bool spanish_i(std::string_view s) noexcept {
            auto lower = [](std::string_view t, size_t i) -> char {
                char c = i < t.size() ? t[i] : 0;
                return c >= 'A' && c <= 'Z' ? char(c + 32) : c;
            };
            size_t k = 0;
            bool h = lower(s, 0) == 'h';
            if (h) {
                k = 1;
            }
            bool i = lower(s, k) == 'i' || (s.substr(k, 2) == "\xC3\xAD" || s.substr(k, 2) == "\xC3\x8D");
            if (!i) {
                return false;
            }
            if (!h) {
                return true;
            }
            size_t after = k + (lower(s, k) == 'i' ? 1 : 2);
            char next = lower(s, after);
            return next != 'a' && next != 'e';   // hielo, hiato: a diphthong, y
        }

        bool spanish_o(std::string_view s) noexcept {
            auto lower = [](std::string_view t, size_t i) -> char {
                char c = i < t.size() ? t[i] : 0;
                return c >= 'A' && c <= 'Z' ? char(c + 32) : c;
            };
            size_t k = lower(s, 0) == 'h' ? 1 : 0;
            if (lower(s, k) == 'o' || s.substr(k, 2) == "\xC3\xB3" || s.substr(k, 2) == "\xC3\x93") {
                return true;
            }
            if (!s.empty() && s[0] == '8') {
                return true;
            }
            // 11, 11.000, 11 000: once, once mil
            if (s.substr(0, 2) == "11") {
                size_t i = 2;
                while (i < s.size()) {
                    if (s[i] == '.') {
                        ++i;
                    }
                    size_t d = 0;
                    while (i + d < s.size() && s[i + d] >= '0' && s[i + d] <= '9') {
                        ++d;
                    }
                    if (d == 0) {
                        break;
                    }
                    if (d != 3) {
                        return false;
                    }
                    i += d;
                }
                return i == s.size() || s[i] == ' ';
            }
            return false;
        }

        std::string_view list_connector(std::string_view pattern, std::string_view second_start, uint16_t language_kind,
                                               char (&fixed)[64]) noexcept {
            if (language_kind == 1 && pattern.size() < sizeof fixed) {
                size_t y = pattern.find(" y {1}");
                size_t o = pattern.find(" o {1}");
                if ((y != std::string_view::npos && spanish_i(second_start))
                    || (o != std::string_view::npos && spanish_o(second_start))) {
                    size_t at = y != std::string_view::npos ? y : o;
                    for (size_t i = 0; i < pattern.size(); ++i) {
                        fixed[i] = pattern[i];
                    }
                    fixed[at + 1] = y != std::string_view::npos ? 'e' : 'u';
                    return std::string_view(fixed, pattern.size());
                }
            } else if (language_kind == 2 && pattern.size() + 1 < sizeof fixed) {
                size_t v = pattern.find("\xD7\x95{1}");
                if (v != std::string_view::npos && !second_start.empty() && !hebrew_start(second_start)) {
                    size_t n = 0;
                    for (size_t i = 0; i < pattern.size(); ++i) {
                        fixed[n++] = pattern[i];
                        if (i == v + 1) {
                            fixed[n++] = '-';
                        }
                    }
                    return std::string_view(fixed, n);
                }
            }
            return pattern;
        }

        void list_put(ListSink& out, std::string_view text, std::string_view first) noexcept {
            size_t i = 0;
            while (i < text.size()) {
                if (text[i] == '{' && i + 2 < text.size() && text[i + 2] == '}' && text[i + 1] == '0') {
                    out.put(first);
                    i += 3;
                    continue;
                }
                size_t j = text.find('{', i + 1);
                if (j == std::string_view::npos) {
                    j = text.size();
                }
                out.put(text.substr(i, j - i));
                i = j;
            }
        }

        void write_list(ListSink& out, span<const string> items, uint16_t locale, list_type t,
                               width w, uint16_t language_kind) {
            size_t n = items.size();
            if (n == 0) {
                return;
            }
            if (n == 1) {
                out.put(items[0].as_string_view());
                return;
            }
            uint32_t type = uint32_t(t) * 3 + uint32_t(w);
            uint32_t row = ListLocales[ListLocale[locale] * ListLocalesWidth + type];
            auto part = [&](int k) {
                return ListTexts[sparse(ListPatterns, ListPatternsStart, row, uint32_t(k))];
            };
            if (n == 2) {
                list_pattern(out, part(3), items[0].as_string_view(), [&] { out.put(items[1].as_string_view()); }, items[1].as_string_view(),
                             language_kind);
                return;
            }
            if (n == 3 && !part(4).empty()) {
                // a pattern of three: {0}, {1} and {2} in one
                std::string_view p = part(4);
                size_t i = 0;
                while (i < p.size()) {
                    if (p[i] == '{' && i + 2 < p.size() && p[i + 2] == '}' && p[i + 1] >= '0' && p[i + 1] <= '2') {
                        out.put(items[size_t(p[i + 1] - '0')].as_string_view());
                        i += 3;
                        continue;
                    }
                    out.put(p.substr(i, 1));
                    ++i;
                }
                return;
            }
            // start(item 0, middle(item 1, ... end(item n-2, item n-1))),
            // written forward without recursion (a level a item ended a
            // thread's stack at a few thousand items): what each pattern
            // has before its {1}, then the next level, and what it has
            // after its {1} (nothing in CLDR's patterns but a few) kept
            // and written last, the innermost first
            struct After {
                std::string_view text;   // in the patterns' table
                std::string owned;       // or a copy of a connector fixed on the stack
                std::string_view first;
            };
            std::vector<After> after;
            auto open = [&](std::string_view pattern, size_t i) {
                char fixed[64];
                pattern = list_connector(pattern, items[i + 1].as_string_view(), language_kind, fixed);
                const bool on_stack = pattern.data() == fixed;
                const size_t one = pattern.find("{1}");
                if (one == std::string_view::npos) {
                    list_put(out, pattern, items[i].as_string_view());
                    return false;   // no place for the rest
                }
                list_put(out, pattern.substr(0, one), items[i].as_string_view());
                const std::string_view rest = pattern.substr(one + 3);
                if (!rest.empty()) {
                    After a;
                    a.first = items[i].as_string_view();
                    if (on_stack) {
                        a.owned = std::string(rest);
                    } else {
                        a.text = rest;
                    }
                    after.push_back(std::move(a));
                }
                return true;
            };
            bool more = open(part(0), 0);
            for (size_t i = 1; more && i < n - 2; ++i) {
                more = open(part(1), i);
            }
            if (more) {
                list_pattern(out, part(2), items[n - 2].as_string_view(), [&] { out.put(items[n - 1].as_string_view()); }, items[n - 1].as_string_view(),
                             language_kind);
            }
            for (size_t k = after.size(); k-- > 0;) {
                list_put(out, after[k].owned.empty() ? after[k].text : std::string_view(after[k].owned), after[k].first);
            }
        }
    }

    string format_list(span<const string> items, const locale& l,
                              list_type t, width w) {
        uint16_t index = detail::cldr::locale_index(l);
        uint16_t kind = detail::cldr::list_language_kind(l);
        char room[256];
        detail::cldr::ListSink out{room, room + sizeof room};
        detail::cldr::write_list(out, items, index, t, w, kind);
        if (out.size <= sizeof room) {
            return string(std::string_view(room, out.size));
        }
        size_t n = out.size;
        return sgcl::detail::StringAccess::bounded<string>(n, [&](char* chars) {
            detail::cldr::ListSink again{chars, chars + n};
            detail::cldr::write_list(again, items, index, t, w, kind);
            return again.size < n ? again.size : n;
        });
    }
}

namespace sgcl::inline v1::txt {
    namespace detail::cldr {
        bool hebrew_start(std::string_view s) noexcept {
            // U+0590..U+05FF: D6 90 .. D7 BF
            return s.size() >= 2 && (uint8_t(s[0]) == 0xD6 || uint8_t(s[0]) == 0xD7)
                && (uint8_t(s[0]) == 0xD7 || uint8_t(s[1]) >= 0x90);
        }

        void ListSink::put(std::string_view s) noexcept {
            size_t room = size_t(end - at);
            size_t n = s.size() < room ? s.size() : room;
            for (size_t i = 0; i < n; ++i) {
                at[i] = s[i];
            }
            at += n;
            size += s.size();
        }

        uint16_t list_language_kind(const locale& l) noexcept {
            uint32_t language = l.subtag();
            return language == (uint32_t('e') << 8 | 's') ? 1 : language == (uint32_t('h') << 8 | 'e') ? 2 : 0;
        }
    }

    string format_list(std::initializer_list<string> items, const locale& l,
                              list_type t, width w) {
        return format_list(span<const string>(items.begin(), items.size()), l, t, w);
    }
}
