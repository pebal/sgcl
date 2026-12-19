//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/hash_bytes.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/encoding/detail/element_block.h>
#include <sgcl/encoding/detail/text_scan.h>
#include <sgcl/encoding/detail/xml_names.h>
#include <sgcl/encoding/error.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/array.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/collected_array.h>
#include <sgcl/core/dynamic_array.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/map.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/utf8.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>
#include <sgcl/txt/detail/multibyte.h>
#include <sgcl/txt/encoding.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::encoding::detail {
    using namespace sgcl::detail;

    // An element open in the document: its names, for the end tag to be
    // checked against and to carry, and how many namespace bindings it
    // brought, to be dropped with it
    struct XmlOpen {
        string name;
        string local;
        string uri;
        uint32_t bindings = 0;
    };

    // A prefix bound to a namespace by an xmlns attribute, and the binding
    // of the same prefix it hides (-1: none)
    struct XmlBinding {
        string prefix;
        string uri;
        int32_t previous = -1;
    };

    // The reader of XML under xml::reader and xml::parse: bytes in, tokens
    // out, one at a time, and nothing held of the document past the token
    // being read. A template over the public class only so that this header
    // stands on its own while the token it fills is a member of xml.
    //
    // How it goes. The input is UTF-8 in a buffer — the caller's string
    // as it is, or a managed buffer a stream is read into; a document in
    // UTF-16 or in a single byte encoding is turned into UTF-8 on the way
    // in, block by block. A token is read from the buffer in one pass once
    // all of it is there. When the buffer ends inside a token, the reader
    // says so (more) and, while the stream brings the rest, a small finder
    // follows the new bytes looking for where the token ends (a '<' after
    // text, a '>' outside quotes after a tag, --> after a comment, ...);
    // the token is read again only when that end is there. So a token that
    // arrives a byte at a time costs a pass over its bytes and one reading,
    // not a reading per byte: the quadratic time a stream parser falls into
    // on a large token fed slowly is not there.
    //
    // What is refused, by construction: no DTD is interpreted — the
    // DOCTYPE declaration is checked for its shape and passed on as a
    // token, its internal subset skipped — so no entity but the five
    // predefined ones exists, an external entity is never loaded, and an
    // entity expanding into more entities ("billion laughs") has nothing to
    // expand. A reference to any other entity is errc::undefined_entity.
    // The limits for input from outside: the depth of elements
    // (options::max_depth) and the size of one token held in the buffer
    // (options::max_token_size).
    template<class Xml>
    class XmlScanner {
        // the characters a token is decoded into: plain memory in the
        // scanner's mode (make_counted; DESIGN 1418)
        using Chars = ElementBlock<char>;

    public:
        using attr = typename Xml::attr;
        using token = typename Xml::token;
        using options = typename Xml::options;
        using token_kind = typename token::kind;

        enum class Step : uint8_t {
            token,      // a token was read
            more,       // the input ends inside a token: give room() bytes
            end,        // the document ended, well formed
            failed      // last_error() says what went wrong
        };

        // A document in memory, read where it lies
        SGCL_INLINE_HOT XmlScanner(const string& text, const options& o) noexcept
        : _options(o), _text(text), _memory(true) {
            _init();
            _base = _text.data();
            _end = _text.size();
            _eof = true;
        }

        // The same of characters its caller holds for the scanner's whole
        // life (a parse on the caller's stack): not kept, read where they lie
        struct Viewed {};
        static constexpr Viewed viewed{};

        SGCL_INLINE_HOT XmlScanner(Viewed, std::string_view text, const options& o) noexcept
        : _options(o), _memory(true) {
            _init();
            _base = text.data() ? text.data() : "";   // an empty view may have no address
            _end = text.size();
            _eof = true;
        }

        // A document a stream brings: room() and received() feed it
        SGCL_INLINE_HOT explicit XmlScanner(const options& o) noexcept
        : _options(o) {
            _init();
            _size_buffer(_buffer, config::io_buffer_size);
            _base = _buffer.data();
        }

        Step step(token& out) {
            for (;;) {
                if (_error) {
                    return Step::failed;
                }
                if (_ended) {
                    return Step::end;
                }
                if (_close_pending) {
                    _close_pending = false;
                    _end_element(out);
                    return Step::token;
                }
                if (!_sniffed) {
                    if (!_sniff()) {
                        return _error ? Step::failed : Step::more;
                    }
                    continue;
                }
                if (_waiting) {
                    if (!_eof && !(_end > _waited_end && _find_end())) {
                        return _more();
                    }
                    _waiting = false;
                }
                if (_pos == _end) {
                    if (!_eof) {
                        return _more();
                    }
                    if (_deferred) {
                        _take_deferred();
                        return Step::failed;
                    }
                    if (!_open.empty()) {
                        _fail(errc::unexpected_end, _end, "the document ends inside <" + std::string(_open.back().name.as_string_view()) + ">");
                        return Step::failed;
                    }
                    if (!_root_done) {
                        _fail(errc::unexpected_end, _end, "no root element");
                        return Step::failed;
                    }
                    _ended = true;
                    return Step::end;
                }
                auto r = _token(out);
                if (r == Parse::done) {
                    _first = false;
                    return Step::token;
                }
                if (r == Parse::failed) {
                    return Step::failed;
                }
                if (r == Parse::more) {
                    _waiting = true;
                    _waited_end = _end;
                    _find_state = Find::classify;
                    _find_at = _pos;
                    _find_end();
                    return _more();
                }
                // Parse::again: the input changed under the token (the
                // encoding the declaration named); read it once more
            }
        }

        // Where the next bytes of the stream go: free room at the end of
        // the buffer, or the block a document in another encoding is read
        // into before it becomes UTF-8
        SGCL_INLINE_HOT slice<byte> room() noexcept {
            if (_buffer.size() > KeepRoom || _scratch.capacity() > KeepRoom) [[unlikely]] {
                _give_back();
            }
            if (_transcode != Transcode::none) {
                if (!_raw) {
                    _raw = make_tracked<array<byte, config::io_buffer_size>>();
                }
                return slice<byte>(_raw, _raw->data(), _raw->size());
            }
            _reserve(config::io_buffer_size / 2);
            return as_writable_bytes(_buffer.as_slice(_end, _buffer.size() - _end));
        }

        // What a read into room() gave: n bytes, 0 at the end of the
        // stream, or the stream's error, which is reported once the tokens
        // before it are read
        void received(const expected<size_t, io::error>& r) {
            if (!r) {
                _deferred = error(r.error(), _original(_end));
                _eof = true;
                return;
            }
            size_t n = *r;
            if (n == 0) {
                _eof = true;
                if (_transcode == Transcode::utf16le || _transcode == Transcode::utf16be) {
                    if (_carry_size && !_deferred) {
                        _deferred = error(errc::unexpected_end, _raw_count, "the document ends inside a UTF-16 character");
                    }
                }
                if (_transcode == Transcode::multi) {
                    // a character cut by the end of the document is U+FFFD
                    _append(_multi->finish());
                }
                return;
            }
            if (_transcode == Transcode::none) {
                _end += n;
            } else {
                _decode(reinterpret_cast<const uint8_t*>(_raw->data()), n);
            }
        }

        SGCL_INLINE_HOT const optional<error>& last_error() const noexcept {
            return _error;
        }

        // The byte of the input where the next token starts
        SGCL_INLINE_HOT uint64_t offset() const noexcept {
            return _original(_pos);
        }

        // Whether the encoding has been told from the first bytes: before,
        // offset() is the input's front, not yet past a byte order mark
        SGCL_INLINE_HOT bool sniffed() const noexcept {
            return _sniffed;
        }

        // The byte of the input where the document's first token starts:
        // past a byte order mark (3 for UTF-8's, 2 for UTF-16's)
        SGCL_INLINE_HOT uint64_t first_offset() const noexcept {
            return _first_offset;
        }

        SGCL_INLINE_HOT uint32_t depth() const noexcept {
            return uint32_t(_open.size());
        }

        // The working blocks of a token (the characters it is decoded into,
        // the places of a tag's attributes) in counted plain memory from
        // here on: a scanner of a reader's state the collector destroys,
        // before the first token (DESIGN 1418). A scanner a synchronous
        // parse keeps on its stack keeps them on the ordinary allocator
        // (RULES 3.6 d)
        SGCL_INLINE_HOT void make_counted() noexcept {
            _scratch.make_counted();
            _attribute_at.make_counted();
        }

        // The two blocks into a report
        void report(BlockReport& r) const noexcept {
            _scratch.report(r);
            _attribute_at.report(r);
        }

        // The reader's work ended: the token's working blocks given back
        // (RULES 3.6 e)
        SGCL_INLINE_HOT void let_go_room() noexcept {
            _scratch.clear_keeping(0);
            _attribute_at.clear_keeping(0);
        }

        // "/catalog/book": the elements open, for a message
        string path() const noexcept {
            std::string p;
            for (auto& o : _open) {
                p += '/';
                p.append(o.name.data(), o.name.size());
            }
            return string(p);
        }

    private:
        enum class Parse : uint8_t {
            done,
            more,
            failed,
            again
        };

        enum class Transcode : uint8_t {
            none,
            utf16le,
            utf16be,
            single,
            multi          // a multi byte encoding of txt (Shift_JIS, EUC-KR...): a decoder that carries its state
        };

        // What the finder is inside of, while a token cut by the end of
        // the buffer waits for its end
        enum class Find : uint8_t {
            classify,
            text,
            tag,
            tag_quote,
            comment,
            cdata,
            instruction,
            doctype,
            doctype_quote,
            subset,
            subset_quote,
            subset_comment,
            subset_instruction,
            found
        };

        // Positions a parsing step returns in place of an index
        static constexpr size_t Short = size_t(-2);    // the data ended; more is coming
        static constexpr size_t Failed = size_t(-1);   // _error is set

        SGCL_INLINE_HOT void _init() noexcept {
            _cache = dynamic_array<string>(CacheSize);
        }

        // --- the input -------------------------------------------------

        SGCL_INLINE_HOT Step _more() noexcept {
            if (!_memory && _end - _pos > _options.max_token_size) {
                _fail(errc::out_of_range, _pos, "a token longer than options.max_token_size ("
                    + std::to_string(_options.max_token_size) + " bytes)");
                return Step::failed;
            }
            return Step::more;
        }

        // The room a reader keeps between tokens (DESIGN 561 (2)): after a
        // token past it, the buffer the token grew and the scratch it was
        // decoded in go back to an io block, once what is left unread fits
        // half of one; one compare a read of the stream
        static constexpr size_t KeepRoom = size_t(64) << 10;

        void _give_back() noexcept {
            if (_scratch.capacity() > KeepRoom) {
                _scratch.clear_keeping(0);   // used within a token only
            }
            if (_buffer.size() <= KeepRoom || _end - _pos > config::io_buffer_size / 2) {
                return;   // a long token is still being read
            }
            if (_pos > 0) {
                _drop();
            }
            vector<char> b;
            _size_buffer(b, config::io_buffer_size);
            copy_bytes(b.data(), _buffer.data(), _end);
            _buffer = std::move(b);
            _base = _buffer.data();
        }

        // At least n bytes of room past the end: the bytes already read
        // moved to the front first, the buffer grown only when a token
        // fills it
        SGCL_INLINE_HOT void _reserve(size_t n) noexcept {
            if (_buffer.size() - _end >= n) {
                return;
            }
            if (_pos > 0) {
                _drop();
            }
            if (_buffer.size() - _end < n) {
                _size_buffer(_buffer, _end + n);
                _base = _buffer.data();
            }
        }

        // A buffer of at least n bytes, its size all the room it holds:
        // the vector grows to the larger of n and twice its capacity, into
        // the size class's room, and past a page what its whole pages hold
        // (vector reads that back from the buffer's header). Taken by its
        // size, the room stopped at the size asked for: 8 KB of a class of
        // 10.6 KB, 16 KB of 21.3 KB, 32 KB of 64 KB, 64 KB of 2 pages, and
        // each range after that half used. The bytes past the end are not
        // zeroed: nothing reads them before a read of the stream or a
        // decoding writes them, and the end moves only over what was
        // written
        static void _size_buffer(vector<char>& b, size_t n) noexcept {
            VectorOverwrite::resize(b, n);
            VectorOverwrite::resize(b, b.capacity());
        }

        // The bytes before the token being read are gone for good: what a
        // position needs of them (lines, the column, the characters an
        // offset in another encoding counts) is counted now
        void _drop() noexcept {
            const char* d = _buffer.data();
            size_t n = _pos;
            _lines += uint64_t(std::count(d, d + n, '\n'));
            const char* last = d + n;
            while (last != d && last[-1] != '\n') {
                --last;
            }
            uint64_t tail = _code_points(last, d + n);
            _column = last == d ? _column + tail : tail;
            if (_transcode != Transcode::none) {
                _dropped_points += _code_points(d, d + n);
                _dropped_supplementary += _supplementary(d, d + n);
                _uncount();
            }
            // move_bytes: the rest may overlap the bytes dropped
            move_bytes(_buffer.data(), d + n, _end - n);
            _dropped += n;
            _end -= n;
            _pos = 0;
            if (_waiting) {
                _waited_end -= n;
                _find_at -= n;
            }
        }

        static uint64_t _code_points(const char* p, const char* e) noexcept {
            uint64_t n = 0;
            for (; p != e; ++p) {
                n += (uint8_t(*p) & 0xC0) != 0x80;
            }
            return n;
        }

        static uint64_t _supplementary(const char* p, const char* e) noexcept {
            uint64_t n = 0;
            for (; p != e; ++p) {
                n += uint8_t(*p) >= 0xF0;
            }
            return n;
        }

        // The byte of the input a position of the buffer stands for: the
        // same byte for UTF-8, and counted back through the characters for
        // a document that was turned into UTF-8. The characters are counted
        // on from the position asked last (the next token's start is past
        // the last one's), so a document costs its bytes once and not once
        // a token (the audit's enc-text-rest 1: every offset() counted from
        // the buffer's front, quadratic once a document in memory was
        // transcoded and never dropped); a position before it, an error's,
        // is counted back from there.
        uint64_t _original(size_t at) const noexcept {
            uint64_t utf8 = _dropped + at;
            if (_transcode == Transcode::none) {
                return utf8;
            }
            // (a multi byte encoding counts a character as one: the position
            // is the character's past the declaration, as for a single byte
            // one, not its byte)
            bool sixteen = _transcode != Transcode::single && _transcode != Transcode::multi;
            uint64_t points = _counted_points;
            uint64_t supplementary = _counted_supplementary;
            if (at >= _counted_at) {
                points += _code_points(_base + _counted_at, _base + at);
                supplementary += sixteen ? _supplementary(_base + _counted_at, _base + at) : 0;
                _counted_at = at;
                _counted_points = points;
                _counted_supplementary = supplementary;
            } else {
                points -= _code_points(_base + at, _base + _counted_at);
                supplementary -= sixteen ? _supplementary(_base + at, _base + _counted_at) : 0;
            }
            points = _dropped_points + points - _origin_points;
            if (!sixteen) {
                return _origin_bytes + points;
            }
            supplementary = _dropped_supplementary + supplementary - _origin_supplementary;
            return _origin_bytes + 2 * points + 2 * supplementary;
        }

        // The count of _original starts again at the buffer's front: its
        // bytes were dropped or replaced
        SGCL_INLINE_HOT void _uncount() const noexcept {
            _counted_at = 0;
            _counted_points = 0;
            _counted_supplementary = 0;
        }

        // --- errors ----------------------------------------------------

        // The error at a position of the buffer, with its line and column
        // counted now, on the error's path alone
        void _fail(errc code, size_t at, const std::string& what) noexcept {
            if (_error) {
                return;
            }
            at = std::min(at, _end);
            error e(code, _original(at), string(what));
            auto [line, column] = _position(at);
            e.set_position(line, column);
            e.set_path(path());
            _error = std::move(e);
        }

        // The line and the column of a position of the buffer, both from 1
        pair<uint32_t, uint32_t> _position(size_t at) const noexcept {
            const char* d = _base;
            uint64_t lines = _lines + uint64_t(std::count(d, d + at, '\n'));
            const char* last = d + at;
            while (last != d && last[-1] != '\n') {
                --last;
            }
            uint64_t column = _code_points(last, d + at) + (last == d ? _column : 0);
            return {uint32_t(std::min<uint64_t>(lines + 1, UINT32_MAX)), uint32_t(std::min<uint64_t>(column + 1, UINT32_MAX))};
        }

        // The failure of the input itself — the stream's error, a UTF-16
        // unit without its pair — found when the data read before it ran
        // out: with the line, the column and the path of that place
        void _take_deferred() noexcept {
            error e = std::move(*_deferred);
            _deferred.reset();
            auto [line, column] = _position(_end);
            e.set_position(line, column);
            e.set_path(path());
            _error = std::move(e);
        }

        size_t _failed(errc code, size_t at, const std::string& what) noexcept {
            _fail(code, at, what);
            return Failed;
        }

        // The data ended at `at`: more is coming, or it never will and the
        // token is cut
        SGCL_INLINE_HOT size_t _short(size_t at, const char* inside) noexcept {
            if (!_eof) {
                return Short;
            }
            if (_deferred) {
                _take_deferred();
                return Failed;
            }
            return _failed(errc::unexpected_end, at, std::string("the document ends inside ") + inside);
        }

        static std::string _shown(char32_t c) noexcept {
            static constexpr char Digits[] = "0123456789ABCDEF";
            std::string s = "U+";
            int shift = c > 0xFFFF ? 20 : 12;
            for (; shift >= 0; shift -= 4) {
                s += Digits[(c >> shift) & 15];
            }
            if (c >= 0x21 && c < 0x7F) {
                s += " '";
                s += char(c);
                s += '\'';
            }
            return s;
        }

        // A byte that is not ASCII, or a control: the character it begins,
        // checked to be one XML holds. The width, Short, or Failed.
        size_t _character(size_t i) noexcept {
            uint8_t b = uint8_t(_base[i]);
            if (b < 0x80) {
                if (b < 0x20 && b != '\t' && b != '\n' && b != '\r') {
                    return _failed(errc::invalid_character, i, "a character XML does not allow: " + _shown(b));
                }
                return 1;
            }
            auto r = xml_rune(_base + i, _base + _end);
            if (!r.width) {
                if (_end - i < 4 && !_eof) {
                    return Short;
                }
                return _failed(errc::invalid_utf8, i, "invalid UTF-8");
            }
            if (!xml_char(r.c)) {
                return _failed(errc::invalid_character, i, "a character XML does not allow: " + _shown(r.c));
            }
            return r.width;
        }

        // --- strings ---------------------------------------------------

        // A string of the document's bytes. A short one — the names of
        // elements and attributes, the white space between elements, the
        // small values that come back again and again — is looked up in a
        // small table of the strings made last and shared when it is
        // there, so that a thousand <book> elements hold one "book".
        static constexpr size_t CacheSize = 256;
        static constexpr size_t CachedLength = 24;

        string _string(const char* p, size_t n) {
            if (n == 0) {
                return string();
            }
            if (n > CachedLength) {
                return string(std::string_view(p, n));
            }
            uint32_t h = 2166136261u;
            for (size_t k = 0; k < n; ++k) {
                h = (h ^ uint8_t(p[k])) * 16777619u;
            }
            auto& slot = _cache[(h ^ (h >> 16)) & (CacheSize - 1)];
            if (slot.size() == n && std::memcmp(slot.data(), p, n) == 0) {
                return slot;
            }
            slot = string(std::string_view(p, n));
            return slot;
        }

        SGCL_INLINE_HOT string _string(const Chars& s) {
            return _string(s.data(), s.size());
        }

        // An append to the scratch of a token
        SGCL_INLINE_HOT static void _add(Chars& s, const char* p, size_t n) {
            s.append(p, n);
        }

        // Bytes with their line endings as XML 1.0 2.11 has them: CR LF
        // and a CR alone are each LF
        string _line_ends(const char* p, size_t n) {
            if (!std::memchr(p, '\r', n)) {
                return string(std::string_view(p, n));
            }
            Chars& t = _scratch;
            t.clear();
            for (size_t k = 0; k < n; ++k) {
                if (p[k] == '\r') {
                    t.push_back('\n');
                    k += k + 1 < n && p[k + 1] == '\n';
                } else {
                    t.push_back(p[k]);
                }
            }
            return string(std::string_view(t.data(), t.size()));
        }

        // --- where the document starts ---------------------------------

        // The encoding from the first bytes (XML 1.0, appendix F): a byte
        // order mark, or UTF-16 without one (the '<?' of a declaration in
        // two bytes a character); everything else is read as UTF-8 until a
        // declaration says otherwise. false: more bytes are needed, or it
        // failed.
        bool _sniff() {
            if (_end < 4 && !_eof) {
                return false;
            }
            _sniffed = true;
            auto at = [&](size_t i) -> int { return i < _end ? uint8_t(_base[i]) : -1; };
            int b0 = at(0), b1 = at(1), b2 = at(2), b3 = at(3);
            if (b0 == 0xEF && b1 == 0xBB && b2 == 0xBF) {
                _pos = 3;
                _utf8_bom = true;
                _start = 3;
                _first_offset = 3;
                return true;
            }
            if ((b0 == 0 && b1 == 0 && ((b2 == 0xFE && b3 == 0xFF) || (b2 == 0 && b3 == 0x3C)))
                || (b0 == 0xFF && b1 == 0xFE && b2 == 0 && b3 == 0) || (b0 == 0x3C && b1 == 0 && b2 == 0 && b3 == 0)) {
                _fail(errc::unsupported_encoding, 0, "a document in UTF-32, which this reader does not read");
                return false;
            }
            if (b0 == 0x4C && b1 == 0x6F && b2 == 0xA7 && b3 == 0x94) {
                _fail(errc::unsupported_encoding, 0, "a document in EBCDIC, which this reader does not read");
                return false;
            }
            if ((b0 == 0xFE && b1 == 0xFF) || (b0 == 0xFF && b1 == 0xFE)) {
                _first_offset = 2;
                _begin_transcoding(b0 == 0xFE ? Transcode::utf16be : Transcode::utf16le, 2);
                return !_error;
            }
            if ((b0 == 0 && b1 == 0x3C && b2 == 0 && b3 == 0x3F) || (b0 == 0x3C && b1 == 0 && b2 == 0x3F && b3 == 0)) {
                _begin_transcoding(b0 == 0 ? Transcode::utf16be : Transcode::utf16le, 0);
                return !_error;
            }
            return true;
        }

        // From here on the input is in another encoding: the bytes from
        // `from` that were taken as they are become UTF-8, and what a
        // stream brings later goes through the block
        void _begin_transcoding(Transcode t, size_t from) {
            // A single byte encoding starts past the declaration, whose
            // ASCII was read as UTF-8 and stays; UTF-16 starts at the front
            // (past its byte order mark), and nothing before it is text
            // The bytes to decode: a document in memory read where they lie
            // (the text is held); a stream's are in the buffer the decoding
            // writes over, so they are copied aside (a block at most)
            const size_t n = _end - from;
            const uint8_t* src = reinterpret_cast<const uint8_t*>(_base + from);
            std::string raw;
            if (!_memory) {
                raw.assign(_base + from, n);
                src = reinterpret_cast<const uint8_t*>(raw.data());
            }
            size_t keep = t == Transcode::single || t == Transcode::multi ? from : 0;
            _origin_bytes = _original(from);
            _origin_points = _dropped_points + _code_points(_base, _base + keep);
            _origin_supplementary = _dropped_supplementary + _supplementary(_base, _base + keep);
            _raw_count = _origin_bytes;
            if (_memory) {
                _memory = false;
                // sized by the encoding: UTF-16 is at most 3 bytes of UTF-8
                // for 2 (_utf16_room); a single byte encoding's text is
                // decoded whole first, and the buffer grows to hold it
                // (_decode's _reserve: its size, or twice the room when
                // that is more). Either way the size is then raised to all
                // the room the buffer holds, the size class's or its whole
                // pages' (_size_buffer), so it ends at or past what was asked
                const size_t room = t == Transcode::single || t == Transcode::multi ? 0 : _utf16_room(n);
                _size_buffer(_buffer, std::max<size_t>(keep + room, config::io_buffer_size));
                copy_bytes(_buffer.data(), _base, keep);
                _base = _buffer.data();
            }
            _end = keep;
            if (t != Transcode::single && t != Transcode::multi) {
                _pos = 0;
                _start = 0;
            }
            _uncount();
            _transcode = t;
            _decode(src, n);
            if (_eof && _carry_size && !_deferred) {
                _deferred = error(errc::unexpected_end, _raw_count, "the document ends inside a UTF-16 character");
            }
        }

        // The UTF-8 that n bytes of UTF-16 may become: a unit of 2 bytes 3
        // at most, a pair of 4 bytes 4, and the carry of a cut character
        // (a high surrogate and its pair: 4 more)
        SGCL_INLINE_HOT static size_t _utf16_room(size_t n) noexcept {
            return n + n / 2 + 8;
        }

        void _append(const string& text) {
            _reserve(text.size());
            copy_bytes(_buffer.data() + _end, text.data(), text.size());
            _end += text.size();
        }

        // Bytes of the input's encoding appended as UTF-8
        void _decode(const uint8_t* p, size_t n) {
            if (_transcode == Transcode::single || _transcode == Transcode::multi) {
                span<const byte> bytes(reinterpret_cast<const byte*>(p), n);
                _append(_transcode == Transcode::single ? txt::decode(bytes, _single) : _multi->decode(bytes));
                _raw_count += n;
                if (_eof && _transcode == Transcode::multi) {
                    _append(_multi->finish());
                }
                return;
            }
            _reserve(_utf16_room(n));
            char* o = _buffer.data() + _end;
            bool big = _transcode == Transcode::utf16be;
            auto unit = [big](const uint8_t* q) { return big ? uint32_t(q[0]) << 8 | q[1] : uint32_t(q[1]) << 8 | q[0]; };
            size_t i = 0;
            // the carry: an odd byte, or a high surrogate waiting for its pair
            while (_carry_size && i < n) {
                _carry[_carry_size++] = p[i++];
                if (_carry_size == 2) {
                    uint32_t u = unit(_carry);
                    if (u >= 0xD800 && u < 0xDC00) {
                        continue;
                    }
                    if (u >= 0xDC00 && u < 0xE000) {
                        _lone_surrogate(o, _raw_count);
                        return;
                    }
                    o += utf8::encode(char32_t(u), o);
                    _carry_size = 0;
                    _raw_count += 2;
                } else if (_carry_size == 4) {
                    uint32_t high = unit(_carry), low = unit(_carry + 2);
                    if (low < 0xDC00 || low >= 0xE000) {
                        _lone_surrogate(o, _raw_count);
                        return;
                    }
                    o += utf8::encode(char32_t(0x10000 + ((high - 0xD800) << 10) + (low - 0xDC00)), o);
                    _carry_size = 0;
                    _raw_count += 4;
                }
            }
            while (i + 1 < n) {
                uint32_t u = unit(p + i);
                if (u < 0xD800 || u >= 0xE000) {
                    o += utf8::encode(char32_t(u), o);
                    i += 2;
                    _raw_count += 2;
                    continue;
                }
                if (u >= 0xDC00) {
                    _lone_surrogate(o, _raw_count);
                    return;
                }
                if (i + 3 >= n) {
                    break;
                }
                uint32_t low = unit(p + i + 2);
                if (low < 0xDC00 || low >= 0xE000) {
                    _lone_surrogate(o, _raw_count);
                    return;
                }
                o += utf8::encode(char32_t(0x10000 + ((u - 0xD800) << 10) + (low - 0xDC00)), o);
                i += 4;
                _raw_count += 4;
            }
            while (i < n) {
                _carry[_carry_size++] = p[i++];
            }
            _end = size_t(o - _buffer.data());
        }

        // A surrogate of UTF-16 without its pair: the text up to it is
        // read, and then the reader stops there
        SGCL_INLINE_HOT void _lone_surrogate(char* o, uint64_t at) noexcept {
            _end = size_t(o - _buffer.data());
            if (!_deferred) {
                _deferred = error(errc::invalid_character, at, "a UTF-16 surrogate without its pair");
            }
            _eof = true;
            _carry_size = 0;
        }

        // --- the finder: where a cut token ends ------------------------

        // Follows the bytes from _find_at to the end of the buffer; true
        // once the token that starts at _pos has its end there. Mirrors the
        // shape the reading of the token expects, so that it says "there"
        // when the reading will not want more; for a token that is not
        // well formed it may say so early, and the reading then fails.
        bool _find_end() noexcept {
            const char* d = _base;
            size_t e = _end;
            size_t i = _find_at;
            auto search = [&](char c) {
                auto p = static_cast<const char*>(std::memchr(d + i, c, e - i));
                i = p ? size_t(p - d) : e;
                return p != nullptr;
            };
            // a terminator of three characters (-->, ]]>) or two (?>): the
            // search goes on from two bytes back, so one cut in the middle
            // is found when the rest comes
            auto search_end = [&](const char* t, size_t n, size_t floor) {
                i = std::max(i >= n - 1 ? i - (n - 1) : 0, floor);
                for (; i + n <= e; ++i) {
                    if (std::memcmp(d + i, t, n) == 0) {
                        i += n;
                        return true;
                    }
                }
                i = std::max(i, e >= n - 1 ? e - (n - 1) : 0);
                return false;
            };
            for (;;) {
                switch (_find_state) {
                    case Find::classify: {
                        size_t n = e - _pos;
                        if (n < 1) {
                            _find_at = _pos;
                            return false;
                        }
                        if (d[_pos] != '<') {
                            _find_state = Find::text;
                            i = _pos + 1;
                            break;
                        }
                        if (n < 2) {
                            return false;
                        }
                        char c = d[_pos + 1];
                        if (c == '?') {
                            _find_state = Find::instruction;
                            i = _pos + 2;
                        } else if (c == '!') {
                            if (n < 4) {
                                return false;
                            }
                            if (d[_pos + 2] == '-' && d[_pos + 3] == '-') {
                                _find_state = Find::comment;
                                i = _pos + 4;
                            } else if (d[_pos + 2] == '[') {
                                _find_state = Find::cdata;
                                i = _pos + 3;
                            } else if (d[_pos + 2] == 'D') {
                                _find_state = Find::doctype;
                                i = _pos + 2;
                            } else {
                                _find_state = Find::found;
                            }
                        } else {
                            _find_state = Find::tag;
                            i = _pos + 1;
                        }
                        break;
                    }
                    case Find::text:
                        if (!search('<')) {
                            _find_at = i;
                            return false;
                        }
                        _find_state = Find::found;
                        break;
                    case Find::tag:
                        for (; i < e && d[i] != '>' && d[i] != '"' && d[i] != '\''; ++i) {
                        }
                        if (i == e) {
                            _find_at = i;
                            return false;
                        }
                        if (d[i] == '>') {
                            _find_state = Find::found;
                        } else {
                            _quote = d[i++];
                            _find_state = Find::tag_quote;
                        }
                        break;
                    case Find::tag_quote:
                    case Find::doctype_quote:
                    case Find::subset_quote:
                        if (!search(_quote)) {
                            _find_at = i;
                            return false;
                        }
                        ++i;
                        _find_state = _find_state == Find::tag_quote ? Find::tag
                                    : _find_state == Find::doctype_quote ? Find::doctype : Find::subset;
                        break;
                    case Find::comment:
                    case Find::subset_comment: {
                        size_t floor = _find_state == Find::comment ? _pos + 4 : 0;
                        if (!search_end("-->", 3, floor)) {
                            _find_at = i;
                            return false;
                        }
                        _find_state = _find_state == Find::comment ? Find::found : Find::subset;
                        break;
                    }
                    case Find::cdata:
                        if (!search_end("]]>", 3, _pos + 3)) {
                            _find_at = i;
                            return false;
                        }
                        _find_state = Find::found;
                        break;
                    case Find::instruction:
                    case Find::subset_instruction: {
                        size_t floor = _find_state == Find::instruction ? _pos + 2 : 0;
                        if (!search_end("?>", 2, floor)) {
                            _find_at = i;
                            return false;
                        }
                        _find_state = _find_state == Find::instruction ? Find::found : Find::subset;
                        break;
                    }
                    case Find::doctype:
                        for (; i < e && d[i] != '>' && d[i] != '"' && d[i] != '\'' && d[i] != '['; ++i) {
                        }
                        if (i == e) {
                            _find_at = i;
                            return false;
                        }
                        if (d[i] == '>') {
                            _find_state = Find::found;
                        } else if (d[i] == '[') {
                            ++i;
                            _find_state = Find::subset;
                        } else {
                            _quote = d[i++];
                            _find_state = Find::doctype_quote;
                        }
                        break;
                    case Find::subset:
                        for (; i < e && d[i] != ']' && d[i] != '"' && d[i] != '\'' && d[i] != '<'; ++i) {
                        }
                        if (i == e) {
                            _find_at = i;
                            return false;
                        }
                        if (d[i] == ']') {
                            ++i;
                            _find_state = Find::doctype;
                        } else if (d[i] == '<') {
                            if (e - i < 4) {
                                _find_at = i;
                                return false;
                            }
                            if (d[i + 1] == '!' && d[i + 2] == '-' && d[i + 3] == '-') {
                                i += 4;
                                _find_state = Find::subset_comment;
                            } else if (d[i + 1] == '?') {
                                i += 2;
                                _find_state = Find::subset_instruction;
                            } else {
                                ++i;
                            }
                        } else {
                            _quote = d[i++];
                            _find_state = Find::subset_quote;
                        }
                        break;
                    case Find::found:
                        _find_at = i;
                        return true;
                }
            }
        }

        // --- tokens ----------------------------------------------------

        Parse _token(token& out) {
            const char* d = _base;
            if (d[_pos] != '<') {
                return _character_data(out);
            }
            if (_pos + 1 >= _end) {
                return _parse_short(_pos + 1, "a tag");
            }
            char c = d[_pos + 1];
            if (c == '/') {
                return _end_tag(out);
            }
            if (c == '?') {
                return _instruction(out);
            }
            if (c == '!') {
                if (_pos + 4 > _end && !(_eof && _end - _pos >= 2)) {
                    return _parse_short(_end, "a declaration");
                }
                if (_starts(_pos, "<!--")) {
                    return _comment(out);
                }
                if (_pos + 2 < _end && d[_pos + 2] == '[') {
                    if (_pos + 9 > _end && !_eof) {
                        return Parse::more;
                    }
                    if (!_starts(_pos, "<![CDATA[")) {
                        return _parse_fail(errc::syntax, _pos, "'<![' that begins no CDATA section");
                    }
                    return _cdata(out);
                }
                if (_pos + 9 > _end && !_eof && std::string_view("<!DOCTYPE").starts_with(std::string_view(d + _pos, _end - _pos))) {
                    return Parse::more;
                }
                if (_starts(_pos, "<!DOCTYPE")) {
                    return _doctype(out);
                }
                return _parse_fail(errc::syntax, _pos, "'<!' that begins no comment, CDATA section or DOCTYPE");
            }
            return _start_tag(out);
        }

        SGCL_INLINE_HOT bool _starts(size_t i, std::string_view s) const noexcept {
            return _end - i >= s.size() && std::memcmp(_base + i, s.data(), s.size()) == 0;
        }

        SGCL_INLINE_HOT Parse _parse_short(size_t at, const char* inside) noexcept {
            return _short(at, inside) == Short ? Parse::more : Parse::failed;
        }

        Parse _parse_fail(errc code, size_t at, const std::string& what) noexcept {
            _fail(code, at, what);
            return Parse::failed;
        }

        SGCL_INLINE_HOT static Parse _status(size_t r) noexcept {
            return r == Short ? Parse::more : Parse::failed;
        }

        SGCL_INLINE_HOT static bool _bad(size_t r) noexcept {
            return r >= Short;
        }

        // White space from i
        size_t _spaces(size_t i) const noexcept {
            while (i < _end && xml_space(_base[i])) {
                ++i;
            }
            return i;
        }

        // [5] Name from i: its end; i itself when no name starts there;
        // Short when the data ends inside it; Failed for invalid UTF-8
        size_t _name(size_t i) noexcept {
            const char* d = _base;
            size_t j = i;
            if (j >= _end) {
                return _short(j, "a name");
            }
            if (uint8_t(d[j]) < 0x80) {
                if (!(XmlBytes[uint8_t(d[j])] & XmlNameStart)) {
                    return i;
                }
                ++j;
            } else {
                auto r = xml_rune(d + j, d + _end);
                if (!r.width) {
                    if (_end - j < 4 && !_eof) {
                        return Short;
                    }
                    return _failed(errc::invalid_utf8, j, "invalid UTF-8");
                }
                if (!xml_name_start(r.c)) {
                    return i;
                }
                j += r.width;
            }
            for (;;) {
                while (j < _end && (XmlBytes[uint8_t(d[j])] & XmlNameChar)) {
                    ++j;
                }
                if (j >= _end) {
                    return _eof ? j : Short;
                }
                if (uint8_t(d[j]) < 0x80) {
                    return j;
                }
                auto r = xml_rune(d + j, d + _end);
                if (!r.width) {
                    if (_end - j < 4 && !_eof) {
                        return Short;
                    }
                    return _failed(errc::invalid_utf8, j, "invalid UTF-8");
                }
                if (!xml_name_char(r.c)) {
                    return j;
                }
                j += r.width;
            }
        }

        // A reference from i (the '&'), its character appended to out: the
        // index past its ';', Short or Failed
        size_t _reference(size_t i, Chars& out) noexcept {
            const char* d = _base;
            size_t j = i + 1;
            if (j >= _end) {
                return _short(j, "a reference");
            }
            if (d[j] == '#') {
                ++j;
                if (j >= _end) {
                    return _short(j, "a reference");
                }
                bool hex = d[j] == 'x';
                j += hex;
                uint32_t v = 0;
                size_t digits = 0;
                for (;; ++j, ++digits) {
                    if (j >= _end) {
                        return _short(j, "a reference");
                    }
                    char c = d[j];
                    uint32_t k;
                    if (c >= '0' && c <= '9') {
                        k = uint32_t(c - '0');
                    } else if (hex && (c | 0x20) >= 'a' && (c | 0x20) <= 'f') {
                        k = uint32_t((c | 0x20) - 'a' + 10);
                    } else {
                        break;
                    }
                    v = std::min<uint32_t>(v * (hex ? 16 : 10) + k, 0x110000);
                }
                if (!digits || d[j] != ';') {
                    return _failed(errc::invalid_escape, i, "a character reference without its digits or its ';'");
                }
                if (!xml_char(char32_t(v))) {
                    return _failed(errc::invalid_escape, i, "a reference to a character XML does not allow: "
                        + std::string(d + i, j + 1 - i));
                }
                char buf[4];
                _add(out, buf, utf8::encode(char32_t(v), buf));
                return j + 1;
            }
            size_t n = _name(j);
            if (_bad(n)) {
                return n;
            }
            if (n == j) {
                return _failed(errc::syntax, i, "a '&' that begins no reference (write &amp;)");
            }
            if (n >= _end) {
                return _short(n, "a reference");
            }
            if (d[n] != ';') {
                return _failed(errc::syntax, i, "an entity reference without its ';'");
            }
            std::string_view name(d + j, n - j);
            char c = name == "lt" ? '<' : name == "gt" ? '>' : name == "amp" ? '&' : name == "apos" ? '\'' : name == "quot" ? '"' : 0;
            if (!c) {
                return _failed(errc::undefined_entity, i, "undefined entity &" + std::string(name) + "; (only the five of XML are known: no DTD is read)");
            }
            out.push_back(c);
            return n + 1;
        }

        // Character data up to the next '<'
        Parse _character_data(token& out) {
            const char* d = _base;
            size_t i = _pos;
            Chars& s = _scratch;
            bool plain = true;     // nothing changed yet: the text is the bytes [_pos, i)
            auto change = [&] {
                if (plain) {
                    s.clear();
                    _add(s, d + _pos, i - _pos);
                    plain = false;
                }
            };
            bool outside = _open.empty();
            size_t unchecked = i;   // the end of the last run the whole-run check refused
            for (;;) {
                size_t run = size_t(xml_text_stop(d + i, d + _end) - d);
                if (!plain) {
                    _add(s, d + i, run - i);
                }
                i = run;
                if (i >= _end) {
                    if (!_eof) {
                        return Parse::more;
                    }
                    if (_deferred) {
                        _take_deferred();
                        return Parse::failed;
                    }
                    break;
                }
                char b = d[i];
                if (b == '<') {
                    break;
                }
                if (b == '&') {
                    if (outside) {
                        return _parse_fail(errc::syntax, i, "a reference outside the root element");
                    }
                    change();
                    size_t r = _reference(i, s);
                    if (_bad(r)) {
                        return _status(r);
                    }
                    i = r;
                    continue;
                }
                if (b == '\r') {
                    // a CR LF cut between two reads needs no care: text is
                    // read again whole once the '<' after it is there
                    change();
                    s.push_back('\n');
                    i += (i + 1 < _end && d[i + 1] == '\n') ? 2 : 1;
                    continue;
                }
                if (b == ']') {
                    if (i + 2 >= _end && !_eof) {
                        return Parse::more;
                    }
                    if (i + 2 < _end && d[i + 1] == ']' && d[i + 2] == '>') {
                        return _parse_fail(errc::syntax, i, "']]>' in character data");
                    }
                    if (!plain) {
                        s.push_back(']');
                    }
                    ++i;
                    continue;
                }
                if (uint8_t(b) >= 0x80 && i >= unchecked) {
                    // the run of UTF-8 to the next byte to look at, whole
                    // when the validator takes it (0xEF, which begins
                    // U+FFFE and U+FFFF, ends it: that character is
                    // _character's); else one character at a time to the
                    // run's end, never checked again from a later byte
                    // (that is quadratic). A stream's text is read whole
                    // once the '<' after it is there, so no cut sequence
                    size_t r = size_t(xml_text_end(d + i, d + _end) - d);
                    if (r > i && sgcl::detail::utf8_valid(d + i, r - i)) {
                        if (!plain) {
                            _add(s, d + i, r - i);
                        }
                        i = r;
                        continue;
                    }
                    unchecked = r;
                }
                size_t w = _character(i);
                if (_bad(w)) {
                    return _status(w);
                }
                if (!plain) {
                    _add(s, d + i, w);
                }
                i += w;
            }
            if (outside) {
                for (size_t k = _pos; k < i; ++k) {
                    if (!xml_space(d[k])) {
                        return _parse_fail(errc::syntax, k, _root_done ? "text after the root element" : "text before the root element");
                    }
                }
            }
            out = token();
            out._kind = token_kind::text;
            out._text = plain ? _string(d + _pos, i - _pos) : _string(s);
            _pos = i;
            return Parse::done;
        }

        // The data of a comment, a CDATA section or an instruction, to the
        // terminator; the index past the terminator, Short or Failed. In a
        // comment, "--" before the end is an error.
        size_t _until(size_t i, std::string_view terminator, bool comment, Chars& s, const char* inside) noexcept {
            const char* d = _base;
            s.clear();
            for (;;) {
                size_t run = size_t(xml_plain_stop(d + i, d + _end) - d);
                _add(s, d + i, run - i);
                i = run;
                if (i >= _end) {
                    return _short(i, inside);
                }
                char b = d[i];
                if (b == terminator[0]) {
                    if (i + terminator.size() > _end) {
                        return _short(_end, inside);
                    }
                    if (std::memcmp(d + i, terminator.data(), terminator.size()) == 0) {
                        return i + terminator.size();
                    }
                    if (comment && d[i + 1] == '-') {
                        return _failed(errc::syntax, i, "'--' inside a comment");
                    }
                    s.push_back(b);
                    ++i;
                    continue;
                }
                if (b == '-' || b == '?' || b == ']') {
                    s.push_back(b);
                    ++i;
                    continue;
                }
                if (b == '\r') {
                    s.push_back('\n');
                    i += (i + 1 < _end && d[i + 1] == '\n') ? 2 : 1;
                    continue;
                }
                size_t w = _character(i);
                if (_bad(w)) {
                    return w;
                }
                _add(s, d + i, w);
                i += w;
            }
        }

        Parse _comment(token& out) {
            size_t r = _until(_pos + 4, "-->", true, _scratch, "a comment");
            if (_bad(r)) {
                return _status(r);
            }
            out = token();
            out._kind = token_kind::comment;
            out._text = _string(_scratch);
            _pos = r;
            return Parse::done;
        }

        Parse _cdata(token& out) {
            if (_open.empty()) {
                return _parse_fail(errc::syntax, _pos, "a CDATA section outside the root element");
            }
            size_t r = _until(_pos + 9, "]]>", false, _scratch, "a CDATA section");
            if (_bad(r)) {
                return _status(r);
            }
            out = token();
            out._kind = token_kind::text;
            out._cdata = true;
            out._text = _string(_scratch);
            _pos = r;
            return Parse::done;
        }

        // [16] PI: '<?' PITarget (S (Char* - (Char* '?>' Char*)))? '?>'
        Parse _instruction(token& out) {
            const char* d = _base;
            size_t i = _pos + 2;
            size_t n = _name(i);
            if (_bad(n)) {
                return _status(n);
            }
            if (n == i) {
                return _parse_fail(errc::syntax, i, "a processing instruction without a target");
            }
            std::string_view target(d + i, n - i);
            if (target.size() == 3 && (target[0] | 0x20) == 'x' && (target[1] | 0x20) == 'm' && (target[2] | 0x20) == 'l') {
                if (target == "xml" && _first && _pos == _start) {
                    return _declaration(out, n);
                }
                return _parse_fail(errc::syntax, _pos, target == "xml" ? "an XML declaration that is not at the very start of the document"
                                                                          : "the target '" + std::string(target) + "' is reserved");
            }
            if (target.find(':') != std::string_view::npos) {
                return _parse_fail(errc::syntax, i, "a colon in the target of an instruction (Namespaces in XML)");
            }
            string name = _string(target.data(), target.size());
            size_t k = n;
            if (k >= _end) {
                return _parse_short(k, "an instruction");
            }
            if (d[k] != '?' && !xml_space(d[k])) {
                return _parse_fail(errc::syntax, k, "no white space after the target of an instruction");
            }
            k = _spaces(k);
            size_t r = _until(k, "?>", false, _scratch, "an instruction");
            if (_bad(r)) {
                return _status(r);
            }
            out = token();
            out._kind = token_kind::instruction;
            out._name = name;
            out._text = _string(_scratch);
            _pos = r;
            return Parse::done;
        }

        // [23] XMLDecl: '<?xml' VersionInfo EncodingDecl? SDDecl? S? '?>'
        Parse _declaration(token& out, size_t i) {
            const char* d = _base;
            // read only once the whole of it is there: a value cut by the
            // end of the data must not look like a declaration without it
            const size_t stop = std::string_view(d + i, _end - i).find("?>");
            if (stop == std::string_view::npos) {
                return _parse_short(_end, "the XML declaration");
            }
            // and it ends at the first "?>", where the finder ends it (no
            // value of it may hold a '?'): a quote not closed before it is
            // an error, never a wait for more, which made the finder find
            // that end again on every read of a stream (the token scanned
            // once a read: quadratic, fix-fuzz-five 2)
            const size_t last = i + stop;
            size_t content = _spaces(i);
            auto pseudo = [&](size_t& k, std::string_view name, std::string_view& value) -> size_t {
                // S name S? = S? quoted; returns 1 if there, 0 if absent
                size_t s = _spaces(k);
                if (s >= _end) {
                    return _short(s, "the XML declaration");
                }
                if (!_starts(s, name)) {
                    return 0;
                }
                if (s == k) {
                    return _failed(errc::syntax, s, "no white space before '" + std::string(name) + "' in the XML declaration");
                }
                size_t j = _spaces(s + name.size());
                if (j >= _end) {
                    return _short(j, "the XML declaration");
                }
                if (d[j] != '=') {
                    return _failed(errc::syntax, j, "'=' expected after '" + std::string(name) + "' in the XML declaration");
                }
                j = _spaces(j + 1);
                if (j >= _end) {
                    return _short(j, "the XML declaration");
                }
                char q = d[j];
                if (q != '"' && q != '\'') {
                    return _failed(errc::syntax, j, "a value in quotes expected in the XML declaration");
                }
                auto close = static_cast<const char*>(std::memchr(d + j + 1, q, last - j - 1));
                if (!close) {
                    return _failed(errc::syntax, j, "a value in the XML declaration without its closing quote before '?>'");
                }
                value = std::string_view(d + j + 1, size_t(close - d) - j - 1);
                k = size_t(close - d) + 1;
                return 1;
            };
            size_t k = i;
            std::string_view version, encoding, standalone;
            size_t r = pseudo(k, "version", version);
            if (_bad(r)) {
                return _status(r);
            }
            if (!r) {
                return _parse_fail(errc::syntax, _spaces(k), "the XML declaration without its version");
            }
            bool digits = version.size() > 2 && std::all_of(version.begin() + 2, version.end(), [](char c) { return c >= '0' && c <= '9'; });
            if (!version.starts_with("1.") || !digits) {
                return _parse_fail(errc::syntax, i, "a version that is not 1.x: '" + std::string(version) + "'");
            }
            r = pseudo(k, "encoding", encoding);
            if (_bad(r)) {
                return _status(r);
            }
            if (r) {
                bool valid = !encoding.empty() && ((encoding[0] | 0x20) >= 'a' && (encoding[0] | 0x20) <= 'z');
                for (char c : encoding) {
                    valid = valid && (((c | 0x20) >= 'a' && (c | 0x20) <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-');
                }
                if (!valid) {
                    return _parse_fail(errc::syntax, k - 1 - encoding.size(), "not the name of an encoding: '" + std::string(encoding) + "'");
                }
            }
            r = pseudo(k, "standalone", standalone);
            if (_bad(r)) {
                return _status(r);
            }
            if (r && standalone != "yes" && standalone != "no") {
                return _parse_fail(errc::syntax, k - 1 - standalone.size(), "standalone is 'yes' or 'no', not '" + std::string(standalone) + "'");
            }
            size_t e = _spaces(k);
            if (e + 2 > _end) {
                return _parse_short(_end, "the XML declaration");
            }
            if (d[e] != '?' || d[e + 1] != '>') {
                return _parse_fail(errc::syntax, e, "'?>' expected to end the XML declaration");
            }
            out = token();
            out._kind = token_kind::instruction;
            out._name = string("xml");
            out._text = _line_ends(d + content, e - content);
            size_t after = e + 2;
            if (!encoding.empty()) {
                auto switched = _declared(encoding, _pos, after);
                if (switched == Parse::failed) {
                    return switched;
                }
            }
            _pos = after;
            return Parse::done;
        }

        // The encoding a declaration names, against the one the document
        // was found in: UTF-8 and UTF-16 as they are, a single byte
        // encoding of txt (27 of them) from the byte after the declaration
        // on, anything else unsupported_encoding
        Parse _declared(std::string_view name, size_t at, size_t after) {
            auto lower = [](std::string_view s) {
                std::string l(s);
                for (auto& c : l) {
                    c = char(c >= 'A' && c <= 'Z' ? c + 32 : c);
                }
                return l;
            };
            std::string n = lower(name);
            bool utf16 = n == "utf-16" || n == "utf-16le" || n == "utf-16be" || n == "ucs-2" || n == "iso-10646-ucs-2";
            bool utf8 = n == "utf-8" || n == "utf8";
            if (_transcode == Transcode::utf16le || _transcode == Transcode::utf16be) {
                if (!utf16) {
                    return _parse_fail(errc::unsupported_encoding, at, "the declaration names " + std::string(name) + " for a document in UTF-16");
                }
                return Parse::done;
            }
            if (utf8) {
                return Parse::done;
            }
            if (utf16) {
                return _parse_fail(errc::unsupported_encoding, at, "a document declared UTF-16 without the byte order mark UTF-16 needs");
            }
            if (_utf8_bom) {
                return _parse_fail(errc::unsupported_encoding, at, "the declaration names " + std::string(name) + " for a document with the byte order mark of UTF-8");
            }
            // the names as IANA has them: XML means ISO-8859-1 and US-ASCII
            // by theirs, where txt::encoding_from_name reads them as the
            // WHATWG does, as windows-1252 (DESIGN 540, decision 4)
            // A multi byte encoding of txt is known by name only where the
            // program included its tables (sgcl/txt/encodings/)
            auto e = txt::detail::encoding_from_iana_name(string(name));
            bool single = e && (txt::detail::single_byte(*e) || *e == txt::encoding::ascii || *e == txt::encoding::latin1);
            bool multi = e && txt::detail::multi_byte(*e);
            if (!single && !multi) {
                return _parse_fail(errc::unsupported_encoding, at, "an encoding this reader does not read: " + std::string(name));
            }
            if (multi) {
                _multi.emplace(*e);
                _begin_transcoding(Transcode::multi, after);
            } else {
                _single = *e;
                _begin_transcoding(Transcode::single, after);
            }
            return _error ? Parse::failed : Parse::done;
        }

        // [40] STag, [44] EmptyElemTag
        Parse _start_tag(token& out) {
            const char* d = _base;
            size_t i = _pos + 1;
            size_t n = _name(i);
            if (_bad(n)) {
                return _status(n);
            }
            if (n == i) {
                return _parse_fail(errc::syntax, i, "a '<' that begins no tag (write &lt;)");
            }
            if (_open.empty() && _root_done) {
                return _parse_fail(errc::syntax, _pos, "a second root element");
            }
            size_t name_end = n;
            _attributes.clear();
            _attribute_at.clear();
            bool self = false;
            i = n;
            for (;;) {
                size_t s = _spaces(i);
                if (s >= _end) {
                    return _parse_short(s, "a tag");
                }
                char c = d[s];
                if (c == '>') {
                    i = s + 1;
                    break;
                }
                if (c == '/') {
                    if (s + 1 >= _end) {
                        return _parse_short(s + 1, "a tag");
                    }
                    if (d[s + 1] != '>') {
                        return _parse_fail(errc::syntax, s, "'/' not followed by '>' in a tag");
                    }
                    self = true;
                    i = s + 2;
                    break;
                }
                size_t a = _name(s);
                if (_bad(a)) {
                    return _status(a);
                }
                if (a == s) {
                    return _parse_fail(errc::syntax, s, "an attribute's name expected in the tag");
                }
                if (s == i) {
                    return _parse_fail(errc::syntax, s, "no white space before an attribute");
                }
                size_t j = _spaces(a);
                if (j >= _end) {
                    return _parse_short(j, "a tag");
                }
                if (d[j] != '=') {
                    return _parse_fail(errc::syntax, j, "an attribute without '=' and its value");
                }
                j = _spaces(j + 1);
                if (j >= _end) {
                    return _parse_short(j, "a tag");
                }
                char q = d[j];
                if (q != '"' && q != '\'') {
                    return _parse_fail(errc::syntax, j, "an attribute's value without quotes");
                }
                size_t v = _value(j + 1, q);
                if (_bad(v)) {
                    return _status(v);
                }
                _attributes.push_back(attr{_string(d + s, a - s), _string(_scratch), string()});
                _attribute_at.push_back(s);
                i = v;
            }
            if (_open.size() >= _options.max_depth) {
                return _parse_fail(errc::depth_limit, _pos, "elements nested deeper than options.max_depth ("
                    + std::to_string(_options.max_depth) + ")");
            }
            if (!_namespaces(_pos + 1, name_end)) {
                return Parse::failed;
            }
            out = token();
            out._kind = token_kind::start_element;
            auto& top = _open.back();
            out._name = top.name;
            out._local = top.local;
            out._uri = top.uri;
            if (!_attributes.empty()) {
                out._attributes = sgcl::detail::CollectedArray<attr>::copied(_attributes.data(), _attributes.size());
            }
            _close_pending = self;
            _pos = i;
            return Parse::done;
        }

        // [10] AttValue from i (past the quote q), normalized (3.3.3) into
        // _scratch: the index past the closing quote, Short or Failed
        size_t _value(size_t i, char q) noexcept {
            const char* d = _base;
            Chars& s = _scratch;
            s.clear();
            for (;;) {
                size_t run = size_t(xml_value_stop(d + i, d + _end) - d);
                _add(s, d + i, run - i);
                i = run;
                if (i >= _end) {
                    return _short(i, "an attribute's value");
                }
                char b = d[i];
                if (b == q) {
                    return i + 1;
                }
                if (b == '"' || b == '\'') {
                    s.push_back(b);
                    ++i;
                    continue;
                }
                if (b == '<') {
                    return _failed(errc::syntax, i, "'<' in an attribute's value (write &lt;)");
                }
                if (b == '&') {
                    size_t r = _reference(i, s);
                    if (_bad(r)) {
                        return r;
                    }
                    i = r;
                    continue;
                }
                if (b == '\t' || b == '\n') {
                    s.push_back(' ');
                    ++i;
                    continue;
                }
                if (b == '\r') {
                    s.push_back(' ');
                    i += (i + 1 < _end && d[i + 1] == '\n') ? 2 : 1;
                    continue;
                }
                size_t w = _character(i);
                if (_bad(w)) {
                    return w;
                }
                _add(s, d + i, w);
                i += w;
            }
        }

        // The prefix of a QName, or an empty view
        SGCL_INLINE_HOT static std::string_view _prefix(std::string_view qname) noexcept {
            auto c = qname.find(':');
            return c == std::string_view::npos ? std::string_view() : qname.substr(0, c);
        }

        // The namespace a prefix is bound to here; nullopt when none
        optional<string> _lookup(std::string_view prefix) {
            if (prefix.empty()) {
                return _default < 0 ? string() : _bindings[size_t(_default)].uri;
            }
            if (prefix == "xml") {
                return string(XmlNamespace);
            }
            if (prefix == "xmlns") {
                return string(XmlnsNamespace);
            }
            if (_prefixes.empty()) {
                return nullopt;
            }
            // by the view (string's hash and equality are transparent): a
            // string made only to be looked up was a managed string per
            // prefixed name past the cache's few (Q1)
            auto p = _prefixes.find(prefix);
            if (p == _prefixes.end()) {
                return nullopt;
            }
            return _bindings[size_t(p->second)].uri;
        }

        // Namespaces in XML 1.0 over the tag just read: the declarations
        // among its attributes bound, the names checked as QNames, the
        // element and its attributes given their namespaces, attributes
        // unique by name and by namespace and local name; the element
        // opened
        bool _namespaces(size_t name_at, size_t name_end) {
            std::string_view qname(_base + name_at, name_end - name_at);
            if (!xml_qname_of_name(qname)) {
                _fail(errc::syntax, name_at, "'" + std::string(qname) + "' is not a qualified name (Namespaces in XML)");
                return false;
            }
            if (_prefix(qname) == "xmlns") {
                _fail(errc::syntax, name_at, "an element with the prefix xmlns");
                return false;
            }
            size_t count = _attributes.size();
            // unique by name (XML 1.0, 3.1)
            if (count > 1 && !_unique(false)) {
                return false;
            }
            uint32_t declared = 0;
            for (size_t k = 0; k < count; ++k) {
                auto& a = _attributes[k];
                std::string_view n = a.name.as_string_view();
                if (!xml_qname_of_name(n)) {
                    _fail(errc::syntax, _attribute_at[k], "'" + std::string(n) + "' is not a qualified name (Namespaces in XML)");
                    return false;
                }
                bool default_declaration = n == "xmlns";
                if (!default_declaration && _prefix(n) != "xmlns") {
                    continue;
                }
                std::string_view prefix = default_declaration ? std::string_view() : n.substr(6);
                if (const char* wrong = xml_declaration_wrong(n, a.value.as_string_view())) {
                    _fail(errc::syntax, _attribute_at[k], wrong);
                    return false;
                }
                XmlBinding b;
                b.prefix = default_declaration ? string() : _string(prefix.data(), prefix.size());
                b.uri = a.value;
                int32_t index = int32_t(_bindings.size());
                if (default_declaration) {
                    b.previous = _default;
                    _default = index;
                } else {
                    auto p = _prefixes.find(b.prefix);
                    b.previous = p == _prefixes.end() ? -1 : p->second;
                    _prefixes.insert_or_assign(b.prefix, index);
                }
                _bindings.push_back(std::move(b));
                ++declared;
            }
            // the element is opened once its tag is found good: an error
            // in the tag has the path of the element around it
            XmlOpen open;
            open.bindings = declared;
            open.name = _string(qname.data(), qname.size());
            auto prefix = _prefix(qname);
            open.local = prefix.empty() ? open.name : _string(qname.data() + prefix.size() + 1, qname.size() - prefix.size() - 1);
            auto uri = _lookup(prefix);
            if (!uri) {
                _fail(errc::syntax, name_at, "the prefix '" + std::string(prefix) + "' is not declared");
                return false;
            }
            open.uri = *uri;
            bool prefixed = false;
            for (size_t k = 0; k < count; ++k) {
                auto& a = _attributes[k];
                std::string_view n = a.name.as_string_view();
                auto p = _prefix(n);
                if (n == "xmlns") {
                    a.namespace_uri = string(XmlnsNamespace);
                } else if (!p.empty()) {
                    auto u = _lookup(p);
                    if (!u) {
                        _fail(errc::syntax, _attribute_at[k], "the prefix '" + std::string(p) + "' is not declared");
                        return false;
                    }
                    a.namespace_uri = *u;
                    prefixed = prefixed || p != "xmlns";
                }
            }
            // unique by namespace and local name (Namespaces in XML, 6.3)
            if (prefixed && !_unique(true)) {
                return false;
            }
            _open.push_back(std::move(open));
            return true;
        }

        // No two attributes of the tag alike: by name, or by namespace and
        // local name. Pairwise for a few, through a table for more, so that
        // a tag of a hundred thousand attributes is not 10^10 comparisons.
        // The table holds the attributes' indexes (4 bytes a slot, a power
        // of two of at least 1.5 slots an attribute, unmanaged, made once
        // for the call) and compares the attributes' own strings: no copy
        // of a key (the set of copies this replaced held a managed string
        // and the set's slots per attribute, Q1). The hash is the strings'
        // own, keyed per process (string::hash, kept in the string), the
        // namespace's and the local name's through the keyed hash again,
        // so which keys share a slot is not known outside the process. The
        // attributes go in in document order: the one reported is the first
        // whose key came before.
        bool _unique(bool expanded) noexcept {
            size_t count = _attributes.size();
            auto local = [&](size_t k) noexcept {
                auto n = _attributes[k].name.as_string_view();
                auto c = n.find(':');
                return c == std::string_view::npos ? n : n.substr(c + 1);
            };
            auto equal = [&](size_t k, size_t m) noexcept {
                if (!expanded) {
                    return _attributes[k].name.as_string_view() == _attributes[m].name.as_string_view();
                }
                return _attributes[k].namespace_uri.as_string_view() == _attributes[m].namespace_uri.as_string_view() && local(k) == local(m);
            };
            auto duplicate = [&](size_t k) {
                _fail(errc::duplicate_key, _attribute_at[k], expanded
                    ? "two attributes of one namespace and local name: " + std::string(_attributes[k].name.as_string_view())
                    : "the attribute " + std::string(_attributes[k].name.as_string_view()) + " twice in one tag");
                return false;
            };
            if (count <= 16) {
                for (size_t k = 1; k < count; ++k) {
                    for (size_t m = 0; m < k; ++m) {
                        if (expanded && (_attributes[k].namespace_uri.empty() || _attributes[m].namespace_uri.empty())) {
                            continue;
                        }
                        if (equal(k, m)) {
                            return duplicate(k);
                        }
                    }
                }
                return true;
            }
            auto hash = [&](size_t k) noexcept -> size_t {
                if (!expanded) {
                    return _attributes[k].name.hash();
                }
                const uint64_t parts[2] = {uint64_t(_attributes[k].namespace_uri.hash()), uint64_t(string::hash_of(local(k)))};
                return size_t(hash_bytes(parts, sizeof parts)) * size_t(0x9E3779B97F4A7C15ull);
            };
            unsigned bits = 1;
            while ((size_t(1) << bits) < count + count / 2) {
                ++bits;
            }
            // the first attribute whose key is in the table already; count
            // when none. A slot holds an index + 1, 0 when empty; the high
            // bits of the hash pick it (string::hash and the mix above
            // multiply by an odd constant, so they carry every bit's change)
            auto first = [&](auto slot) noexcept {
                using Slot = decltype(slot);
                std::vector<Slot> table(size_t(1) << bits);
                const size_t mask = table.size() - 1;
                for (size_t k = 0; k < count; ++k) {
                    if (expanded && _attributes[k].namespace_uri.empty()) {
                        continue;
                    }
                    for (size_t i = hash(k) >> (sizeof(size_t) * 8 - bits);; i = (i + 1) & mask) {
                        if (!table[i]) {
                            table[i] = Slot(k + 1);
                            break;
                        }
                        if (equal(size_t(table[i]) - 1, k)) {
                            return k;
                        }
                    }
                }
                return count;
            };
            size_t k = count < size_t(UINT32_MAX) ? first(uint32_t()) : first(size_t());
            return k == count || duplicate(k);
        }

        // [42] ETag
        Parse _end_tag(token& out) noexcept {
            const char* d = _base;
            size_t i = _pos + 2;
            size_t n = _name(i);
            if (_bad(n)) {
                return _status(n);
            }
            if (n == i) {
                return _parse_fail(errc::syntax, i, "'</' that begins no end tag");
            }
            size_t s = _spaces(n);
            if (s >= _end) {
                return _parse_short(s, "an end tag");
            }
            if (d[s] != '>') {
                return _parse_fail(errc::syntax, s, "an end tag with more than its name");
            }
            std::string_view name(d + i, n - i);
            if (_open.empty()) {
                return _parse_fail(errc::mismatched_tag, _pos, "</" + std::string(name) + "> with no element open");
            }
            if (_open.back().name.as_string_view() != name) {
                return _parse_fail(errc::mismatched_tag, _pos, "</" + std::string(name) + "> closes <" + std::string(_open.back().name.as_string_view()) + ">");
            }
            _pos = s + 1;
            _end_element(out);
            return Parse::done;
        }

        // The end of the element on the top: its token, its bindings gone
        void _end_element(token& out) noexcept {
            auto& top = _open.back();
            out = token();
            out._kind = token_kind::end_element;
            out._name = top.name;
            out._local = top.local;
            out._uri = top.uri;
            for (uint32_t k = 0; k < top.bindings; ++k) {
                auto& b = _bindings.back();
                if (b.prefix.empty()) {
                    _default = b.previous;
                } else if (b.previous < 0) {
                    _prefixes.erase(b.prefix);
                } else {
                    _prefixes.insert_or_assign(b.prefix, b.previous);
                }
                _bindings.pop_back();
            }
            _open.pop_back();
            if (_open.empty()) {
                _root_done = true;
            }
        }

        // [28] doctypedecl: its shape checked, its internal subset skipped
        // over (never interpreted), the whole passed on as a token
        Parse _doctype(token& out) {
            const char* d = _base;
            if (_doctype_seen || _root_done || !_open.empty()) {
                return _parse_fail(errc::syntax, _pos, _doctype_seen ? "a second DOCTYPE declaration" : "a DOCTYPE declaration after the root element's start");
            }
            size_t i = _pos + 9;
            size_t s = _spaces(i);
            if (s >= _end) {
                return _parse_short(s, "the DOCTYPE declaration");
            }
            if (s == i) {
                return _parse_fail(errc::syntax, i, "no white space after <!DOCTYPE");
            }
            size_t content = s;
            size_t n = _name(s);
            if (_bad(n)) {
                return _status(n);
            }
            if (n == s) {
                return _parse_fail(errc::syntax, s, "the DOCTYPE declaration without the root element's name");
            }
            if (!xml_qname_of_name(std::string_view(d + s, n - s))) {
                return _parse_fail(errc::syntax, s, "the DOCTYPE's name is not a qualified name (Namespaces in XML)");
            }
            string name = _string(d + s, n - s);
            i = _spaces(n);
            if (i >= _end) {
                return _parse_short(i, "the DOCTYPE declaration");
            }
            if (i > n && (_starts(i, "SYSTEM") || _starts(i, "PUBLIC"))) {
                size_t r = _external_id(i);
                if (_bad(r)) {
                    return _status(r);
                }
                i = _spaces(r);
            } else if (i + 6 > _end && !_eof && (std::string_view("SYSTEM").starts_with(std::string_view(d + i, _end - i))
                                                || std::string_view("PUBLIC").starts_with(std::string_view(d + i, _end - i)))) {
                return Parse::more;
            }
            if (i >= _end) {
                return _parse_short(i, "the DOCTYPE declaration");
            }
            if (d[i] == '[') {
                size_t r = _subset(i + 1);
                if (_bad(r)) {
                    return _status(r);
                }
                i = _spaces(r);
                if (i >= _end) {
                    return _parse_short(i, "the DOCTYPE declaration");
                }
            }
            if (d[i] != '>') {
                return _parse_fail(errc::syntax, i, "'>' expected to end the DOCTYPE declaration");
            }
            size_t last = i;
            while (last > content && xml_space(d[last - 1])) {
                --last;
            }
            out = token();
            out._kind = token_kind::doctype;
            out._name = name;
            out._text = _line_ends(d + content, last - content);
            _doctype_seen = true;
            _pos = i + 1;
            return Parse::done;
        }

        // A quoted literal from i: the index past it. A public identifier's
        // characters are the few [13] allows.
        size_t _literal(size_t i, bool pubid) noexcept {
            const char* d = _base;
            if (i >= _end) {
                return _short(i, "a literal");
            }
            char q = d[i];
            if (q != '"' && q != '\'') {
                return _failed(errc::syntax, i, "a literal in quotes expected");
            }
            for (size_t k = i + 1;;) {
                if (k >= _end) {
                    return _short(k, "a literal");
                }
                char c = d[k];
                if (c == q) {
                    return k + 1;
                }
                if (pubid) {
                    bool ok = c == ' ' || c == '\r' || c == '\n' || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')
                           || std::string_view("-'()+,./:=?;!*#@$_%").find(c) != std::string_view::npos;
                    if (!ok) {
                        return _failed(errc::syntax, k, "a character a public identifier cannot hold");
                    }
                    ++k;
                    continue;
                }
                size_t w = _character(k);
                if (_bad(w)) {
                    return w;
                }
                k += w;
            }
        }

        // [75] ExternalID: SYSTEM "literal" | PUBLIC "pubid" "literal"
        size_t _external_id(size_t i) noexcept {
            bool pub = _starts(i, "PUBLIC");
            size_t k = i + 6;
            size_t s = _spaces(k);
            if (s >= _end) {
                return _short(s, "the DOCTYPE declaration");
            }
            if (s == k) {
                return _failed(errc::syntax, k, "no white space after SYSTEM or PUBLIC");
            }
            k = s;
            if (pub) {
                k = _literal(k, true);
                if (_bad(k)) {
                    return k;
                }
                s = _spaces(k);
                if (s >= _end) {
                    return _short(s, "the DOCTYPE declaration");
                }
                if (s == k) {
                    return _failed(errc::syntax, k, "no white space between the public and the system identifier");
                }
                k = s;
            }
            return _literal(k, false);
        }

        // The internal subset from i: markup declarations, parameter
        // entity references, comments and instructions, each skipped by
        // its shape — a declaration to its '>' outside quotes — to the ']'
        // that closes it. Nothing is interpreted.
        size_t _subset(size_t i) noexcept {
            const char* d = _base;
            for (;;) {
                i = _spaces(i);
                if (i >= _end) {
                    return _short(i, "the DOCTYPE's internal subset");
                }
                char c = d[i];
                if (c == ']') {
                    return i + 1;
                }
                if (c == '%') {
                    size_t n = _name(i + 1);
                    if (_bad(n)) {
                        return n;
                    }
                    if (n == i + 1) {
                        return _failed(errc::syntax, i, "'%' that begins no parameter entity reference");
                    }
                    if (n >= _end) {
                        return _short(n, "the DOCTYPE's internal subset");
                    }
                    if (d[n] != ';') {
                        return _failed(errc::syntax, n, "a parameter entity reference without its ';'");
                    }
                    i = n + 1;
                    continue;
                }
                if (c != '<') {
                    return _failed(errc::syntax, i, "a character the DOCTYPE's internal subset cannot hold here");
                }
                if (i + 4 > _end) {
                    return _short(_end, "the DOCTYPE's internal subset");
                }
                if (_starts(i, "<!--")) {
                    size_t r = _until(i + 4, "-->", true, _scratch, "a comment");
                    if (_bad(r)) {
                        return r;
                    }
                    i = r;
                    continue;
                }
                if (d[i + 1] == '?') {
                    size_t n = _name(i + 2);
                    if (_bad(n)) {
                        return n;
                    }
                    if (n == i + 2) {
                        return _failed(errc::syntax, i + 2, "a processing instruction without a target");
                    }
                    std::string_view target(d + i + 2, n - i - 2);
                    if (target.size() == 3 && (target[0] | 0x20) == 'x' && (target[1] | 0x20) == 'm' && (target[2] | 0x20) == 'l') {
                        return _failed(errc::syntax, i, "the target '" + std::string(target) + "' is reserved");
                    }
                    if (n < _end && d[n] != '?' && !xml_space(d[n])) {
                        return _failed(errc::syntax, n, "no white space after the target of an instruction");
                    }
                    size_t r = _until(n, "?>", false, _scratch, "an instruction");
                    if (_bad(r)) {
                        return r;
                    }
                    i = r;
                    continue;
                }
                if (d[i + 1] != '!') {
                    return _failed(errc::syntax, i, "a markup declaration expected in the DOCTYPE's internal subset");
                }
                size_t n = _name(i + 2);
                if (_bad(n)) {
                    return n;
                }
                std::string_view keyword(d + i + 2, n - i - 2);
                if (keyword != "ELEMENT" && keyword != "ATTLIST" && keyword != "ENTITY" && keyword != "NOTATION") {
                    return _failed(errc::syntax, i, "'<!" + std::string(keyword) + "' is no markup declaration");
                }
                if (n >= _end) {
                    return _short(n, "a markup declaration");
                }
                if (!xml_space(d[n])) {
                    return _failed(errc::syntax, n, "no white space after <!" + std::string(keyword));
                }
                size_t k = n;
                for (;;) {
                    if (k >= _end) {
                        return _short(k, "a markup declaration");
                    }
                    char b = d[k];
                    if (b == '>') {
                        break;
                    }
                    if (b == '"' || b == '\'') {
                        k = _literal(k, false);
                        if (_bad(k)) {
                            return k;
                        }
                        continue;
                    }
                    if (b == '<') {
                        return _failed(errc::syntax, k, "'<' inside a markup declaration");
                    }
                    size_t w = _character(k);
                    if (_bad(w)) {
                        return w;
                    }
                    k += w;
                }
                i = k + 1;
            }
        }

        // --- state -----------------------------------------------------

        options _options;
        string _text;                        // the document in memory, read where it lies
        vector<char> _buffer;                // or the buffer a stream is read into
        const char* _base = nullptr;         // the one of the two being read
        size_t _pos = 0;                     // where the next token starts
        size_t _end = 0;                     // the end of the data
        size_t _start = 0;                   // where the document starts (past a byte order mark)
        bool _memory = false;
        bool _eof = false;
        bool _sniffed = false;
        bool _utf8_bom = false;
        uint64_t _first_offset = 0;          // first_offset(): past a byte order mark
        bool _first = true;                  // nothing read yet: an XML declaration may come
        bool _doctype_seen = false;
        bool _root_done = false;
        bool _ended = false;
        bool _close_pending = false;         // <a/> was read: its end comes next

        optional<error> _error;
        optional<error> _deferred;           // the stream's failure, reported where the data ends

        // positions of what was dropped from the front of the buffer
        uint64_t _dropped = 0;
        uint64_t _lines = 0;
        uint64_t _column = 0;

        // another encoding turned into UTF-8
        Transcode _transcode = Transcode::none;
        txt::encoding _single = txt::encoding::utf8;
        optional<txt::decoder> _multi;       // made where a declaration names a multi byte encoding
        tracked_ptr<array<byte, config::io_buffer_size>> _raw;
        uint8_t _carry[4] {};
        uint8_t _carry_size = 0;
        uint64_t _raw_count = 0;             // bytes of the input decoded
        uint64_t _origin_bytes = 0;          // the input's byte where the other encoding starts
        uint64_t _origin_points = 0;         // the code points of UTF-8 before it
        uint64_t _origin_supplementary = 0;
        uint64_t _dropped_points = 0;
        uint64_t _dropped_supplementary = 0;
        // what _original counted last: the buffer's bytes [0, _counted_at)
        // hold _counted_points characters, _counted_supplementary of them
        // past U+FFFF
        mutable size_t _counted_at = 0;
        mutable uint64_t _counted_points = 0;
        mutable uint64_t _counted_supplementary = 0;

        // the finder
        bool _waiting = false;
        size_t _waited_end = 0;
        Find _find_state = Find::classify;
        size_t _find_at = 0;
        char _quote = 0;

        // the elements open and the namespaces in scope
        vector<XmlOpen> _open;
        vector<XmlBinding> _bindings;
        map<string, int32_t> _prefixes;
        int32_t _default = -1;

        // scratch of one token, and the places of a tag's attributes: in
        // the scanner's mode (make_counted), counted in a reader's state so
        // that a reader let go of after a long token brings its cycle (RULES
        // 3.6 e); the scratch's room past KeepRoom (64 KiB) given back
        // between tokens, both where the work ends (let_go_room;
        // EncodingCountedHolders.AnXmlReadersScratchIsCounted,
        // AnXmlReaderReadToItsEndGivesItsScratchBack)
        Chars _scratch;
        vector<attr> _attributes;
        ElementBlock<size_t> _attribute_at;
        dynamic_array<string> _cache;
    };
}
