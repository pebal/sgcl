//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/json_number.h>
#include <sgcl/encoding/detail/json_text.h>
#include <sgcl/encoding/detail/element_block.h>
#include <sgcl/encoding/detail/text_block.h>
#include <sgcl/encoding/error.h>
#include <sgcl/core/detail/os.h>

#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <string_view>
#include <utility>

namespace sgcl::inline v1::detail {}

namespace sgcl::inline v1::encoding::detail {
    using namespace sgcl::detail;
    // A compact text of one value, as JsonOut writes it with no indent and
    // no escape_html, laid out as JsonOut writes it with `indent` and
    // `escape_html`, its lines inside indented as at `base` levels: a
    // value written once, compact, and put into a text of another layout
    // (a hashed set's element, sorted by its compact text). Linear in the
    // text: written twice instead, an element holding such a set wrote it
    // twice at every level of the nesting (2^depth). Into the text itself,
    // whose growth weighs its limit: an indented element grows with the
    // square of its depth, and laid out aside it passed the limit unweighed
    // (gigabytes before the length_error); the layout stops with the text.
    SGCL_API void json_relayout(TextBlock& out, std::string_view t, size_t base, uint8_t indent, bool escape_html) noexcept;

    // The text of JSON as it is written, piece by piece: the punctuation,
    // the indentation and the commas follow from the structure, which is
    // checked as it goes (an end without a beginning, a key outside an
    // object, a value where a key belongs). A text with nothing to write
    // into but itself: json::to_string, stringify and json::writer (which
    // hands the text to its stream) are all this. The first mistake is
    // kept and the rest of the calls write nothing (the first of them gives
    // the levels back).
    //
    // The layout is Go's MarshalIndent with an empty prefix: compact has
    // no space at all; with an indent, every element and member on a line
    // of its own, indented by its depth, ": " after a key, and an empty
    // array or object as [] and {}.
    class JsonOut {
        friend class JsonLent;

    public:
        SGCL_INLINE_HOT JsonOut(uint8_t indent, bool escape_html, bool newline_after_top = false) noexcept
        : _indent(indent), _escape_html(escape_html), _newline_after_top(newline_after_top) {
        }

        SGCL_INLINE_HOT TextBlock& text() noexcept {
            return _text;
        }

        // The text and the levels in counted plain memory (TextBlock,
        // ElementBlock; DESIGN 1418): a json::writer's state, which the
        // collector destroys, before anything is written
        SGCL_INLINE_HOT void make_counted() noexcept {
            _text.make_counted();
            _stack.make_counted();
        }

        // The two blocks into a report (counted: 2 in a writer's state, 0
        // in one call's writing)
        SGCL_API void report(BlockReport& r) const noexcept;

        SGCL_INLINE_HOT bool failed() const noexcept {
            return _text.stopped();
        }

        // The levels' room past `keep` bytes given back, the levels open
        // kept (a writer's flush, as the text gives its room back)
        SGCL_INLINE_HOT void shrink_keeping(size_t keep) noexcept {
            _stack.shrink_keeping(keep);
        }

        SGCL_INLINE_HOT errc code() const noexcept {
            return _code;
        }

        SGCL_INLINE_HOT const std::string& detail() const noexcept {
            return _detail;
        }

        SGCL_INLINE_HOT size_t depth() const noexcept {
            return _stack.size();
        }

        // The levels given back: the writing stopped for good, its work
        // ended (RULES 3.6 e). Called where nothing holds a level: a
        // writer's stream failed, a writer's flush found a mistake, and the
        // entry of every operation that finds the writing stopped (the
        // first call after a mistake). Never inside fail(), whose callers
        // may still hold one (DESIGN 1418, round 3)
        SGCL_INLINE_HOT void let_go_levels() noexcept {
            _stack.clear_keeping(0);
        }

        // The layout: the spaces of a level (0 compact), and whether '<',
        // '>' and '&' are escaped
        SGCL_INLINE_HOT uint8_t indent() const noexcept {
            return _indent;
        }

        SGCL_INLINE_HOT bool escape_html() const noexcept {
            return _escape_html;
        }

        // Whether a whole value was written and nothing is open
        SGCL_INLINE_HOT bool complete() const noexcept {
            return _stack.empty() && _values > 0;
        }

        SGCL_API void fail(errc code, std::string detail) noexcept;

        SGCL_INLINE_HOT void set_detail(std::string detail) noexcept {
            _detail = std::move(detail);
        }

        // The longest text the writing may make: a string's, for
        // json::to_string and stringify. An indented text grows with the
        // square of the depth (a value 100000 deep indented by 255 is
        // 1.3e12 characters), so the writing stops once the text would
        // grow past it, as at a mistake (weighed where the block grows,
        // TextBlock); too_long() then, with failed() and no code of its own
        SGCL_INLINE_HOT void limit(size_t n) noexcept {
            _text.limit(n);
        }

        SGCL_INLINE_HOT bool too_long() const noexcept {
            return _text.over();
        }

        SGCL_INLINE_HOT void begin(bool object) noexcept {
            if (!_before_value()) {
                return;
            }
            _text += object ? '{' : '[';
            _stack.push_back(Level{object, false, false});
        }

        void end(bool object) noexcept {
            if (_text.stopped()) [[unlikely]] {
                return let_go_levels();
            }
            if (_stack.empty() || _stack.back().object != object) {
                fail(errc::syntax, object ? "end_object without an open object" : "end_array without an open array");
                return;
            }
            if (object && _stack.back().after_key) {
                fail(errc::syntax, "end_object after a key with no value");
                return;
            }
            bool had = _stack.back().has_elements;
            _stack.pop_back();
            if (had && _indent) {
                _newline();
            }
            _text += object ? '}' : ']';
            _value_done();
        }

        void key(std::string_view name) noexcept {
            if (_text.stopped()) [[unlikely]] {
                return let_go_levels();
            }
            if (_stack.empty() || !_stack.back().object || _stack.back().after_key) {
                fail(errc::syntax, _stack.empty() || !_stack.back().object ? "a key outside an object" : "two keys in a row");
                return;
            }
            auto& level = _stack.back();
            if (level.has_elements) {
                _text += ',';
            }
            level.has_elements = true;
            if (_indent) {
                _newline();
            }
            if (!_text.quoted_plain(name, _escape_html)) {
                write_string(_text, name, _escape_html);
            }
            _text += ':';
            if (_indent) {
                _text += ' ';
            }
            level.after_key = true;
        }

        SGCL_INLINE_HOT void null() noexcept {
            if (_before_value()) {
                _text += "null";
                _value_done();
            }
        }

        SGCL_INLINE_HOT void boolean(bool b) noexcept {
            if (_before_value()) {
                _text += b ? "true" : "false";
                _value_done();
            }
        }

        template<class I>
        SGCL_INLINE_HOT void integer(I v) noexcept {
            if (_before_value()) {
                char buf[NumberTextSize];
                _text.append(buf, integer_text(buf, v));
                _value_done();
            }
        }

        // A double or a float, each with its own shortest digits; NaN and
        // the infinities are not JSON: unsupported_value
        template<class F>
        SGCL_INLINE_HOT void floating(F v) noexcept {
            if (!std::isfinite(v)) {
                if (_text.stopped()) {
                    return let_go_levels();   // stopped before: as _before_value's entry
                }
                fail(errc::unsupported_value, std::isnan(v) ? "NaN is not a JSON number" : "an infinity is not a JSON number");
                return;
            }
            if (_before_value()) {
                char buf[NumberTextSize];
                _text.append(buf, number_text(buf, v));
                _value_done();
            }
        }

        // A number written as its literal, which the caller vouches for
        // (a literal read before)
        SGCL_INLINE_HOT void literal(std::string_view text) noexcept {
            if (_before_value()) {
                _text.append(text);
                _value_done();
            }
        }

        // A value given as its compact text (as this class writes it with
        // no indent and no escape_html), written in this text's layout
        SGCL_API void laid_out(std::string_view compact) noexcept;

        SGCL_INLINE_HOT void quoted(std::string_view s) noexcept {
            if (_before_value()) {
                if (!_text.quoted_plain(s, _escape_html)) {
                    write_string(_text, s, _escape_html);
                }
                _value_done();
            }
        }

    private:
        struct Level {
            bool object;
            bool has_elements;
            bool after_key;
        };

        // The levels kept in the object itself, before a block is made (96
        // bytes): a value of a few levels, a writer made per record, makes
        // none
        static constexpr size_t InlineLevels = 32;

        SGCL_INLINE_HOT void _newline() noexcept {
            _text += '\n';
            _text.append(_stack.size() * _indent, ' ');
        }

        bool _before_value() noexcept {
            if (_text.stopped()) [[unlikely]] {
                let_go_levels();
                return false;
            }
            if (_stack.empty()) {
                if (_values > 0) {
                    if (!_newline_after_top) {
                        fail(errc::syntax, "a second value at the top level");
                        return false;
                    }
                }
                return true;
            }
            auto& level = _stack.back();
            if (level.object) {
                if (!level.after_key) {
                    fail(errc::syntax, "a value in an object where a key belongs");
                    return false;
                }
                level.after_key = false;
                return true;
            }
            if (level.has_elements) {
                _text += ',';
            }
            level.has_elements = true;
            if (_indent) {
                _newline();
            }
            return true;
        }

        SGCL_INLINE_HOT void _value_done() noexcept {
            if (_stack.empty()) {
                ++_values;
                if (_newline_after_top) {
                    _text += '\n';
                }
            }
        }

        // The text written and not flushed: lent by the thread to to_string
        // and stringify (plain, the call's own), counted in a json::writer's
        // state (make_counted); what the program wrote since the last flush,
        // a flush giving back its room past an io block (8 KiB), a failed
        // write all of it (EncodingCountedHolders.AJsonWritersTextIsCounted,
        // AJsonWriterLetGoOfFlushedKeepsAnIoBlock)
        TextBlock _text;
        // The levels open, 3 bytes each, the first 32 inline, held as the
        // text is (ElementBlock):
        // plain where the thread lends them with the text to to_string and
        // stringify (JsonLent), counted in a json::writer's state. A writer
        // that flushes as it writes keeps its text within one block of 8 KiB
        // while the levels grow with the depth: plain and uncounted, 400
        // json::writers 100 000 levels deep, flushed every 1 000 levels and
        // let go of, peaked at 102.2 MB (7.0 managed, before the handles);
        // counted plain memory, which the collector's trigger sees,
        // 10 to 14 MB (DESIGN 1418; RULES 3.6 e, pitfall 34; bench_json
        // letgo jsondeep; EncodingCountedHolders.AJsonWritersLevelsAreCounted)
        ElementBlock<Level, InlineLevels> _stack;
        size_t _values = 0;
        // plain: the words of the first mistake, set once when the writing
        // fails and never grown by what is written — measured 23-40 B (the
        // writer's mistakes, "/inner/v: NaN is not a JSON number" for a
        // value two fields deep: a path as deep as the program's type)
        // (DESIGN 873, 879)
        std::string _detail;
        uint8_t _indent;
        bool _escape_html;
        bool _newline_after_top;
        errc _code = errc::syntax;
    };

    // The text block and the stack of levels a one-shot writing works in
    // (json::to_string, stringify): lent by the thread for the call and
    // given back, emptied, at its end, so that the calls after the first
    // allocate nothing but the string they return. The text of a call is
    // copied into that string before the lending ends (the return value is
    // made before the locals go). A few of each are kept, for a writing
    // inside a writing; one past what is kept, or a block past KeepBytes,
    // is let go (a thread that once wrote a text of megabytes does not keep
    // its room). Plain memory: nothing in a block or a stack is a tracked
    // word.
    class JsonLent {
    public:
        SGCL_API explicit JsonLent(JsonOut& out) noexcept;

        JsonLent(const JsonLent&) = delete;
        JsonLent& operator=(const JsonLent&) = delete;

        SGCL_API ~JsonLent();

    private:
        static constexpr size_t KeepBytes = size_t(64) << 10;
        static constexpr size_t KeepSlots = 4;

        struct Kept {
            std::unique_ptr<char[]> block;
            size_t capacity = 0;
            std::unique_ptr<JsonOut::Level[]> stack;
            size_t stack_capacity = 0;
        };

        struct Pool {
            Kept slots[KeepSlots];
            size_t count = 0;
        };

        SGCL_API static Pool& _pool() noexcept;

        JsonOut& _out;
    };
}
