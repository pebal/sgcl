//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of json::reader, a
// handle of one word over it (DESIGN 866, 870), and the source of a reader
// of JSONC or JSON5; json::parse of a stream keeps a state on its stack
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/detail/json_number.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/encoding/detail/element_block.h>
#include <sgcl/encoding/detail/json_text.h>
#include <sgcl/encoding/detail/text_buffer.h>
#include <sgcl/encoding/error.h>
#include <sgcl/encoding/json.h>
#include <sgcl/encoding/detail/json_relaxed.h>
#include <sgcl/encoding/detail/refill.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/error.h>
#include <sgcl/io/family.h>
#include <sgcl/io/mixin/reader.h>
#include <sgcl/io/reader.h>

#include <cstddef>
#include <cstdint>
#include <string>

namespace sgcl::inline v1::encoding {
    namespace detail {
        // A JSONC or JSON5 input as the strict JSON it stands for: a text
        // translated at once, or a stream read whole at its first read
        // (io's read_all_text through a limit_reader of max_token_size + 1
        // bytes: blocks of 8 and 32 KB, one copy into the text, the task's
        // form once over a source whose read is io's bounce), translated,
        // and handed out; the
        // text and the map kept for the places of the errors, and the
        // error of the translation for the reader to report (a read fails
        // with it, and the reader reports it in place of its own)
        class JsonRelaxedSource final : public io::mixin::reader<JsonRelaxedSource> {
        public:
            using families = sgcl::families<io::family::reader>;

            SGCL_API JsonRelaxedSource(const string& t, const json::options& o) noexcept;

            JsonRelaxedSource(const io::reader& in, const json::options& o) noexcept
            : _in(in), _mode(relaxed_mode(o)), _max(o.max_token_size) {
            }

            SGCL_API expected<size_t, io::error> read(span<byte> out);

            SGCL_API async::task<expected<size_t, io::error>> async_read(slice<byte> out);

            // The translation, the map back to the text, and the text as
            // written: managed, as the state that keeps them (RULES 3.2) —
            // a stream's translation is served from here to its end, and a
            // reader let go of before it keeps nothing the collector does not
            // count (DESIGN 879)
            string strict;
            JsonOffsetMap map;
            optional<error> failed;          // the translation's
            string text;

        private:
            // The bound of the stream's read: one byte past max_token_size
            // tells that it is passed
            SGCL_API uint64_t _bound() const noexcept;

            // The whole stream as read: kept as the text, or past the bound
            // the error of the translation
            SGCL_API void _received(string all);

            SGCL_API void _translate() noexcept;

            SGCL_API size_t _serve(span<byte> out) noexcept;

            io::reader _in;
            JsonRelaxedMode _mode;
            size_t _max;
            bool _whole = false;
            size_t _at = 0;
        };

        class JsonReaderState final {
        public:
            using token = json::token;
            using options = json::options;
            using error = json::error;

        public:
            SGCL_INLINE_HOT explicit JsonReaderState(const string& text) noexcept
            : JsonReaderState(text, options()) {
            }

            SGCL_INLINE_HOT JsonReaderState(const string& text, const options& o) noexcept
            : _text(text), _options(o), _eof(true) {
                if (relaxed_mode(o).any()) [[unlikely]] {
                    _relax(text);
                }
                _owner = _text.as_slice().owner();
                _d = _text.data();
                _n = _text.size();
            }

            SGCL_INLINE_HOT explicit JsonReaderState(const io::reader& in)
            : JsonReaderState(in, options()) {
            }

            SGCL_INLINE_HOT JsonReaderState(const io::reader& in, const options& o)
            : _in(io::detail::kept(in, "encoding::json::reader", "reader")), _options(o) {
                if (relaxed_mode(o).any()) [[unlikely]] {
                    _relaxed = make_tracked<JsonRelaxedSource>(in, o);
                    _in = io::reader(_relaxed);
                }
            }

            JsonReaderState(const JsonReaderState&) = delete;
            JsonReaderState& operator=(const JsonReaderState&) = delete;

            // The working blocks (the levels, the keys of the objects open)
            // in counted plain memory from here on: a state the collector
            // destroys — a handle's, made with make_tracked, or one in a
            // task's frame — before the first token (DESIGN 1418). A state
            // a synchronous parse keeps on its stack keeps them on the
            // ordinary allocator (RULES 3.6 d)
            SGCL_INLINE_HOT void make_counted() noexcept {
                _stack.make_counted();
                _keys.make_counted();
            }

            SGCL_INLINE_HOT const optional<error>& last_error() const noexcept {
                return _error;
            }

            // The byte of the input where the next token starts (or its white space)
            SGCL_INLINE_HOT uint64_t offset() const noexcept {
                if (_relaxed) [[unlikely]] {
                    return _relaxed->map.to_text(_base + _pos);
                }
                return _base + _pos;
            }

            // The arrays and objects open; after an error, those open where it
            // stopped the reader (its levels' block given back)
            SGCL_INLINE_HOT uint32_t depth() const noexcept {
                return _error ? _error_depth : uint32_t(_stack.size());
            }

        public:

            enum class Expect : uint8_t {
                top,           // a value, or the end of the input
                value,         // a value (after ',' in an array, after ':')
                first_value,   // a value or ']'
                key,           // a key (after ',' in an object)
                first_key,     // a key or '}'
                colon,
                after_value    // ',' or the end of the array or object
            };

            enum class Step : uint8_t {
                token,
                more,
                end,
                failed
            };

            enum class Pending : uint8_t {
                none,
                string,
                key,
                number,
                word
            };

            // --- the step every method is made of ---

            Step _step() noexcept;

            std::string _expected() const noexcept;

            SGCL_INLINE_HOT void _begin(Pending p) noexcept {
                _pending = p;
                _tok_pos = _pos + (p == Pending::string || p == Pending::key ? 1 : 0);
                _sscan = {};
                _nstate = NumberState::start;
                _plain = true;
            }

            SGCL_INLINE_HOT void _token(token::kind k, size_t from, size_t n, bool scratch = false) noexcept {
                _kind = k;
                _text_from = from;
                _text_size = n;
                _text_scratch = scratch;
            }

            SGCL_INLINE_HOT void _value_done() noexcept {
                _expect = _stack.empty() ? Expect::top : Expect::after_value;
            }

            Step _close(bool object) noexcept;

            // A token cut by the end of the data, gone on with
            Step _resume() noexcept;

            Step _fail_string(errc code, size_t at) noexcept;

            Step _fail(errc code, size_t at, std::string detail) noexcept;

            // For json::parse of a stream: what follows its value (read: a
            // value was read), or no value at all, in the words and with the
            // place the parse of a text gives
            const error& _whole_error(bool read) noexcept;

            // The error, with the line and the column of the byte at of the
            // data: the lines of the blocks let go were counted when they went
            void _set_error(error e, size_t at) noexcept;

            optional<token> _result(Step s) noexcept;

            // The input read out: the working blocks given back, nothing open
            SGCL_INLINE_HOT void _let_go_room() noexcept {
                _keys.let_go();
                _stack.clear_keeping(0);
            }

            // --- the input ---

            // Room for more of the stream: the bytes before the one the reader
            // is at are let go (their line endings counted), and a block that
            // is full still grows
            slice<byte> _room() noexcept;

            void _received(const expected<size_t, io::error>& r) noexcept;

            SGCL_INLINE_HOT void _refresh() noexcept {
                _owner = _block.owner();
                _d = _block.data();
                _n = _block.size();
            }

            // A refill of the block: the source's read, or over a source whose
            // read is io's bounce its async_read on the block, waited for
            // (refill)
            SGCL_INLINE_HOT bool _fill() {
                auto room = _room();
                _received(refill(_in, room));
                return !_error;
            }

            // --- a value whole: its extent in the block, then a parse ---

            // To the start of the next value: ',' and ':' passed over. value:
            // _pos is at it; end: the input ended between values; failed: an
            // end of an array or an object is next, or the text is wrong.
            Step _to_value() noexcept;

            // Where the value at _pos ends, found without reading it: the
            // brackets counted outside strings. token: _ext_end is past it
            // (or at the end of the input, when the value is cut short: the
            // parse says so); more: the block ends inside it.
            Step _extent() noexcept;

            // The value [_pos, _ext_end) parsed, and the reader past it
            optional<json> _parse_extent();

        public:
            // The next token; nullopt at the end of the input or at an error
            optional<token> next();

            // The tasks of json::reader's async_ forms: `keep` holds the state
            // for the task (a handle's; null for a state in the caller's frame)
            async::task<optional<token>> co_next(tracked_ptr<JsonReaderState> keep) noexcept;


            // Whether the array or the object open has another element (at the
            // top level: whether another value follows). It only looks: the
            // element is read by what comes next.
            bool more();

            async::task<bool> co_more(tracked_ptr<JsonReaderState> keep) noexcept;

            // The next value, whole, as a json; nullopt at the end of the input
            // or at an error. Where a key is next, the key as a string.
            optional<json> read();

            async::task<optional<json>> co_read(tracked_ptr<JsonReaderState> keep) noexcept;



            // The next value checked and passed over (a key and its value where
            // a key is next): false at the end of the input or at an error
            bool skip();

            async::task<bool> co_skip(tracked_ptr<JsonReaderState> keep) noexcept;

        public:
            // more: nullopt when the data so far cannot tell
            optional<bool> _more_step() noexcept;

            // skip: whether the tokens so far make a value whole (a key alone
            // does not, nor an array still open)
            SGCL_INLINE_HOT bool _skipped(size_t depth) const noexcept {
                return _stack.size() == depth && _kind != token::kind::key;
            }

            SGCL_INLINE_HOT bool _skip_start(Step s, size_t& depth) noexcept {
                // the first token of the value: an end of an array or an object is not one
                if (_kind == token::kind::end_array || _kind == token::kind::end_object) {
                    _fail(errc::syntax, _pos - 1, "skip() where an array or an object ends");
                    return false;
                }
                (void)s;
                depth = _stack.size() - (_kind == token::kind::begin_array || _kind == token::kind::begin_object ? 1 : 0);
                return true;
            }

            // The keys a stream's open objects keep for the duplicate check
            // weigh against max_token_size, as a token does: an object that
            // never closes, of keys that differ, holds no more than that
            SGCL_INLINE_HOT bool _keys_bounded() const noexcept {
                return !_in || _keys.held() <= _options.max_token_size;
            }

            std::string _keys_too_many() const noexcept {
                return "the keys of the objects open longer than options.max_token_size (" + std::to_string(_options.max_token_size) + " bytes)";
            }

            // A text of JSONC or JSON5 as the strict JSON it stands for: the
            // translation read, the text kept for the places of the errors
            void _relax(const string& text) noexcept;

            // the input: the text, or the block of the stream
            tracked_ptr<JsonRelaxedSource> _relaxed;   // comments, trailing commas, JSON5: their translation
            string _text;
            io::reader _in;
            TextBuffer _block;
            tracked_ptr<const void> _owner;
            const char* _d = nullptr;
            size_t _n = 0;
            size_t _pos = 0;           // the next byte to look at
            uint64_t _base = 0;        // the offset of _d[0] in the input
            uint32_t _lines = 0;       // the line endings let go with the blocks
            uint32_t _column = 0;      // the characters after the last of them
            options _options;
            bool _eof = false;
            // the structure
            // the arrays (false) and objects (true) open, a byte a level, at
            // most options.max_depth: the state's mode (make_counted),
            // emptied and given back where the input ends and at an error
            // (EncodingCountedHolders.AJsonReaderGivesItsLevelsBackAtAnError);
            // the first 32 in the state, so that a shallow document makes no
            // block
            ElementBlock<bool, 32> _stack;
            uint32_t _error_depth = 0;   // depth() after an error, the block given back
            Expect _expect = Expect::top;
            KeySeen _keys;
            // a token cut by the end of the data
            Pending _pending = Pending::none;
            size_t _tok_pos = 0;
            StringScan _sscan;
            NumberState _nstate = NumberState::start;
            bool _plain = true;
            TextBuffer _scratch;
            // the token found last
            token::kind _kind = token::kind::null;
            size_t _text_from = 0;
            size_t _text_size = 0;
            bool _text_scratch = false;
            // the extent of a value read whole
            size_t _ext_pos = 0;
            size_t _ext_end = 0;
            uint32_t _ext_depth = 0;
            uint8_t _ext_kind = 0;     // 0 a number or a word, 1 a string, 2 an array or an object
            bool _ext_started = false;
            bool _ext_in_string = false;
            bool _ext_escape = false;
            bool _typed_value = false;   // a typed read of a stream: _to_value passed, the extent next (JsonReaderAccess::typed_step)
            optional<error> _error;
        };
    }
}
