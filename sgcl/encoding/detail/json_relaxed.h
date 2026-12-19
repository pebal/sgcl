//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/encoding/error.h>
#include <sgcl/core/vector.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

// The relaxed readings of JSON a json::options asks for — comments and
// trailing commas (JSONC, as VS Code and tsconfig write it) and JSON5 1.0.0
// whole — as a translation of the text to strict JSON, which the strict
// parsers then read as they read any other: their good path is not touched,
// and a text without these options costs nothing more.
//
// Comments and trailing commas alone are translated byte for byte (a comment
// and a comma before ']' or '}' become spaces, every line break kept), so
// each offset, line and column the strict parser gives is the text's own.
// JSON5 changes lengths ('a' to "a", a key to a quoted key, 0x1F to 31, .5 to
// 0.5, \x41 to A, a line continuation dropped): the offset map takes an
// offset of the translation back to the text, whose own lines and columns
// the error then gets.
//
// Infinity becomes 1e400 and -Infinity -1e400: in JSON5, which has
// JavaScript's numbers, a literal past a double's range is Infinity, and the
// strict parsers read it so when json5 is asked. NaN, which no literal of
// JSON stands for, becomes Json5NaN, a literal past the range they read as
// NaN.
namespace sgcl::inline v1::encoding::detail {
    // What a relaxed reading takes
    struct JsonRelaxedMode {
        bool comments = false;
        bool trailing_commas = false;
        bool json5 = false;

        SGCL_INLINE_HOT bool any() const noexcept {
            return comments | trailing_commas | json5;
        }
    };

    // The literal NaN is written as: past a double's range like 1e400, which
    // is Infinity, and no number a JSON5 text would hold
    inline constexpr std::string_view Json5NaN = "1e99999999999999999999";

    // A number past a double's range in a JSON5 text: Infinity, or NaN for
    // the literal NaN became
    SGCL_API double json5_out_of_range(std::string_view literal) noexcept;

    // The offsets of a translation back to its text: (offset in the
    // translation, offset in the text) where the difference of the two
    // changes, in order. Managed: a JSONC or JSON5 reader keeps it, with
    // the translation, in a state the collector takes (RULES 3.2), 16 bytes
    // a point, a point a comment or a JSON5 change of length
    struct JsonOffsetMap {
        sgcl::vector<pair<uint64_t, uint64_t>> points;

        SGCL_API uint64_t to_text(uint64_t at) const noexcept;
    };

    // The bytes of a run the translation copies as they are: 1 white space,
    // 2 a byte of a value or a key, significant; 0 one it looks at. JSONC
    // looks at the structure, the strings and '/'; JSON5 at all but the
    // white space of JSON
    struct RelaxedClasses {
        uint8_t jsonc[256] = {};
        uint8_t json5[256] = {};

        constexpr RelaxedClasses() noexcept {
            for (int c = 0; c < 256; ++c) {
                jsonc[c] = 2;
            }
            for (char c : std::string_view("/,[]{}:\"")) {
                jsonc[uint8_t(c)] = 0;
            }
            for (char c : std::string_view(" \t\n\r")) {
                jsonc[uint8_t(c)] = 1;
                json5[uint8_t(c)] = 1;
            }
        }
    };

    inline constexpr RelaxedClasses RelaxedClass{};

    class JsonRelaxer {
    public:
        JsonRelaxer(std::string_view in, const JsonRelaxedMode& mode, std::string& out, JsonOffsetMap& map) noexcept
        : _in(in), _mode(mode), _out(out), _map(map) {
        }

        // The translation into out; false with the error at its place in
        // the text
        SGCL_API bool run(error& failed);

    private:
        static constexpr size_t npos = size_t(-1);

        // Comments and trailing commas alone: the text copied once and the
        // bytes of its comments and its trailing commas made spaces in
        // place, the walk writing nothing else
        SGCL_API bool _jsonc(error& failed);

        // Something significant came: a comma waiting is no trailing one
        SGCL_INLINE_HOT void _significant() noexcept {
            _comma = npos;
            _prev = 0;
        }

        // A point of the map where the lengths of the two drifted apart
        SGCL_API void _sync();

        SGCL_API bool _fail(error& failed, errc code, size_t at, const std::string& words);

        // A JSON string copied as it is (JSONC alone: no JSON5 to read in
        // it); false at an unclosed one, which the strict parser reports
        bool _string() {
            const size_t n = _in.size();
            size_t j = _i + 1;
            for (;;) {
                const void* q = j < n ? std::memchr(_in.data() + j, '"', n - j) : nullptr;
                if (!q) {
                    return false;
                }
                const size_t at = size_t(static_cast<const char*>(q) - _in.data());
                size_t backslashes = 0;
                while (at - backslashes > _i + 1 && _in[at - backslashes - 1] == '\\') {
                    ++backslashes;
                }
                j = at + 1;
                if (backslashes % 2 == 0) {
                    break;
                }
            }
            _out.append(_in.data() + _i, j - _i);
            _i = j;
            return true;
        }

        // The rest of the text as it is, for the strict parser to refuse
        bool _rest() {
            _out.append(_in.substr(_i));
            _i = _in.size();
            return true;
        }

        // A comment, replaced by spaces, its line breaks kept: // to the end
        // of the line (its break is the next white space), /* to */
        SGCL_API bool _comment(error& failed);

        // U+2028 and U+2029 at i
        bool _line_separator(size_t i) const noexcept {
            return i + 2 < _in.size() && uint8_t(_in[i]) == 0xE2 && uint8_t(_in[i + 1]) == 0x80 && (uint8_t(_in[i + 2]) == 0xA8 || uint8_t(_in[i + 2]) == 0xA9);
        }

        // The code point at i and its length (0 for invalid UTF-8)
        SGCL_API char32_t _point(size_t i, int& len) const noexcept;

        // JSON5's white space past JSON's: VT, FF, NBSP, BOM, the line and
        // paragraph separators and the spaces of Zs, as as many spaces
        SGCL_API bool _json5_space(error&);

        static bool _hex(char c) noexcept {
            return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
        }

        SGCL_API void _escape_point(uint32_t u);

        // A string of JSON5, in single or double quotes, written as JSON:
        // its escapes those of JSON (\v, \0, \xHH as \u00HH; \' and any other
        // character escaped as the character), a line continuation dropped,
        // a control character escaped
        SGCL_API bool _string5(error& failed);

        // A code point an identifier holds: first, $, _ and ID_Start; after
        // it, ID_Continue, ZWNJ and ZWJ too
        SGCL_API static bool _identifier_point(char32_t u, bool first) noexcept;

        // A key that is an identifier of ECMAScript 5.1, quoted: $, _, the
        // letters of ID_Start, then ID_Continue, ZWNJ and ZWJ; \uXXXX of
        // such a character kept as it is (JSON reads it), of any other
        // (a space, a quote, a surrogate) not an identifier's. False when
        // there is none at i
        SGCL_API bool _identifier_key();

        // A number of JSON5 as JSON: + dropped, hexadecimal as decimal, a
        // point without digits on a side given a 0, Infinity as 1e400, NaN
        // as Json5NaN. What is not JSON5 is copied for the strict parser
        SGCL_API bool _number(error& failed);

        std::string_view _in;
        JsonRelaxedMode _mode;
        std::string& _out;
        JsonOffsetMap& _map;
        size_t _i = 0;
        int64_t _delta = 0;
        size_t _comma = npos;          // where a comma waiting to be told trailing or not is, in out
        std::vector<char> _stack;      // '{' and '[' open
        bool _expect_key = false;      // the next thing is an object's key
        char _prev = 0;                // ',', '[' or '{' when that was the last significant character
    };

    // A text translated by the mode: the translation, the map, and the
    // first error at its place in the text
    SGCL_API bool json_relax(std::string_view in, const JsonRelaxedMode& mode, std::string& out, JsonOffsetMap& map, error& failed);

    // An error of the strict parser over a translation, at its place in the
    // text: its offset taken back by the map, its line and column counted
    // in the text
    SGCL_API error json_relaxed_error(error e, const JsonOffsetMap& map, string_view text) noexcept;
}
