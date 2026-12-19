//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/encoding/detail/constraints.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/value_ops.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/root_ptr.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/txt/regex.h>

#include <sgcl/encoding/detail/constraints.h>
#include <src/encoding/detail/kept_way.h>
#include <charconv>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <utility>

namespace sgcl::inline v1::encoding::detail {
    namespace {
        // The thread's compiled patterns, sorted by their text in char_traits
        // order and found by a binary search (RULES section 5), the last one
        // found asked first (a field checked record after record)
        struct ConstraintPattern {
            string text;
            optional<txt::regex> compiled;   // none: the pattern does not compile (no value matches it)
            uint64_t used = 0;               // the thread's count of lookups at its last use
        };

        struct ConstraintPatterns {
            vector<ConstraintPattern> entries;   // sorted by text
            uint64_t clock = 0;
            size_t last = 0;                     // the entry found last
        };

        // Whether an entry's text is the pattern, read to its NUL without
        // measuring it first
        bool same_text(std::string_view text, const char* pattern) noexcept {
            return std::strncmp(pattern, text.data(), text.size()) == 0 && pattern[text.size()] == 0;
        }

        ConstraintPatterns& pattern_table() noexcept {
            static thread_local optional<root_ptr<ConstraintPatterns>> table;
            if (!table) {
                table.emplace(make_tracked<ConstraintPatterns>());
            }
            return **table;
        }
    }

    const optional<txt::regex>& constraint_pattern(const char* pattern) noexcept {
        ConstraintPatterns& t = pattern_table();
        auto& es = t.entries;
        ++t.clock;
        if (t.last < es.size() && same_text(es[t.last].text.as_string_view(), pattern)) {
            es[t.last].used = t.clock;
            return es[t.last].compiled;
        }
        const std::string_view key(pattern);
        size_t lo = 0;
        size_t hi = es.size();
        while (lo < hi) {
            const size_t mid = lo + (hi - lo) / 2;
            if (es[mid].text.as_string_view() < key) {
                lo = mid + 1;
            } else {
                hi = mid;
            }
        }
        if (lo < es.size() && es[lo].text.as_string_view() == key) {
            es[lo].used = t.clock;
            t.last = lo;
            return es[lo].compiled;
        }
        const string text(key);   // one string: the regex compiled from it, the entry keeping it
        auto r = txt::regex::compile(text);
        ConstraintPattern e{text, r ? optional<txt::regex>(std::move(*r)) : nullopt, t.clock};
        if (es.size() == ConstraintPatternsCap) {
            // the one used least recently leaves; the place of the new one
            // shifts by one where it stood after it
            size_t old = 0;
            for (size_t i = 1; i < es.size(); ++i) {
                if (es[i].used < es[old].used) {
                    old = i;
                }
            }
            es.erase(es.begin() + ptrdiff_t(old));
            if (old < lo) {
                --lo;
            }
        }
        es.insert(es.begin() + ptrdiff_t(lo), std::move(e));
        t.last = lo;
        return es[lo].compiled;
    }

    size_t constraint_patterns_held() noexcept {
        return pattern_table().entries.size();
    }

    // Whether an enumeration's type is unsigned: its set_int refuses -1
    // (core's table keeps no sign; DESIGN 1565, round 4)
    static SGCL_NOINLINE bool constraint_enum_unsigned(const ValueOps* ops) noexcept {
        alignas(uint64_t) unsigned char scratch[sizeof(uint64_t)] = {};
        return !ops->set_int(scratch, -1);
    }

    bool constraint_holds(const MapperTable& t, const FieldConstraint& c, const void* p, const ValueOps* ops, std::string& why, bool& ran) {
        // an optional's or a pointer's value, a level at a time
        while (ops->kind == ValueKind::optional || ops->kind == ValueKind::pointer) {
            if (!ops->has_value(p)) {
                return true;
            }
            p = ops->value(p);
            ops = ops->inner();
        }
        switch (ops->kind) {
            case ValueKind::signed_integer:
            case ValueKind::unsigned_integer:
            case ValueKind::enumeration:
            case ValueKind::floating: {
                double v = ops->kind == ValueKind::floating ? ops->get_double(p)
                    : ops->kind == ValueKind::unsigned_integer ? double(ops->get_uint(p)) : double(ops->get_int(p));
                // an unsigned 64-bit enum's value of 2^63 or more, which
                // get_int gives negative, as the unsigned number it is (a
                // narrower unsigned type's is never negative; DESIGN 1565,
                // round 4)
                if (v < 0 && ops->kind == ValueKind::enumeration && ops->size == 8 && constraint_enum_unsigned(ops)) [[unlikely]] {
                    v = double(ops->get_uint(p));
                }
                if (c.has_min && !(v >= c.min)) {
                    why = "less than the minimum " + constraint_number(c.min);
                    return false;
                }
                if (c.has_max && !(v <= c.max)) {
                    why = "more than the maximum " + constraint_number(c.max);
                    return false;
                }
                return true;
            }
            case ValueKind::string:
            case ValueKind::text: {
                ran = ran || ops->kind == ValueKind::text;   // the type's own to_text
                const string s = ops->get_text(p);
                size_t points = 0;
                for (char ch : s.as_string_view()) {
                    points += (uint8_t(ch) & 0xC0) != 0x80;
                }
                if (points < c.min_length || points > c.max_length) {
                    why = "a length of " + std::to_string(points) + " outside " + std::to_string(c.min_length) + ".." + (c.max_length == SIZE_MAX ? std::string() : std::to_string(c.max_length));
                    return false;
                }
                if (c.pattern) {
                    const auto& re = constraint_pattern(c.pattern);
                    if (!re || !re->contains(s)) {
                        why = std::string("not matching the pattern ") + c.pattern;
                        return false;
                    }
                }
                if (!t.one_of(c).empty()) {
                    bool found = false;
                    for (const char* v : t.one_of(c)) {
                        found |= s.as_string_view() == v;
                    }
                    if (!found) {
                        why = "none of the values allowed";
                        return false;
                    }
                }
                return true;
            }
            case ValueKind::sequence:
            case ValueKind::fixed:
            case ValueKind::set:
            case ValueKind::map: {
                // a program's container's own count; a fixed array's is its
                // constant extent, the library's
                ran = ran || (ops->kind != ValueKind::fixed && container_class(ops) == ContainerClass::program);
                const size_t n = ops->count(p);
                if (n < c.min_length || n > c.max_length) {
                    why = std::to_string(n) + " elements, outside " + std::to_string(c.min_length) + ".." + (c.max_length == SIZE_MAX ? std::string() : std::to_string(c.max_length));
                    return false;
                }
                return true;
            }
            default:
                return true;
        }
    }
}

namespace sgcl::inline v1::encoding::detail {
    std::string constraint_number(double d) {
        char buf[40];
        auto r = std::to_chars(buf, buf + sizeof buf, d);
        return std::string(buf, size_t(r.ptr - buf));
    }
}
