//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/encoding/error.h>

#include <cctype>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <string>
#include <string_view>
#include <vector>

// The tokens of YAML 1.2 (YAML 1.2.2, chapters 6 to 9), from the characters:
// the indentation of the block styles turned into tokens that open and close
// the collections, the simple keys found where their ':' comes and the key
// token put back before them, the five scalar styles read into their content
// (folded, escaped, chomped), the properties and the directives. The parse
// (yaml.h) builds the nodes from the tokens.
namespace sgcl::inline v1::detail {}

namespace sgcl::inline v1::encoding::detail {
    using namespace sgcl::detail;

    enum class YamlTok : uint8_t {
        stream_start, stream_end, version_directive, tag_directive, document_start, document_end,
        block_sequence_start, block_mapping_start, block_end, flow_sequence_start, flow_sequence_end,
        flow_mapping_start, flow_mapping_end, block_entry, flow_entry, key, value, alias, anchor, tag, scalar
    };

    enum class YamlStyle : uint8_t { plain, single_quoted, double_quoted, literal, folded };

    struct YamlToken {
        YamlTok type = YamlTok::stream_start;
        YamlStyle style = YamlStyle::plain;
        size_t at = 0;            // where it starts in the text
        std::string value;        // a scalar's content, a name, a tag's handle, a directive's first part
        std::string suffix;       // a tag's suffix, a directive's second part
    };

    class YamlScanner {
    public:
        SGCL_API YamlScanner(std::string_view text) noexcept;

        // The next token, false with the error
        SGCL_API bool peek(const YamlToken*& t) noexcept;

        SGCL_API bool next(YamlToken& t) noexcept;

        const error& failure() const noexcept {
            return _error;
        }

    private:
        struct SimpleKey {
            bool possible = false;
            bool required = false;
            size_t token_number = 0;
            size_t at = 0;
            size_t line = 0;
            size_t column = 0;
        };

        const char* _p;
        size_t _n;
        size_t _at = 0;
        size_t _line = 0;
        size_t _line_start = 0;
        std::deque<YamlToken> _tokens;
        size_t _taken = 0;
        std::vector<long> _indents;
        long _indent = -1;
        size_t _flow_level = 0;
        bool _simple_key_allowed = true;
        std::vector<SimpleKey> _simple_keys;
        std::vector<size_t> _live;   // the levels whose key is possible, innermost last
        bool _started = false;
        bool _ended = false;
        bool _adjacent_value = false;   // after a quoted scalar or a flow end: ':' needs no space in flow
        error _error;
        bool _failed = false;

        SGCL_INLINE_HOT size_t _column() const noexcept {
            return _at - _line_start;
        }

        SGCL_INLINE_HOT char _c(size_t k = 0) const noexcept {
            return _at + k < _n ? _p[_at + k] : '\0';
        }

        SGCL_INLINE_HOT bool _eof(size_t k = 0) const noexcept {
            return _at + k >= _n;
        }

        SGCL_INLINE_HOT bool _is_break(size_t k = 0) const noexcept {
            char c = _c(k);
            return !_eof(k) && (c == '\n' || c == '\r');
        }

        SGCL_INLINE_HOT bool _is_space(size_t k = 0) const noexcept {
            char c = _c(k);
            return !_eof(k) && (c == ' ' || c == '\t');
        }

        SGCL_INLINE_HOT bool _is_blank_or_end(size_t k = 0) const noexcept {
            return _eof(k) || _is_space(k) || _is_break(k);
        }

        SGCL_INLINE_HOT static bool _flow_indicator(char c) noexcept {
            return c == ',' || c == '[' || c == ']' || c == '{' || c == '}';
        }

        SGCL_API bool _fail(errc code, size_t at, const char* text) noexcept;

        SGCL_API void _skip_break() noexcept;

        // Tokens enough that the one in front cannot get a key before it
        SGCL_API bool _more() noexcept;

        SGCL_API void _push(YamlTok type, size_t at);

        // The possible keys that can be no longer: on another line, or
        // past 1024 characters. Over the possible ones alone (_live), not
        // over a key a flow level: a document of n flow collections inside
        // one another, `{? {? {? ...`, looked at n keys for each token
        SGCL_API bool _stale_simple_keys() noexcept;

        // The key of the innermost level no longer possible: the last of
        // _live when it is (a key is saved at the innermost level alone,
        // and a level's key is removed before the level ends)
        SGCL_INLINE_HOT void _drop_back_key() noexcept {
            if (!_live.empty() && _live.back() == _simple_keys.size() - 1) {
                _live.pop_back();
            }
        }

        SGCL_API bool _save_simple_key() noexcept;

        SGCL_API bool _remove_simple_key() noexcept;

        // A collection opened at the column (the block styles): its token at
        // the place given, or at the end
        SGCL_API void _roll_indent(long column, YamlTok type, size_t at, long number);

        SGCL_API void _unroll_indent(long column);

        SGCL_API bool _scan_to_next_token() noexcept;

        bool _document_marker() const noexcept {
            return _column() == 0 && _n - _at >= 3 && ((_p[_at] == '-' && _p[_at + 1] == '-' && _p[_at + 2] == '-') || (_p[_at] == '.' && _p[_at + 1] == '.' && _p[_at + 2] == '.')) && _is_blank_or_end(3);
        }

        SGCL_API bool _fetch();

        SGCL_API bool _fetch_flow_start(YamlTok type);

        SGCL_API bool _fetch_flow_end(YamlTok type);

        SGCL_API bool _fetch_block_entry();

        SGCL_API bool _fetch_key();

        SGCL_API bool _fetch_value();

        SGCL_API bool _fetch_anchor(YamlTok type);

        static bool _uri_char(char c) noexcept {
            return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '%' || c == '#' || c == ';'
                || c == '/' || c == '?' || c == ':' || c == '@' || c == '&' || c == '=' || c == '+' || c == '$' || c == ',' || c == '_'
                || c == '.' || c == '!' || c == '~' || c == '*' || c == '\'' || c == '(' || c == ')' || c == '[' || c == ']';
        }

        static bool _word_char(char c) noexcept {
            return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-';
        }

        // %xx escapes of a tag's suffix decoded
        SGCL_API bool _uri(size_t from, size_t to, bool in_flow, std::string& out);

        SGCL_API bool _fetch_tag();

        SGCL_API bool _fetch_directive();

        // The scalars ---------------------------------------------------

        SGCL_API bool _fetch_plain();

        SGCL_API bool _hex_escape(size_t digits, std::string& out);

        SGCL_API bool _fetch_quoted(bool double_quoted);

        SGCL_API bool _fetch_block_scalar(bool folded);
    };
}
