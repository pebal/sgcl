//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/txt/message_format.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/core/dynamic_array.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/txt/locale.h>
#include <sgcl/txt/message_format.h>
#include <sgcl/txt/number.h>
#include <sgcl/txt/plural.h>
#include <sgcl/txt/stencil.h>
#include <src/txt/detail/string_out.h>   // StringOut: the message straight into its string
#include <sgcl/core/detail/keyed_hash.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/small_vector.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace sgcl::inline v1::txt {
    namespace detail {
        // The compiled message: its lists in managed memory, as the state
        // that holds them (DESIGN 886), so that a message let go of keeps
        // nothing the collector's trigger does not count (a date pattern
        // too, a custom one as long as the message's text: review D7)
        struct MessageData {
            locale where;
            string pattern;
            vector<char> text;
            vector<MfNode> nodes;
            vector<MfCase> cases;
            vector<MfNumber> numbers;
            vector<string> dates;
            dynamic_array<string> names;     // the names of the arguments, for value::find
            uint32_t first = 0, count = 0;   // the message's own nodes
            number_format plain;             // the locale's decimal format: {n}, #
            number_format operands;          // the plain digits a plural rule reads (root, no grouping)
        };

        struct MessageReader {
            std::string_view s;
            const locale& l;
            MessageData& d;
            // each distinct argument name once (close-txt T14: a std::string,
            // a copy in the text and a managed string an occurrence): a view
            // of its first occurrence in the pattern and the node fields a
            // later occurrence takes (offset and size in the text), under
            // the keyed hash (the pattern chooses them)
            struct Name {
                uint32_t index, a, b;
            };
            std::vector<std::string_view> names;
            std::unordered_map<std::string_view, Name, sgcl::detail::KeyedHash, std::equal_to<>> name_index;
            size_t at = 0;
            size_t fail_at = 0;
            const char* fail = nullptr;

            static constexpr int MaxDepth = 64;

            bool error(size_t where, const char* why) noexcept;

            void skip_white() noexcept;

            // an identifier: no white space, no syntax
            std::string_view identifier() noexcept;

            uint32_t add_text(std::string_view t) {
                uint32_t off = uint32_t(d.text.size());
                d.text.insert(d.text.end(), t.begin(), t.end());
                return off;
            }

            // literal text run into out, with the apostrophe rules
            void literal(std::string& out, char c) {
                out.push_back(c);
            }

            void flush(std::vector<MfNode>& nodes, std::string& run);

            // A message up to its closing brace (depth > 0) or the end; its
            // nodes appended after those of the messages inside it
            bool message(uint32_t& first, uint32_t& count, int depth, uint8_t parent);

            // {name}, {name, type}, {name, type, style}; at is past the brace
            bool argument(MfNode& n, size_t open, int depth);

            // the style without the white space at its ends: what a
            // keyword or a skeleton is matched in (a pattern keeps it all,
            // its blanks being text, as ICU keeps them)
            static std::string_view trimmed(std::string_view t) noexcept;

            bool number_style(MfNode& n, std::string_view raw, size_t where);

            bool date_style(MfNode& n, std::string_view raw, bool time, size_t where);

            // the cases of a plural, selectordinal or select, up to the
            // argument's closing brace
            bool cases(MfNode& n, int depth);

            // [+-]digits[.digits]: ICU's numbers of offset: and =
            bool read_number(double& out) noexcept;
        };

        // Writing
        //----------------------------------------------------------------
        struct MessageWriter {
            const MessageData& d;
            StringOut& out;   // the message straight into its string (DESIGN 1028)
            // a number or a date as number_format and the dates' hook write
            // them (into a std::string), then appended: a short scratch,
            // reused for every piece of the message
            std::string piece = {};

            void number(const number_format& f, const cldr::Decimal& x) {
                piece.clear();
                cldr::NumberAccess::append(f, x, piece);
                out.append(piece);
            }

            // the number a value holds: as decimal digits; false when none
            static bool decimal_of(const value& v, cldr::Decimal& x, double& as_double) noexcept {
                if (const long long* i = ValueReach::integer_of(v)) {
                    x = cldr::decimal_of_integer(*i);
                    as_double = double(*i);
                    return true;
                }
                if (const double* r = ValueReach::real_of(v)) {
                    x = cldr::decimal_of_double(*r);
                    as_double = *r;
                    return true;
                }
                if (const string* t = v.text()) {
                    if (cldr::decimal_of_text(t->as_string_view(), x)) {
                        as_double = cldr::double_of_text(t->as_string_view());
                        return true;
                    }
                }
                return false;
            }

            void put_value_text(const value& v) {
                string t = v.to_string();
                out.append(t.as_string_view());
            }

            void put_missing(const MfNode& n) {
                out.push_back('{');
                out.append(d.text.data() + n.a, n.b);
                out.push_back('}');
            }

            const value* find(const MfNode& n, const value& args) const noexcept {
                if (n.number >= 0 && args.kind() == value_kind::list) {
                    return args.at(size_t(n.number));
                }
                return args.find(d.names[n.name]);
            }

            void put_number(const MfNumber& f, cldr::Decimal x) {
                if (x.nan || x.infinite || !f.own) {
                    if (f.scale && !x.zero()) {
                        x.point += f.scale;
                    }
                    number(f.format, x);
                    return;
                }
                bool negative = x.negative;
                x.negative = false;
                if (f.scale && !x.zero()) {
                    x.point += f.scale;
                }
                // a negative number is written with the negative pattern,
                // or the minus sign in front of the positive one
                const std::string& pre = negative && f.own_negative ? f.negative_prefix : f.prefix;
                const std::string& suf = negative && f.own_negative ? f.negative_suffix : f.suffix;
                if (negative && !f.own_negative) {
                    out.append(cldr::NumberAccess::symbol(f.format, cldr::SysMinus));
                }
                put_affix(f, pre, true);
                if (f.scientific) {
                    put_scientific(f, x);
                } else {
                    number(f.format, x);
                }
                put_affix(f, suf, false);
            }

            // the mantissa and the exponent of a pattern's own, as
            // DecimalFormat writes them
            void put_scientific(const MfNumber& f, cldr::Decimal x) {
                int exponent = 0, min_shown = f.min_frac, int_digits = f.min_int < 1 ? 1 : f.min_int;
                bool grouped = f.max_int > f.min_int && f.max_int > 1;
                if (!x.zero()) {
                    if (grouped) {
                        mf_round(x, f.min_int + f.max_frac);
                        exponent = mf_floor_div(x.point - 1, f.max_int) * f.max_int;
                        int shown = x.point - exponent;
                        min_shown = f.min_int + f.min_frac - shown;
                        int_digits = 1;
                    } else {
                        mf_round(x, int_digits + f.max_frac);
                        exponent = x.point - int_digits;
                    }
                    x.point -= exponent;
                }
                number_format m(d.where, {.min_integer = int_digits, .min_fraction = min_shown < 0 ? 0 : min_shown,
                                          .max_fraction = 100, .grouping = false, .sign = sign_display::never});
                number(m, x);
                out.append(cldr::NumberAccess::symbol(f.format, cldr::SysExponential));
                if (exponent < 0) {
                    out.append(cldr::NumberAccess::symbol(f.format, cldr::SysMinus));
                    exponent = -exponent;
                } else if (f.exponent_plus) {
                    out.append(cldr::NumberAccess::symbol(f.format, cldr::SysPlus));
                }
                number_format e(d.where, {.min_integer = f.exponent_digits, .grouping = false});
                number(e, cldr::decimal_of_integer(int64_t(exponent)));
            }

            void put_affix(const MfNumber& f, const std::string& a, bool prefix) {
                for (size_t i = 0; i < a.size(); ++i) {
                    char c = a[i];
                    switch (c) {
                        case '\x01': out.append(cldr::NumberAccess::symbol(f.format, cldr::SysMinus)); break;
                        case '\x02': out.append(cldr::NumberAccess::symbol(f.format, cldr::SysPlus)); break;
                        case '\x03': out.append(cldr::NumberAccess::symbol(f.format, cldr::SysPercent)); break;
                        case '\x04': out.append(cldr::NumberAccess::symbol(f.format, cldr::SysPerMille)); break;
                        case '\x05':
                            piece.clear();
                            cldr::NumberAccess::currency_symbol(f.symbols, piece, prefix && i + 1 == a.size(),
                                                                !prefix && i == 0);
                            out.append(piece);
                            break;
                        default: out.push_back(c);
                    }
                }
            }

            // the plural category of a number minus the offset, read from
            // its digits as the locale's default format leaves them
            plural category(const cldr::Decimal& x, bool ordinal) const {
                std::string digits;
                cldr::NumberAccess::append(d.operands, x, digits);
                auto o = cldr::operands_of(std::string_view(digits));
                return ordinal ? cldr::ordinal(o, d.where) : cldr::cardinal(o, d.where);
            }

            static cldr::Decimal minus(const cldr::Decimal& x, double as_double, double offset) noexcept {
                if (offset == 0) {
                    return x;
                }
                return cldr::decimal_of_double(as_double - offset);
            }

            // A case of a select or a plural being written: where its nodes
            // go on, where they end, and the number its # stands for (an
            // index into `pounds`, -1 none). Trivial, every field given where
            // one is made, so the stack's inline room is not zeroed per call
            struct Resume {
                uint32_t at, end;
                int32_t pound;
            };

            // The message's nodes in order, a chosen case written in place
            // and the nodes after it taken up again: a loop over a stack of
            // the cases open (DESIGN 549, 1212), 64 of them at most (the
            // reader's MaxDepth, held here again), where a call a case took
            // some 1.1 KB of the stack a level, 70 KB at 64 levels in
            // Release, its two numbers on its frame. A plural's number
            // lives in `pounds` while its case is written
            void write(uint32_t first, uint32_t count, const value& args) {
                sgcl::detail::SmallVector<Resume, 8> open;
                sgcl::detail::SmallVector<cldr::Decimal, 2> pounds;   // two plurals' numbers inline, a block past them
                Resume r{first, first + count, -1};
                for (;;) {
                    if (r.at == r.end) {
                        if (open.empty()) {
                            return;
                        }
                        if (r.pound >= 0 && size_t(r.pound) + 1 == pounds.size()
                            && open[open.size() - 1].pound != r.pound) {
                            pounds.resize(pounds.size() - 1);   // the number of the plural whose case ended
                        }
                        r = open[open.size() - 1];
                        open.resize(open.size() - 1);
                        continue;
                    }
                    const MfNode& n = d.nodes[r.at++];
                    // text and # are most of a message's nodes: written here,
                    // without the call an argument takes
                    if (n.op == MfText) {
                        out.append(d.text.data() + n.a, n.b);
                        continue;
                    }
                    const cldr::Decimal* pound = r.pound >= 0 ? &pounds[size_t(r.pound)] : nullptr;
                    if (n.op == MfPound) {
                        if (pound) {
                            number(d.plain, *pound);
                        } else {
                            out.push_back('#');
                        }
                        continue;
                    }
                    uint32_t from = 0, size = 0;
                    int32_t inner = -1;
                    if (!write_node(n, args, pound, open.size() < 64, pounds, from, size, inner)) {
                        continue;
                    }
                    open.push_back(r);
                    r = Resume{from, from + size, inner};
                }
            }

            // One argument written (text and # are written by the loop);
            // true where it is a select or a plural whose chosen case is to
            // be written next (where `deeper` lets one more level be),
            // [from, from + size): its # the number pushed onto `pounds`
            // (inner, its index) or, for a select, the one around it. Called
            // once in write's loop, per argument: forced inline, as the
            // old writer had it in its own body
            SGCL_INLINE_HOT bool write_node(const MfNode& n, const value& args, const cldr::Decimal* pound, bool deeper,
                            sgcl::detail::SmallVector<cldr::Decimal, 2>& pounds, uint32_t& from, uint32_t& size, int32_t& inner) {
                const value* v = find(n, args);
                if (!v) {
                    put_missing(n);
                    return false;
                }
                cldr::Decimal x;
                double as_double = 0;
                switch (n.type) {
                    case MtNone:
                        if (v->kind() == value_kind::integer || v->kind() == value_kind::real) {
                            decimal_of(*v, x, as_double);
                            number(d.plain, x);
                        } else {
                            put_value_text(*v);
                        }
                        break;
                    case MtNumber:
                        if (decimal_of(*v, x, as_double)) {
                            put_number(d.numbers[n.first], x);
                        } else {
                            put_value_text(*v);
                        }
                        break;
                    case MtDate:
                    case MtTime: {
                        const MessageDates* dates = message_dates().load(std::memory_order_acquire);
                        bool written = false;
                        if (dates && !d.dates[n.first].empty()) {
                            piece.clear();
                            written = dates->write(piece, *v, d.where, d.dates[n.first].as_string_view());
                            out.append(piece);
                        }
                        if (!written) {
                            put_value_text(*v);
                        }
                        break;
                    }
                    case MtSelect: {
                        string key = v->to_string();
                        const MfCase* chosen = nullptr;
                        const MfCase* other = nullptr;
                        for (uint32_t c = n.first; c < n.first + n.count; ++c) {
                            const MfCase& k = d.cases[c];
                            std::string_view kw(d.text.data() + k.key, k.key_size);
                            if (!chosen && kw == key.as_string_view()) {
                                chosen = &k;
                            }
                            if (!other && kw == "other") {
                                other = &k;
                            }
                        }
                        if (!chosen) {
                            chosen = other;
                        }
                        if (chosen && deeper) {
                            from = chosen->first;
                            size = chosen->count;
                            inner = pound ? int32_t(pound - pounds.data()) : -1;
                            return true;
                        }
                        break;
                    }
                    default: {   // plural, selectordinal
                        bool number = decimal_of(*v, x, as_double);
                        const MfCase* chosen = nullptr;
                        const MfCase* other = nullptr;
                        cldr::Decimal shifted;
                        const char* keyword = "other";
                        if (number) {
                            shifted = minus(x, as_double, n.offset);
                            // an infinity and NaN are other, as ICU has them
                            // (their text, ∞ or NaN, would read as 0)
                            if (!x.nan && !x.infinite && !shifted.nan && !shifted.infinite) {
                                keyword = plural_name(category(shifted, n.type == MtOrdinal));
                            }
                        }
                        for (uint32_t c = n.first; c < n.first + n.count; ++c) {
                            const MfCase& k = d.cases[c];
                            if (k.exact) {
                                if (number && !chosen && k.value == as_double) {
                                    chosen = &k;
                                }
                                continue;
                            }
                            std::string_view kw(d.text.data() + k.key, k.key_size);
                            if (kw == "other" && !other) {
                                other = &k;
                            }
                        }
                        if (!chosen) {
                            for (uint32_t c = n.first; c < n.first + n.count && !chosen; ++c) {
                                const MfCase& k = d.cases[c];
                                std::string_view kw(d.text.data() + k.key, k.key_size);
                                if (!k.exact && kw == keyword) {
                                    chosen = &k;
                                }
                            }
                        }
                        if (!chosen) {
                            chosen = other;
                        }
                        if (chosen && deeper) {
                            from = chosen->first;
                            size = chosen->count;
                            inner = -1;
                            if (number) {
                                pounds.push_back(shifted);
                                inner = int32_t(pounds.size() - 1);
                            }
                            return true;
                        }
                        break;
                    }
                }
                return false;
            }

            static const char* plural_name(plural p) noexcept {
                switch (p) {
                    case plural::zero: return "zero";
                    case plural::one: return "one";
                    case plural::two: return "two";
                    case plural::few: return "few";
                    case plural::many: return "many";
                    default: return "other";
                }
            }
        };
    }
}
