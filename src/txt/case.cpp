//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/txt/case.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/string.h>
#include <sgcl/core/unicode.h>
#include <sgcl/core/utf8.h>
#include <sgcl/txt/case.h>
#include <sgcl/txt/detail/case_tables.h>
#include <sgcl/txt/detail/lent.h>
#include <sgcl/txt/locale.h>
#include <sgcl/txt/normalize.h>
#include <sgcl/txt/segment.h>

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace sgcl::inline v1::txt {
    namespace detail {
        bool final_sigma(std::string_view text, size_t at, size_t after) noexcept {
            bool before = false;
            for (size_t i = at; i > 0;) {
                auto [c, n] = utf8::decode_last(text, i);
                i -= n;
                if (is_case_ignorable(c)) {
                    continue;
                }
                before = is_cased(c);
                break;
            }
            if (!before) {
                return false;
            }
            for (size_t i = after; i < text.size();) {
                auto [c, n] = utf8::decode(text, i);
                i += n;
                if (is_case_ignorable(c)) {
                    continue;
                }
                return !is_cased(c);
            }
            return true;
        }

        bool more_above(std::string_view text, size_t after) noexcept {
            for (size_t i = after; i < text.size();) {
                auto [c, n] = utf8::decode(text, i);
                i += n;
                auto cc = ccc_fn(c);
                if (cc == 230) {
                    return true;
                }
                if (cc == 0) {
                    return false;
                }
            }
            return false;
        }

        bool after_soft_dotted(std::string_view text, size_t at) noexcept {
            for (size_t i = at; i > 0;) {
                auto [c, n] = utf8::decode_last(text, i);
                i -= n;
                auto cc = ccc_fn(c);
                if (cc == 230) {
                    return false;
                }
                if (cc == 0) {
                    return is_soft_dotted(c);
                }
            }
            return false;
        }

        bool after_I(std::string_view text, size_t at) noexcept {
            for (size_t i = at; i > 0;) {
                auto [c, n] = utf8::decode_last(text, i);
                i -= n;
                auto cc = ccc_fn(c);
                if (cc == 230) {
                    return false;
                }
                if (cc == 0) {
                    return c == U'I';
                }
            }
            return false;
        }

        bool before_dot(std::string_view text, size_t after) noexcept {
            for (size_t i = after; i < text.size();) {
                auto [c, n] = utf8::decode(text, i);
                i += n;
                if (c == 0x0307) {
                    return true;
                }
                auto cc = ccc_fn(c);
                if (cc == 0 || cc == 230) {
                    return false;
                }
            }
            return false;
        }

        void case_one(CodePoints& out, std::string_view text, size_t at, size_t after,
                             char32_t c, Casing to, locale where) noexcept {
            if (to == Casing::lower) {
                if (c == 0x03A3 && final_sigma(text, at, after)) {
                    out.push_back(0x03C2);                     // the sigma that ends a word
                    return;
                }
                if (where.dotted_i()) {
                    if (c == 0x0130) {
                        out.push_back(U'i');                   // in Turkish the dot is the letter
                        return;
                    }
                    if (c == 0x0307 && after_I(text, at)) {
                        return;                                // a dot written after an I is the letter's own
                    }
                    if (c == U'I') {
                        out.push_back(before_dot(text, after) ? U'i' : 0x0131);
                        return;
                    }
                }
                if (where.keeps_dot() && (c == 0x00CC || c == 0x00CD || c == 0x0128)) {
                    out.push_back(U'i');                       // Ì Í Ĩ: the dot kept under the accent, always
                    out.push_back(0x0307);
                    out.push_back(c == 0x00CC ? 0x0300 : c == 0x00CD ? 0x0301 : 0x0303);
                    return;
                }
                if (where.keeps_dot() && (c == U'I' || c == U'J' || c == 0x012E) && more_above(text, after)) {
                    out.push_back(c == U'I' ? U'i' : c == U'J' ? U'j' : 0x012F);
                    out.push_back(0x0307);                     // Lithuanian keeps the dot under the accent
                    return;
                }
                if (auto d = full_of(c, case_tables::FullLower)) {
                    append(out, d);
                    return;
                }
                out.push_back(unicode::to_lower(c));
                return;
            }
            if (where.dotted_i() && c == U'i' && to != Casing::lower) {
                out.push_back(0x0130);                         // and back again
                return;
            }
            if (where.keeps_dot() && c == 0x0307 && after_soft_dotted(text, at)) {
                return;
            }
            // the title table holds only where the title case is not the
            // upper case: elsewhere a title is the full upper mapping
            // ("ǰ" is "J̌" in both), and only then the simple one
            if (to == Casing::title) {
                if (auto d = full_of(c, case_tables::FullTitle)) {
                    append(out, d);
                    return;
                }
            }
            if (auto d = full_of(c, case_tables::FullUpper)) {
                append(out, d);
                return;
            }
            out.push_back(unicode::to_upper(c));
        }
    }

    string to_lower_full(const string& text, locale where) {
        if (where == locale() && utf8::all_ascii(text.as_string_view())) {
            return detail::ascii_cased<'A', 'Z', 32>(text);
        }
        return detail::cased_text(text, [&](std::string_view v, detail::CodePoints& out) {
            // pinned to 64 bytes, as normalized_points' loop is (normalize.h)
            SGCL_TXT_ALIGN_LOOP
            for (size_t i = 0; i < v.size();) {
                auto [c, n] = utf8::decode(v, i);
                detail::case_one(out, v, i, i + n, c, detail::Casing::lower, where);
                i += n;
            }
        });
    }

    string to_upper_full(const string& text, locale where) {
        if (where == locale() && utf8::all_ascii(text.as_string_view())) {
            return detail::ascii_cased<'a', 'z', -32>(text);
        }
        return detail::cased_text(text, [&](std::string_view v, detail::CodePoints& out) {
            // pinned to 64 bytes, as normalized_points' loop is (normalize.h)
            SGCL_TXT_ALIGN_LOOP
            for (size_t i = 0; i < v.size();) {
                auto [c, n] = utf8::decode(v, i);
                detail::case_one(out, v, i, i + n, c, detail::Casing::upper, where);
                i += n;
            }
        });
    }

    string to_title(string_view text, locale where) {
        return detail::cased_text(text, [&](std::string_view v, detail::CodePoints& out) {
            // the words of word_breaks, walked where the text lies
            for (size_t base = 0, end = 0; base < v.size(); base = end) {
                end = detail::word_end(v, base);
                bool first = true;
                for (size_t i = base; i < end;) {
                    auto [c, n] = utf8::decode(v, i);
                    bool cased = detail::is_cased(c);
                    detail::case_one(out, v, i, i + n, c,
                                     first && cased ? detail::Casing::title : detail::Casing::lower, where);
                    first = first && !cased;
                    i += n;
                }
            }
        });
    }
}

namespace sgcl::inline v1::txt {
    namespace {
        // The full folding of the code points, the loop of fold_case and of
        // equal_fold_full
        void fold_points(std::string_view v, detail::CodePoints& out) noexcept {
            for (size_t i = 0; i < v.size();) {
                auto [c, n] = utf8::decode(v, i);
                i += n;
                if (auto d = detail::full_of(c, detail::case_tables::FullFold)) {
                    detail::append(out, d);
                } else {
                    out.push_back(unicode::to_lower(c));
                }
            }
        }
    }

    string fold_case(const string& text) {
        if (utf8::all_ascii(text.as_string_view())) {
            return detail::ascii_cased<'A', 'Z', 32>(text);
        }
        return detail::cased_text(text, [](std::string_view v, detail::CodePoints& out) {
            fold_points(v, out);
        });
    }

    // fold_case(a) == fold_case(b) without the two strings: ASCII folds
    // A to Z alone, one byte to one byte, and any other text compares as
    // the code points fold_case would encode (encoding is one to one)
    bool equal_fold_full(string_view a, string_view b) noexcept {
        if (a == b) {
            return true;
        }
        if (utf8::all_ascii(a) && utf8::all_ascii(b)) {
            if (a.size() != b.size()) {
                return false;
            }
            for (size_t i = 0; i < a.size(); ++i) {
                const uint8_t x = uint8_t(a[i]), y = uint8_t(b[i]);
                if (uint8_t(x + (uint8_t(x - 'A') <= 'Z' - 'A' ? 32 : 0)) != uint8_t(y + (uint8_t(y - 'A') <= 'Z' - 'A' ? 32 : 0))) {
                    return false;
                }
            }
            return true;
        }
        detail::Lent<detail::CodePoints> x;
        detail::Lent<detail::CodePoints> y;
        fold_points(a, *x);
        fold_points(b, *y);
        return *x == *y;
    }
}
