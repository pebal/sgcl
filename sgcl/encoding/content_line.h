//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/encoding/error.h>
#include <sgcl/encoding/recurrence.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/time/date.h>
#include <sgcl/time/datetime.h>
#include <sgcl/time/zone.h>

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

namespace sgcl::inline v1::encoding {
    namespace detail {
        struct ContentLineData;
        struct ContentLineAccess;
    }

    // One content line of iCalendar (RFC 5545 §3.1) and vCard (RFC 6350
    // §3.3): a name, its parameters and a value, NAME;PARAM=a,b:value, and in
    // a vCard a group before the name (item1.EMAIL). Immutable, one word
    // shared by copying; what icalendar::property and vcard::property name.
    // The value is kept as written: text() reads its escapes, the as_*
    // functions its other types.
    class content_line {
    public:
        using error = encoding::error;

        // A parameter: its name, upper-cased, and its values (a list
        // separated by commas, quotes taken off, RFC 6868's ^n ^^ ^' read)
        struct parameter {
            string name;
            vector<string> values;
        };

        // No name, no value
        SGCL_API content_line() noexcept;

        // The value as it is written in a file: escapes kept (a TEXT made
        // of any characters goes through text()). The name is read (kept
        // upper-cased), the value kept as it is
        SGCL_API content_line(string_view name, const string& value) noexcept;
        SGCL_API content_line(string_view name, const vector<parameter>& params, const string& value) noexcept;

        // A line of a TEXT value: the text with \ ; , and line breaks escaped
        static content_line text(string_view name, string_view text) noexcept;

        // One line, unfolded: [group.]NAME[;PARAM=...]:value
        SGCL_API static expected<content_line, error> parse(string_view line) noexcept;

        string group() const noexcept;
        string name() const noexcept;
        string value() const noexcept;
        slice<const parameter> params() const noexcept;

        // A parameter's first value (its name in any case)
        SGCL_API optional<string> param(string_view name) const noexcept;
        // No key of a null pointer: a view takes one (C++20) and reads address 0;
        // each lookup by a text below refuses it beside its view form
        optional<string> param(std::same_as<std::nullptr_t> auto) const = delete;
        SGCL_API string param(string_view name, const string& fallback) const noexcept;
        string param(std::same_as<std::nullptr_t> auto, const string&) const = delete;

        // New lines: the parameter set to one value (in its place or at the
        // end), the group set
        SGCL_API content_line with_param(string_view name, const string& value) const noexcept;
        SGCL_API content_line with_group(const string& group) const noexcept;

        // The value as TEXT: \n and \N a line break, \\ \; \, the character
        // (a backslash before another character dropped)
        string text() const noexcept;
        // A list of TEXT: split at the commas no backslash escapes
        vector<string> list() const noexcept;
        // A structured value (N, ADR, REQUEST-STATUS): split at the
        // semicolons no backslash escapes, each read as TEXT
        vector<string> components() const noexcept;

        SGCL_API optional<int64_t> as_int() const noexcept;
        SGCL_API optional<bool> as_bool() const noexcept;          // TRUE or FALSE, any case
        // A DATE (19970714), or the date of a DATE-TIME as written
        SGCL_API optional<time::date> as_date() const noexcept;
        // A DATE-TIME in UTC (a Z), or of a TZID the system knows (an IANA
        // name); nullopt for a floating one, a DATE, or another TZID (a
        // calendar's own VTIMEZONE: icalendar::datetime_of reads it)
        SGCL_API optional<time::datetime> as_datetime() const noexcept;
        // The same, a floating DATE-TIME as that clock in the zone given
        SGCL_API optional<time::datetime> as_datetime(const time::zone& floating) const noexcept;
        // A DURATION (P1W, -PT15M, P1DT2H)
        optional<duration> as_duration() const noexcept;
        // A UTC-OFFSET (+0530, -080000)
        optional<duration> as_utc_offset() const noexcept;
        // An RRULE's value
        SGCL_API optional<recurrence> as_recurrence() const noexcept;

        // The line as a file holds it: folded at 75 octets (never inside a
        // UTF-8 sequence), each part ended by CRLF; a parameter value with
        // ':', ';' or ',' in quotes, a line break, '^' and '"' as RFC
        // 6868's escapes. invalid_argument for a name that is none
        SGCL_API string to_string() const;

        // The same group, name, parameters and value (names in any case)
        friend bool operator==(const content_line& a, const content_line& b) noexcept;

    private:
        friend struct detail::ContentLineAccess;

        // over its state, made by a parse (the default constructor makes an
        // empty one, which a parse would only drop)
        SGCL_INLINE_HOT explicit content_line(tracked_ptr<const detail::ContentLineData> d) noexcept
        : _data(std::move(d)) {
        }

        tracked_ptr<const detail::ContentLineData> _data;

        const detail::ContentLineData& _d() const noexcept;
    };

    namespace detail {
        struct ContentLineData {
            string group;
            string name;
            // the parse's vector's buffer taken over, the elements dying
            // with it (detail::VectorRelease, DESIGN 1069): a slice params()
            // gave outlives the line; a new line of the same parameters
            // shares them
            slice<const content_line::parameter> params;
            string value;
        };

        SGCL_INLINE_HOT bool cl_name_char(char c) noexcept {
            return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-';
        }

        SGCL_API std::string cl_upper(std::string_view s);

        SGCL_API bool cl_valid_name(std::string_view s) noexcept;

        // A character a value may hold: any but the controls (tab allowed)
        SGCL_INLINE_HOT bool cl_value_char(unsigned char c) noexcept {
            return c >= 0x20 ? c != 0x7F : c == '\t';
        }

        struct ContentLineAccess {
            SGCL_API static content_line make(string group, string name, vector<content_line::parameter> params, string value) noexcept;
            SGCL_API static content_line make(string group, string name, slice<const content_line::parameter> params, string value) noexcept;

            static const ContentLineData& data(const content_line& l) noexcept {
                return l._d();
            }
        };

        // One unfolded line at text[0..): its parts, or the place and why
        // not. vcard: a group before the name, and vCard 3.0's parameter
        // without '=' (TEL;HOME:) a TYPE
        struct ContentLineParse {
            size_t error_at = 0;
            const char* why = nullptr;
            errc code = errc::syntax;
        };

        // The names of a text's lines and parameters, each made once: a
        // name met again (X-A on every line, TYPE on every parameter) is
        // the string made the first time, no allocation for it (a small
        // cache by the name's hash, as the XML scanner keeps its names)
        struct ClNames {
            static constexpr size_t Size = 64;
            string slots[Size];

            // The string of the name (in capitals already)
            SGCL_API string of(std::string_view upper);
        };

        SGCL_API bool cl_parse(std::string_view s, bool vcard, string& group, string& name, vector<content_line::parameter>& params, string& value,
                             ContentLineParse& e, ClNames* names = nullptr) noexcept;

        // TEXT's escapes read
        SGCL_API std::string cl_unescape(std::string_view s);

        SGCL_API std::string cl_escape(std::string_view s);

        // Split at the separators no backslash escapes, each unescaped
        SGCL_API vector<string> cl_split(std::string_view s, char sep);

        // RFC 5545's DURATION: [+-]P(nW | nD[T..] | T..), T: nH[nM[nS]] | nM[nS] | nS
        SGCL_API optional<duration> cl_duration(std::string_view s) noexcept;

        SGCL_API optional<duration> cl_utc_offset(std::string_view s) noexcept;

        // A wall clock in a zone of sgcl::time, RFC 5545 §3.3.5's way
        SGCL_API time::datetime cl_at(int64_t wall, const time::zone& z) noexcept;

        // Whether a wall clock is inside time::datetime's years
        SGCL_INLINE_HOT bool cl_in_range(int64_t wall) noexcept {
            return wall > INT64_MIN / 1000000000 + 2 * 86400 && wall < INT64_MAX / 1000000000 - 2 * 86400;
        }

        // Folding of RFC 5545 §3.1: at most 75 octets a physical line, a
        // continuation starting with a space, never inside a UTF-8 sequence
        SGCL_API void cl_fold(std::string_view line, std::string& out);
    }

    inline content_line content_line::text(string_view name, string_view text) noexcept {
        return content_line(name, string(detail::cl_escape(text)));
    }

    // rules-lint: ok never empty: every constructor makes the state, the default one in src/encoding/content_line.cpp, and a move copies the word (H3 cannot see that body)
    inline const detail::ContentLineData& content_line::_d() const noexcept {
        return *_data;
    }

    inline string content_line::group() const noexcept {
        return _d().group;
    }

    inline string content_line::name() const noexcept {
        return _d().name;
    }

    inline string content_line::value() const noexcept {
        return _d().value;
    }

    inline slice<const content_line::parameter> content_line::params() const noexcept {
        return _d().params;   // the buffer's: the parameters live as long as the slice
    }

    inline string content_line::text() const noexcept {
        return string(detail::cl_unescape(_d().value.as_string_view()));
    }

    inline vector<string> content_line::list() const noexcept {
        return detail::cl_split(_d().value.as_string_view(), ',');
    }

    inline vector<string> content_line::components() const noexcept {
        return detail::cl_split(_d().value.as_string_view(), ';');
    }

    inline optional<duration> content_line::as_duration() const noexcept {
        return detail::cl_duration(_d().value.as_string_view());
    }

    inline optional<duration> content_line::as_utc_offset() const noexcept {
        return detail::cl_utc_offset(_d().value.as_string_view());
    }

    SGCL_API bool operator==(const content_line& a, const content_line& b) noexcept;

}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::encoding::content_line) == 8);
    static_assert(alignof(sgcl::encoding::content_line) == 8);
}
#endif
// ABI layout end
