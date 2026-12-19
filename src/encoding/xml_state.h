//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of xml::reader, a
// handle of one word over it (DESIGN 866, 870); xml::parse keeps a state
// on its stack
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/encoding/xml.h>
#include <sgcl/encoding/detail/refill.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/error.h>
#include <sgcl/io/reader.h>

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <utility>

namespace sgcl::inline v1::encoding {
    namespace detail {
        class XmlReaderState final {
        public:
            using token = xml::token;
            using options = xml::options;
            using error = xml::error;

            SGCL_INLINE_HOT explicit XmlReaderState(const string& text) noexcept
            : XmlReaderState(text, options()) {
            }

            SGCL_INLINE_HOT XmlReaderState(const string& text, const options& o) noexcept
            : _scanner(text, o), _options(o) {
            }

            // A document read where it lies, held by the caller for the
            // state's whole life: xml::parse's state on its stack, never a
            // reader's (a view kept in a managed state would outlive it)
            struct Viewed {};
            static constexpr Viewed viewed{};

            SGCL_INLINE_HOT XmlReaderState(Viewed, std::string_view text, const options& o) noexcept
            : _scanner(Scanner::viewed, text, o), _options(o) {
            }

            SGCL_INLINE_HOT explicit XmlReaderState(const io::reader& in)
            : XmlReaderState(in, options()) {
            }

            SGCL_INLINE_HOT XmlReaderState(const io::reader& in, const options& o)
            : _scanner(o), _in(io::detail::kept(in, "encoding::xml::reader", "reader")), _options(o) {
            }

            XmlReaderState(const XmlReaderState&) = delete;
            XmlReaderState& operator=(const XmlReaderState&) = delete;

            // The scanner's working blocks in counted plain memory from here
            // on: a state the collector destroys — a handle's, made with
            // make_tracked, or one in a task's frame — before the first
            // token (DESIGN 1418). A state a synchronous parse keeps on its
            // stack keeps them on the ordinary allocator (RULES 3.6 d)
            SGCL_INLINE_HOT void make_counted() noexcept {
                _scanner.make_counted();
            }

            // What went wrong, with its offset, line, column and the path of
            // the elements open ("/catalog/book"); nullopt while nothing has
            SGCL_INLINE_HOT const optional<error>& last_error() const noexcept {
                return _typed_error ? _typed_error : _scanner.last_error();
            }

            // The byte of the input where the next token starts
            SGCL_INLINE_HOT uint64_t offset() const noexcept {
                return _peeked ? _peeked_offset : _scanner.offset();
            }

            // The elements open around the next token
            SGCL_INLINE_HOT uint32_t depth() const noexcept {
                return _peeked ? _peeked_depth : _scanner.depth();
            }

        public:
            using Scanner = XmlScanner<xml>;
            using Step = Scanner::Step;

            // A step of the scanner that needs no input: the token, or what
            // stopped it
            SGCL_INLINE_HOT Step _step(token& t) {
                const Step s = _scanner.step(t);
                if (s == Step::end || s == Step::failed) [[unlikely]] {
                    _scanner.let_go_room();   // the work ended: the token's blocks given back (RULES 3.6 e)
                }
                return s;
            }

            bool _ignorable(const token& t) const noexcept;

            // More of the stream into the scanner
            SGCL_INLINE_HOT void _fill() {
                if (!_in) {
                    _scanner.received(expected<size_t, io::error>(size_t(0)));
                    return;
                }
                _scanner.received(refill(_in, _scanner.room()));   // over a bouncing source, its async_read on the scanner's buffer
            }

            async::task<void> _async_fill() noexcept;

            // The token in front, into _peeked; false at the end or on an error
            bool _front();

            async::task<bool> _async_front() noexcept;

            SGCL_INLINE_HOT token _take() noexcept {
                token t = std::move(*_peeked);
                _peeked.reset();
                _passed(t);
                return t;
            }

            // Whether the last markup passed was a start tag, so that a text
            // before the end tag that comes next is the element's whole
            // content; texts and what a tree leaves out do not count
            SGCL_INLINE_HOT void _passed(const token& t) noexcept {
                if (t.type() != token::kind::text && !_ignorable(t)) {
                    _after_start = t.type() == token::kind::start_element;
                }
            }

        public:
            // The next token; nullopt at the end or on an error
            optional<token> next();

            // The tasks of xml::reader's async_ forms: `keep` holds the state
            // for the task (a handle's; null for a state in the caller's frame)
            async::task<optional<token>> co_next(tracked_ptr<XmlReaderState> keep) noexcept;

            // The token next() gives next, left where it is
            SGCL_INLINE_HOT optional<token> peek() {
                if (!_front()) {
                    return nullopt;
                }
                return *_peeked;
            }

            async::task<optional<token>> co_peek(tracked_ptr<XmlReaderState> keep) noexcept;

        public:
            // One turn of read(): the token in front given to the builder, or
            // a node complete. `done` is set when read() gives what it has.
            optional<xml> _read_turn(XmlTreeBuilder<xml>& b, bool front, bool& done);

        public:
            // The next node whole: an element with its subtree, a text (the
            // pieces of one text joined), a comment or an instruction as the
            // options keep them; nullopt at the end tag of the element around
            // it, at the end of the document, on an error
            optional<xml> read();

            async::task<optional<xml>> co_read(tracked_ptr<XmlReaderState> keep) noexcept;

        public:
            // What skip() has passed of a text at the top, to tell whether
            // read() gives it: the tree builder's rule (XmlTreeBuilder::_kept)
            struct SkipText {
                bool any = false;        // a piece of text
                bool nonblank = false;   // a piece not of white space alone
                bool cdata = false;      // a piece from a CDATA section
                bool nonempty = false;

                SGCL_INLINE_HOT bool kept(bool keep_whitespace, bool whole) const noexcept {
                    return any && (nonblank || keep_whitespace || ((whole || cdata) && nonempty));
                }
            };

            // One turn of skip(): as read(), with the depth counted in place
            // of a tree built
            bool _skip_turn(bool front, uint32_t& depth, SkipText& text, bool& done) noexcept;

        public:
            // Passes over the node read() would give: true, or false where
            // read() gives nullopt
            bool skip();

            async::task<bool> co_skip(tracked_ptr<XmlReaderState> keep) noexcept;

        public:
            Scanner _scanner;
            io::reader _in;
            options _options;
            optional<token> _peeked;
            uint64_t _peeked_offset = 0;
            uint32_t _peeked_depth = 0;
            uint64_t _node_offset = 0;           // where the node read() gave last began
            optional<error> _typed_error;        // a node that was not the T asked for
            bool _after_start = false;           // the last markup passed was a start tag (_passed)
        };
    }
}
