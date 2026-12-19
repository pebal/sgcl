//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/handle_word.h>

#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/array.h>
#include <sgcl/async/generator.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/core/generator.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/detail/bytes.h>
#include <sgcl/io/detail/tables.h>
#include <sgcl/io/error.h>
#include <sgcl/io/family.h>
#include <sgcl/io/mixin/reader.h>
#include <sgcl/io/mixin/writer.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/writer.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <utility>

namespace sgcl::inline v1::io {
    // Buffering over any reader or writer (bufio): the stream is read in
    // blocks of config::io_buffer_size (8 KB) into a managed array held by
    // a tracked_ptr, one object without a header, config::page_size /
    // config::io_buffer_size of them on a page; the buffered reader hands out lines
    // and prefixes as slices of that block (slice.h): nothing allocated
    // per line, and the slice holds the block, so a line kept past the
    // next read is never freed memory; but the reader reuses the block
    // for the next lines, so its characters are those of a later line by
    // then: a line kept across reads is copied first (`string(line)`).

    namespace detail {
        class BufferedReaderState;
        class BufferedWriterState;
    }

    // A reader with a buffer in front of r: read() takes from the buffer
    // and refills it from r when empty (a read larger than the buffer
    // goes to r directly). read_line and read_until return the token as
    // a slice of the block, holding it: valid as long as the slice is
    // kept, its characters those of the moment it was made (the reader
    // reuses the block for the next lines, so a slice kept across reads
    // is copied first: `string(line)`). A line longer than the block is
    // assembled in a vector the reader owns, and the slice is of that
    // vector's buffer, held likewise; set_max_line bounds it (none by
    // default: a file is trusted; a reader over a socket sets one), a
    // longer line being errc::line_too_long, skipped whole: the next read
    // starts after its delimiter, which the reader reads on to, dropping
    // what it reads, when it has not come yet. The line comes without its
    // "\n" (and "\r\n"); read_until's token keeps its delimiter, as Go's
    // ReadString does, so that "a,b," is told from "a,b"; the last token
    // of a stream that does not end in one is a token too (without it);
    // nullopt is the end of the stream.
    //
    // The state of a buffered reader, the object its handles share
    // (io::buffered_reader below); the library's own readers (a
    // connection's read_line) hold it directly.
    namespace detail {
    class BufferedReaderState final {
        // ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
        static void _abi_layout() noexcept {
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winvalid-offsetof"
            static_assert(sizeof(BufferedReaderState) == 144);
            static_assert(alignof(BufferedReaderState) == 8);
            static_assert(offsetof(BufferedReaderState, _reader) == 0);
            static_assert(offsetof(BufferedReaderState, _block) == 24);
            static_assert(offsetof(BufferedReaderState, _data) == 32);
            static_assert(offsetof(BufferedReaderState, _begin) == 40);
            static_assert(offsetof(BufferedReaderState, _end) == 48);
            static_assert(offsetof(BufferedReaderState, _long) == 56);
            static_assert(offsetof(BufferedReaderState, _max_line) == 80);
            static_assert(offsetof(BufferedReaderState, _error) == 88);
            static_assert(offsetof(BufferedReaderState, _scan_at) == 128);
            static_assert(offsetof(BufferedReaderState, _scan_mask) == 136);
#pragma GCC diagnostic pop
        }
#endif
        // ABI layout end
    public:
        SGCL_INLINE_HOT explicit BufferedReaderState(const io::reader& r) noexcept
        : _reader(r), _block(make_tracked<detail::IoBlock>()), _data(_block->data()) {
        }

        // Not copied: a copy would share the block with a position of its
        // own, and each would read over what the other refills; the
        // handles share one
        BufferedReaderState(const BufferedReaderState&) = delete;
        BufferedReaderState& operator=(const BufferedReaderState&) = delete;

        expected<size_t, error> read(span<byte> out) {
            if (out.empty()) {
                return 0;
            }
            if (buffered() == 0) {
                if (out.size() >= config::io_buffer_size && !detail::reads_through_async(_reader, out.size())) {
                    return _reader.read(out);   // straight into the caller's memory; a source that bounces refills the block instead
                }
                auto r = _fill();
                if (!r) {
                    return r;
                }
                if (*r == 0) {
                    return 0;
                }
            }
            return _take(out);
        }

        // The whole of out, or an end part way (errc::unexpected_eof, the
        // bytes read as count()), 0 at the end of the stream: a copy out of
        // the block when it holds them all (a record of a few bytes, the
        // common call), else _read_full_rest
        SGCL_INLINE_HOT expected<size_t, error> read_full(span<byte> out) {
            if (out.size() <= buffered()) [[likely]] {
                return _take(out);
            }
            return _read_full_rest(out);
        }

        SGCL_API async::task<expected<size_t, error>> async_read(slice<byte> out) noexcept;

        // `read_until(...)` on this thread, `co_await async_read_until(...)` in a task
        SGCL_INLINE_HOT expected<optional<string_slice>, error> read_until(char delimiter) {
            return _block_read_until(delimiter, true);
        }

        SGCL_INLINE_HOT async::task<expected<optional<string_slice>, error>> async_read_until(char delimiter) noexcept {
            return _co_read_until(delimiter, true);
        }

        // `read_line(...)` on this thread, `co_await async_read_line(...)` in a task
        SGCL_INLINE_HOT expected<optional<string_slice>, error> read_line() {
            return _block_read_line();
        }

        SGCL_INLINE_HOT async::task<expected<optional<string_slice>, error>> async_read_line() noexcept {
            return _co_read_line();
        }

        // Whether take_line_in_block has a line to give (it gives it next,
        // unless a read comes between)
        SGCL_INLINE_HOT bool has_line_in_block() noexcept {
            const byte* p = _lf_in_block();
            return p && !(_max_line && size_t(p - (_data + _begin)) > _max_line);
        }

        // The common case of read_line for a reader that copies the line
        // out at once (a connection's read_line, under its read lock): the
        // characters of the next line, consumed, without its "\n" (or
        // "\r\n"), when the line lies whole in the block and nothing of it
        // in the long line; nullopt, nothing consumed, otherwise (no "\n"
        // in the block, a line past the bound, a line being assembled), and
        // the caller takes the whole way (read_line, async_read_line). A
        // view of the block, valid until the reader's next read: no slice
        // made (its tracked word stored and dropped) and no frame of a task
        SGCL_INLINE_HOT optional<string_view> take_line_in_block() noexcept {
            const byte* p = _lf_in_block();
            if (!p) {
                return nullopt;
            }
            const size_t from = _begin;
            size_t n = size_t(p - (_data + from));
            if (_max_line && n > _max_line) [[unlikely]] {
                return nullopt;   // the whole way consumes it and answers line_too_long
            }
            _begin = from + n + 1;
            if (n && _data[from + n - 1] == byte('\r')) {
                --n;
            }
            return string_view(reinterpret_cast<const char*>(_data) + from, n);
        }

        // The next n bytes without consuming them (fewer at the end of
        // the stream, at most the buffer's size): a slice of the block
        SGCL_API expected<slice<const byte>, error> peek(size_t n);

        SGCL_INLINE_HOT expected<optional<byte>, error> read_byte() {
            if (buffered() == 0) {
                auto r = _fill();
                if (!r) {
                    return detail::fail(r);
                }
                if (*r == 0) {
                    return nullopt;
                }
            }
            return _data[_begin++];
        }

        // Skips n bytes: the bytes skipped
        SGCL_API expected<size_t, error> discard(size_t n);

        // The bytes in the buffer, readable without touching r
        SGCL_INLINE_HOT size_t buffered() const noexcept {
            return _end - _begin;
        }

        // The longest line read_line, read_until and lines accept, in
        // bytes; 0 for no bound. A longer one is line_too_long, skipped
        SGCL_INLINE_HOT void set_max_line(size_t n) noexcept {
            _max_line = n;
        }

        SGCL_INLINE_HOT size_t max_line() const noexcept {
            return _max_line;
        }

        // The lines of the stream as a range: `for (auto line : r.lines())`;
        // the generator ends at the end of the stream or on an error, which
        // last_error() holds afterwards (Scanner.Err())
        SGCL_API generator<string_slice> lines() noexcept;

        // The same for a task: `while (auto line = co_await g.next())`
        SGCL_API async::generator<string_slice> async_lines() noexcept;

        SGCL_INLINE_HOT const optional<error>& last_error() const noexcept {
            return _error;
        }

        SGCL_INLINE_HOT io::reader underlying() const noexcept {
            return _reader;
        }

        // Drops what is buffered and closes r (the reader underneath, when
        // it has a close: a file, a connection), as buffered_writer's close
        // closes its writer; a read after it is r's, which a closed file
        // answers with errc::closed
        SGCL_API expected<void, error> close();

        // not noexcept: r's async_close, which a reader of the program's may
        // throw at the call (r is never empty: buffered_reader refuses one)
        SGCL_API async::task<expected<void, error>> async_close();

    private:
        SGCL_INLINE_HOT void _drop() noexcept {
            _begin = _end = 0;
            _scan_at = NoScan;
            _long.clear();
        }

        // A read of the block from the front, the buffer being empty
        SGCL_INLINE_HOT expected<size_t, error> _fill() {
            _begin = _end = 0;
            _scan_at = NoScan;   // the bytes the line mask saw are written over
            auto r = _read_block(0);
            if (r) {
                _end = *r;
            }
            return r;
        }

        SGCL_API async::task<expected<size_t, error>> _async_fill() noexcept;

        // A read into the room behind the unread bytes, which are moved
        // to the front first; a full block is spilled into _long
        SGCL_INLINE_HOT void _make_room() noexcept {
            if (_end == config::io_buffer_size) {
                _scan_at = NoScan;   // the bytes move (or go to _long): the line mask is of other places
                if (_begin == 0) {
                    _long.insert(_long.end(), _data, _data + _end);
                    _begin = _end = 0;
                } else {
                    sgcl::detail::move_bytes(_data, _data + _begin, _end - _begin);
                    _end -= _begin;
                    _begin = 0;
                }
            }
        }

        SGCL_INLINE_HOT expected<size_t, error> _fill_tail() {
            _make_room();
            auto r = _read_block(_end);
            if (r) {
                _end += *r;
            }
            return r;
        }

        SGCL_API async::task<expected<size_t, error>> _async_fill_tail() noexcept;

        SGCL_INLINE_HOT size_t _take(span<byte> out) noexcept {
            size_t n = std::min(out.size(), buffered());
            sgcl::detail::copy_bytes(out.data(), _data + _begin, n);
            _begin += n;
            return n;
        }

        // A read of the source into the block from `from` on: the
        // source's own read, given the block as a span; for a source whose
        // read goes through the bounce (async_read alone, or a wrapper over
        // such a source: reads_through_async, tables.h), its task waited
        // for on the managed block, the slice holding it, so that a refill
        // makes no block of the value's bounce (read_through_async, reader.h)
        SGCL_INLINE_HOT expected<size_t, error> _read_block(size_t from) {
            if (detail::reads_through_async(_reader, config::io_buffer_size - from)) [[unlikely]] {
                return _read_block_waited(from);
            }
            return _reader.read(span<byte>(_data + from, config::io_buffer_size - from));
        }

        SGCL_API expected<size_t, error> _read_block_waited(size_t from);

        // read_full past what the block holds: that copied out first, then
        // a loop over read (a refill of the block, waited for over a
        // bouncing source, for a rest under the block's size; the source's
        // own read straight into the caller's memory for more), except
        // that a rest of the block's size or more over a bouncing source
        // goes through the chunked bounce (read_full_through_async,
        // reader.h): one block of up to 1 MB and the source's
        // async_read_full on it, so the source is given chunks of up to
        // 1 MB, not the reader's 8 KB block a refill
        SGCL_API expected<size_t, error> _read_full_rest(span<byte> out);

        friend struct SourceBounce;

        // Whether a derived read of `request` bytes of this reader runs
        // its async form once (reader.h: SourceBounce): when the request is
        // the block's size or more and the source's read goes through the
        // bounce — a loop over read would refill the block once per piece
        // the source gives (at most 8 KB), a spawn and a copy each, where the async form's async_read on
        // this reader gives what the block holds, then hands a room of 8 KB
        // or more straight to the source (read_all: 32 KB blocks;
        // read_full: one chunk of up to 1 MB at a time) and fills this
        // block only for a smaller room. For a smaller request no: the
        // block serves it by a copy, or a refill of the block (a spawn, no
        // block of the bounce) serves it — a wrapper's read_full of a few
        // bytes over this reader loops over read. The reader's own
        // read_full (above) serves the block first and takes the chunked
        // bounce for a rest of 8 KB or more
        SGCL_INLINE_HOT bool _reads_through_async(size_t request) const noexcept {
            return request >= config::io_buffer_size && detail::reads_through_async(_reader, request);
        }

        // The block's bytes [from, from + n) as a writable slice holding
        // the block, and as characters
        SGCL_INLINE_HOT slice<byte> _block_room(size_t from) noexcept {
            return sgcl::detail::SliceAccess::held(_block, _data + from, config::io_buffer_size - from);
        }

        SGCL_INLINE_HOT slice<const byte> _block_slice(size_t from, size_t n) const noexcept {
            return sgcl::detail::SliceAccess::held(_block, static_cast<const byte*>(_data + from), n);
        }

        SGCL_INLINE_HOT string_slice _block_text(size_t from, size_t n) const noexcept {
            return sgcl::detail::SliceAccess::held(_block, reinterpret_cast<const char*>(_data) + from, n);
        }

        // _long emptied for the next token; the room of a line past 4 io
        // blocks given back (DESIGN 561 (2)): a reader that read one line
        // of megabytes does not hold them for the rest of its life. The
        // slice of that line keeps its buffer while the caller holds it
        SGCL_INLINE_HOT void _clear_long() noexcept {
            if (_long.capacity() > 4 * config::io_buffer_size) [[unlikely]] {
                _long = vector<byte>();
            } else {
                _long.clear();
            }
        }

        // The assembled long line as characters: a slice of _long's buffer
        SGCL_INLINE_HOT string_slice _long_text() const noexcept {
            return detail::text_slice_of(_long.as_slice());
        }

        // The first '\n' of the unread bytes, or null: from the line mask
        // kept between the calls (_scan_at, _scan_mask), a new mask of the
        // 64 bytes after it when it runs out, memchr for a tail under 64
        SGCL_API const byte* _find_lf() noexcept;

        // The delimiter searched for among the unread bytes: the token
        // consumed (with what _long holds before it; with the delimiter
        // when `keep`), or nullopt to read more, or line_too_long for a
        // token past the bound, consumed with its delimiter
        SGCL_API expected<optional<string_slice>, error> _find(char delimiter, bool keep) noexcept;

        // Whether the token so far, its delimiter not found yet, is past
        // the bound already
        SGCL_INLINE_HOT bool _past_max_line() const noexcept {
            return _max_line && _long.size() + buffered() > _max_line;
        }

        // The unread bytes up to the delimiter dropped, and it with them:
        // true when it was there
        SGCL_API bool _skip_to(char delimiter) noexcept;

        // A token past the bound whose delimiter is not buffered: what is
        // buffered dropped, and the stream read on, its bytes dropped too,
        // to the delimiter (or to the end of the stream), so that the next
        // read starts after the token; then line_too_long, or the error of
        // a read on the way
        SGCL_API expected<optional<string_slice>, error> _block_skip_token(char delimiter);

        SGCL_API async::task<expected<optional<string_slice>, error>> _co_skip_token(char delimiter) noexcept;

        // The end of the stream: what remains is the last token, or nothing
        SGCL_API optional<string_slice> _rest() noexcept;

        // A token up to '\n', the '\n' left out, as a line: without its '\r'
        SGCL_INLINE_HOT static expected<optional<string_slice>, error> _line(expected<optional<string_slice>, error> r) noexcept {
            if (r && *r && !(*r)->empty() && (*r)->back() == '\r') {
                (*r)->remove_suffix(1);
            }
            return r;
        }

        io::reader _reader;
        tracked_ptr<detail::IoBlock> _block;   // the block, managed: the slices hold it (a slice always holds its owner)
        byte* _data;                            // the block's bytes
        size_t _begin = 0, _end = 0;   // the unread bytes: [_begin, _end)
        vector<byte> _long;       // a line that did not fit the block
        size_t _max_line = 0;
        optional<error> _error;
        // The line mask: one bit for each '\n' of the 64 bytes from _data +
        // _scan_at, kept between read_line calls so that a text of short
        // lines is scanned 64 bytes at a time, not by a memchr a line
        // (simd-net-io B1). The bits before _begin are passed over by the
        // search (a shift), never cleared. NoScan when there is no mask:
        // every refill from the front, every move of the bytes (_make_room)
        // and _drop sets it, so the mask is only ever of the bytes as they
        // are; an append behind _end leaves the 64 bytes it covers alone
        static constexpr size_t NoScan = size_t(1) << 62;   // `at - _scan_at` is never under 64 for it
        size_t _scan_at = NoScan;
        uint64_t _scan_mask = 0;

        // the two halves of the operations above: a thread's and a task's
        SGCL_API expected<optional<string_slice>, error> _block_read_until(char delimiter, bool keep);

        SGCL_API async::task<expected<optional<string_slice>, error>> _co_read_until(char delimiter, bool keep) noexcept;

        // The common case of read_line: the line whole in the block,
        // nothing of it in _long; its '\n', or null when the whole way
        // reads on (_read_until)
        SGCL_INLINE_HOT const byte* _lf_in_block() noexcept {
            if (_long.empty() && _long.capacity() <= 4 * config::io_buffer_size) [[likely]] {
                return _find_lf();
            }
            return nullptr;
        }

        // The line up to p (_lf_in_block) consumed: its slice made once, in
        // the result (a slice moved through calls is its tracked word moved
        // each time: a line of 64 bytes from a file read in 31 ns, 17 so),
        // without its "\r"; line_too_long past the bound, consumed too
        SGCL_INLINE_HOT expected<optional<string_slice>, error> _block_line(const byte* p) noexcept {
            const size_t from = _begin;
            size_t n = size_t(p - (_data + from));
            _begin = from + n + 1;
            if (_max_line && n > _max_line) [[unlikely]] {
                return detail::fail(error(errc::line_too_long, "read_line"));
            }
            if (n && _data[from + n - 1] == byte('\r')) {
                --n;
            }
            expected<optional<string_slice>, error> line(std::in_place, std::in_place);
            sgcl::detail::SliceAccess::set(**line, _block, reinterpret_cast<const char*>(_data) + from, n);
            return line;
        }

        // The common case inline (_lf_in_block, _block_line), the rest the
        // whole way
        SGCL_INLINE_HOT expected<optional<string_slice>, error> _block_read_line()  {
            if (const byte* p = _lf_in_block()) [[likely]] {
                return _block_line(p);
            }
            return _line(_block_read_until('\n', false));
        }

        // The same for a task: the common case in the task's own frame, no
        // frame of _co_read_until's
        SGCL_API async::task<expected<optional<string_slice>, error>> _co_read_line() noexcept;
    };

    }

    // A buffered reader as a handle: one tracked word to the state above,
    // copied and passed by value, the copies sharing one reader (one
    // block, one position). A handle is a tracked word: on a stack, in a
    // task, in a managed object; in a global or a std container, a
    // root_ptr to it, as to any managed object. `io::buffered_reader
    // lines(f)` makes the state over the stream; a default-constructed one
    // holds none (`!r`): operator bool and == work on it, every other
    // operation throws std::logic_error at the call (DESIGN 780).
    class buffered_reader final
    : public mixin::reader<buffered_reader> {
    public:
        using families = sgcl::families<family::closer, family::reader>;

        buffered_reader() noexcept = default;

        // an empty reader: std::invalid_argument, before the state is made
        // (DESIGN 781)
        SGCL_INLINE_HOT explicit buffered_reader(const io::reader& r)
        : _state(make_tracked<detail::BufferedReaderState>(detail::nonempty(r, "sgcl::io::buffered_reader: an empty reader"))) {
        }

        SGCL_INLINE_HOT expected<size_t, error> read(span<byte> out) const {
            return _get().read(out);
        }

        // The reader's own (hiding the provider's, as the value's table
        // uses it too): a copy out of the block when it holds the whole of
        // out, the rest as the state says
        SGCL_INLINE_HOT expected<size_t, error> read_full(span<byte> out) const {
            return _get().read_full(out);
        }

        SGCL_INLINE_HOT async::task<expected<size_t, error>> async_read(const slice<byte>& out) const {
            return _get().async_read(out);
        }

        // `read_until(...)` on this thread, `co_await async_read_until(...)` in a task
        SGCL_INLINE_HOT expected<optional<string_slice>, error> read_until(char delimiter) const {
            return _get().read_until(delimiter);
        }

        SGCL_INLINE_HOT async::task<expected<optional<string_slice>, error>> async_read_until(char delimiter) const {
            return _get().async_read_until(delimiter);
        }

        // `read_line(...)` on this thread, `co_await async_read_line(...)` in a task
        SGCL_INLINE_HOT expected<optional<string_slice>, error> read_line() const {
            return _get().read_line();
        }

        SGCL_INLINE_HOT async::task<expected<optional<string_slice>, error>> async_read_line() const {
            return _get().async_read_line();
        }

        // The next n bytes without consuming them (fewer at the end of
        // the stream, at most the buffer's size): a slice of the block
        SGCL_INLINE_HOT expected<slice<const byte>, error> peek(size_t n) const {
            return _get().peek(n);
        }

        SGCL_INLINE_HOT expected<optional<byte>, error> read_byte() const {
            return _get().read_byte();
        }

        // Skips n bytes: the bytes skipped
        SGCL_INLINE_HOT expected<size_t, error> discard(size_t n) const {
            return _get().discard(n);
        }

        // The bytes in the buffer, readable without touching the stream
        SGCL_INLINE_HOT size_t buffered() const {
            return _get().buffered();
        }

        // The longest line read_line, read_until and lines accept, in
        // bytes; 0 for no bound. A longer one is line_too_long, skipped
        SGCL_INLINE_HOT void set_max_line(size_t n) const {
            _get().set_max_line(n);
        }

        SGCL_INLINE_HOT size_t max_line() const {
            return _get().max_line();
        }

        // The lines of the stream as a range: `for (auto line : r.lines())`;
        // the generator ends at the end of the stream or on an error, which
        // last_error() holds afterwards (Scanner.Err())
        SGCL_INLINE_HOT generator<string_slice> lines() const {
            return _get().lines();
        }

        // The same for a task: `while (auto line = co_await g.next())`
        SGCL_INLINE_HOT async::generator<string_slice> async_lines() const {
            return _get().async_lines();
        }

        SGCL_INLINE_HOT const optional<error>& last_error() const {
            return _get().last_error();
        }

        SGCL_INLINE_HOT io::reader underlying() const {
            return _get().underlying();
        }

        // Drops what is buffered and closes the stream underneath (when
        // it has a close: a file, a connection)
        SGCL_INLINE_HOT expected<void, error> close() const {
            return _get().close();
        }

        SGCL_INLINE_HOT async::task<expected<void, error>> async_close() const {
            return _get().async_close();
        }

        // Whether this handle holds a reader
        SGCL_INLINE_HOT explicit operator bool() const noexcept {
            return (bool)_state;
        }

        // The same reader: the same state
        SGCL_INLINE_HOT friend bool operator==(const buffered_reader& a, const buffered_reader& b) noexcept {
            return a._state == b._state;
        }

    private:
        friend struct detail::HandleAccess;

        // The state; std::logic_error for an empty handle (DESIGN 780): the
        // test of the word every operation loads anyway
        SGCL_INLINE_HOT detail::BufferedReaderState& _get() const {
            if (!_state) [[unlikely]] {
                detail::used_empty("io::buffered_reader");
            }
            return *_state;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::BufferedReaderState>& _stream_state() const noexcept {
            return _state;
        }

        // The handle's word, for the atomics (core/detail/handle_word.h)
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT buffered_reader(sgcl::detail::FromWord, const tracked_ptr<detail::BufferedReaderState>& w) noexcept
        : _state(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::BufferedReaderState>& _handle_word() noexcept {
            return _state;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::BufferedReaderState>& _handle_word() const noexcept {
            return _state;
        }

        tracked_ptr<detail::BufferedReaderState> _state;
    };

    namespace detail {
        template<>
        inline constexpr bool IsStreamHandle<buffered_reader> = true;

        // The providers' forms on an empty handle throw at the call (DESIGN 780)
        template<>
        struct EmptyHandle<buffered_reader> {
            static constexpr const char* name = "io::buffered_reader";
        };
    }

    // A writer with a buffer in front of w: write() fills the buffer and
    // writes it to w when full (a write larger than the buffer goes to w
    // directly, after the buffer). flush() writes what is buffered; the
    // destructor does not, it runs on the collector's thread and could
    // report nothing (as bufio.Writer: what is not flushed is lost), so a
    // buffered writer is flushed or closed when done. close() flushes and
    // closes w when w is a closer. Every error it gives is kept as its
    // first (a failure of w, a write after close): every write and flush
    // after it gives that error at once and writes nothing, and close()
    // gives it too (it still closes w), so a writer may be written freely
    // and checked once, at the close; last_error() holds it. The block (8 KB) is unmanaged memory
    // the writer owns while it is written from this thread: nothing hands
    // out a slice of it, and a write of it is over when the call returns.
    // The first async operation moves it into a managed block, once for
    // the writer's life: a task's write may run on the pool and outlive
    // the frame of a task let go of, so the slice it is given holds the
    // block.
    //
    // The state of a buffered writer, the object its handles share
    // (io::buffered_writer below).
    namespace detail {
    // counted: one block of config::io_buffer_size bytes, taken from the
    // library's counted allocator by _take and given back by reset (src/io/
    // buffered.cpp; src/core/detail/counted_memory.h, DESIGN 1399, 1419): a
    // buffered writer's block until its first async operation, held by a
    // state the collector destroys, so that writers let go of unclosed are
    // counted by the collector's trigger
    class CountedIoBlock final {
    public:
        CountedIoBlock() noexcept
        : _p(_take()) {
        }

        CountedIoBlock(const CountedIoBlock&) = delete;
        CountedIoBlock& operator=(const CountedIoBlock&) = delete;

        ~CountedIoBlock() {
            reset();
        }

        SGCL_INLINE_HOT byte* get() const noexcept {
            return _p;
        }

        // the block given back; null afterwards
        SGCL_API void reset() noexcept;

    private:
        SGCL_API static byte* _take() noexcept;

        byte* _p;
    };

    class BufferedWriterState final {
        // ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
        static void _abi_layout() noexcept {
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winvalid-offsetof"
            static_assert(sizeof(BufferedWriterState) == 104);
            static_assert(alignof(BufferedWriterState) == 8);
            static_assert(offsetof(BufferedWriterState, _writer) == 0);
            static_assert(offsetof(BufferedWriterState, _plain) == 24);
            static_assert(offsetof(BufferedWriterState, _managed) == 32);
            static_assert(offsetof(BufferedWriterState, _data) == 40);
            static_assert(offsetof(BufferedWriterState, _size) == 48);
            static_assert(offsetof(BufferedWriterState, _closed) == 56);
            static_assert(offsetof(BufferedWriterState, _error) == 64);
#pragma GCC diagnostic pop
        }
#endif
        // ABI layout end
    public:
        SGCL_INLINE_HOT explicit BufferedWriterState(const io::writer& w) noexcept
        : _writer(w), _data(_plain.get()) {
        }

        // Not copied, as the reader's: a copy would share the block with a
        // fill of its own, and the bytes not yet flushed would go out
        // twice, or be written over; the handles share one
        BufferedWriterState(const BufferedWriterState&) = delete;
        BufferedWriterState& operator=(const BufferedWriterState&) = delete;

        // A write the block has room for, with no error kept and the
        // writer open: the copy alone, in the caller (the common case of
        // small writes); any other, one that fills the block, goes past it
        // or meets an error, through _write_all
        SGCL_INLINE_HOT expected<size_t, error> write(span<const byte> data) {
            const size_t n = data.size();
            if (n < available() && !_error && !_closed) {
                sgcl::detail::copy_bytes(_data + _size, data.data(), n);
                _size += n;
                return n;
            }
            return _write_all(data);
        }

        SGCL_API async::task<expected<size_t, error>> async_write(slice<const byte> data) noexcept;

        // `flush(...)` on this thread, `co_await async_flush(...)` in a task
        SGCL_INLINE_HOT expected<void, error> flush() {
            return _block_flush();
        }

        SGCL_INLINE_HOT async::task<expected<void, error>> async_flush() noexcept {
            return _co_flush();
        }

        // Flushes, then closes w (the writer underneath, when it has a
        // close: a file, a connection), after an error too; the kept error
        // is the result, of this close and of every one after it
        SGCL_API expected<void, error> close();

        SGCL_API async::task<expected<void, error>> async_close() noexcept;

        SGCL_INLINE_HOT bool is_closed() const noexcept {
            return _closed;
        }

        // The bytes in the buffer not yet written; the room left
        SGCL_INLINE_HOT size_t buffered() const noexcept {
            return _size;
        }

        SGCL_INLINE_HOT size_t available() const noexcept {
            return config::io_buffer_size - _size;
        }

        SGCL_INLINE_HOT io::writer underlying() const noexcept {
            return _writer;
        }

        // The first error given (a failure of w, a write after close), kept
        // (as buffered_reader's last_error and compress's writers): what
        // every operation after it gives
        SGCL_INLINE_HOT const optional<error>& last_error() const noexcept {
            return _error;
        }

    private:
        io::writer _writer;
        // the block in counted plain memory until the first async operation,
        // given back at close() and at the first error (the work ends) and
        // when the block moves to managed memory (IoBuffered_Tests.
        // WritersLetGoOfUnclosedAreCounted; DESIGN 1419)
        CountedIoBlock _plain;
        tracked_ptr<detail::IoBlock> _managed;     // the block from then on
        byte* _data;                               // the block's bytes, either way
        size_t _size = 0;
        bool _closed = false;
        optional<error> _error;                    // the first error given, kept

        // the kept error, or a write after close kept as one: what a write gives at once
        SGCL_INLINE_HOT optional<error> _check() noexcept {
            if (_error) {
                return _error;
            }
            if (_closed) {
                return _failed(error(errc::closed, "write"));
            }
            return nullopt;
        }

        // e kept, unless a failure is kept already; the one kept, the plain
        // block given back with the first
        SGCL_API const error& _failed(const error& e) noexcept;

        // the plain block given back at the end of the work (the close, the
        // first error); a managed one stays with its slices
        SGCL_API void _let_go() noexcept;

        // write's loop: the block filled and flushed as often as it fills,
        // a write of a block or more with nothing buffered handed on whole
        SGCL_API expected<size_t, error> _write_all(span<const byte> data);

        SGCL_INLINE_HOT expected<void, error> _kept() const noexcept {
            if (_error) {
                return detail::fail(*_error);
            }
            return {};
        }

        // The block moved into managed memory, the bytes in it kept: a
        // task's write is given a slice that holds it
        SGCL_INLINE_HOT void _to_managed() noexcept {
            if (!_managed) {
                _managed = make_tracked<detail::IoBlock>();
                sgcl::detail::copy_bytes(_managed->data(), _data, _size);
                _data = _managed->data();
                _plain.reset();
            }
        }

        // the two halves of the operations above: a thread's and a task's
        SGCL_API expected<void, error> _block_flush();

        SGCL_API async::task<expected<void, error>> _co_flush() noexcept;
    };
    }

    // A buffered writer as a handle: one tracked word to the state above,
    // copied and passed by value, the copies sharing one writer (one
    // block, one kept error). A handle is a tracked word: on a stack, in a
    // task, in a managed object; in a global or a std container, a
    // root_ptr to it. `io::buffered_writer out(f)` makes the state over the
    // stream; a default-constructed one holds none (`!w`): operator bool
    // and == work on it, every other operation throws std::logic_error at
    // the call (DESIGN 780).
    class buffered_writer final
    : public mixin::writer<buffered_writer> {
    public:
        using families = sgcl::families<family::closer, family::writer>;

        using mixin::writer<buffered_writer>::write;
        using mixin::writer<buffered_writer>::async_write;

        buffered_writer() noexcept = default;

        // an empty writer: std::invalid_argument, before the state is made
        // (DESIGN 781)
        SGCL_INLINE_HOT explicit buffered_writer(const io::writer& w)
        : _state(make_tracked<detail::BufferedWriterState>(detail::nonempty(w, "sgcl::io::buffered_writer: an empty writer"))) {
        }

        SGCL_INLINE_HOT expected<size_t, error> write(span<const byte> data) const {
            return _get().write(data);
        }

        SGCL_INLINE_HOT async::task<expected<size_t, error>> async_write(const slice<const byte>& data) const {
            return _get().async_write(data);
        }

        // `flush(...)` on this thread, `co_await async_flush(...)` in a task
        SGCL_INLINE_HOT expected<void, error> flush() const {
            return _get().flush();
        }

        SGCL_INLINE_HOT async::task<expected<void, error>> async_flush() const {
            return _get().async_flush();
        }

        // Flushes, then closes the writer underneath (when it has a close:
        // a file, a connection), after an error too; the kept error is the
        // result, of this close and of every one after it
        SGCL_INLINE_HOT expected<void, error> close() const {
            return _get().close();
        }

        SGCL_INLINE_HOT async::task<expected<void, error>> async_close() const {
            return _get().async_close();
        }

        SGCL_INLINE_HOT bool is_closed() const {
            return _get().is_closed();
        }

        // The bytes in the buffer not yet written; the room left
        SGCL_INLINE_HOT size_t buffered() const {
            return _get().buffered();
        }

        SGCL_INLINE_HOT size_t available() const {
            return _get().available();
        }

        SGCL_INLINE_HOT io::writer underlying() const {
            return _get().underlying();
        }

        // The first error given (a failure of the writer underneath, a
        // write after close), kept: what every operation after it gives
        SGCL_INLINE_HOT const optional<error>& last_error() const {
            return _get().last_error();
        }

        // Whether this handle holds a writer
        SGCL_INLINE_HOT explicit operator bool() const noexcept {
            return (bool)_state;
        }

        // The same writer: the same state
        SGCL_INLINE_HOT friend bool operator==(const buffered_writer& a, const buffered_writer& b) noexcept {
            return a._state == b._state;
        }

    private:
        friend struct detail::HandleAccess;

        // The state; std::logic_error for an empty handle (DESIGN 780): the
        // test of the word every operation loads anyway
        SGCL_INLINE_HOT detail::BufferedWriterState& _get() const {
            if (!_state) [[unlikely]] {
                detail::used_empty("io::buffered_writer");
            }
            return *_state;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::BufferedWriterState>& _stream_state() const noexcept {
            return _state;
        }

        // The handle's word, for the atomics (core/detail/handle_word.h)
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT buffered_writer(sgcl::detail::FromWord, const tracked_ptr<detail::BufferedWriterState>& w) noexcept
        : _state(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::BufferedWriterState>& _handle_word() noexcept {
            return _state;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::BufferedWriterState>& _handle_word() const noexcept {
            return _state;
        }

        tracked_ptr<detail::BufferedWriterState> _state;
    };

    namespace detail {
        template<>
        inline constexpr bool IsStreamHandle<buffered_writer> = true;

        // The providers' forms on an empty handle throw at the call (DESIGN 780)
        template<>
        struct EmptyHandle<buffered_writer> {
            static constexpr const char* name = "io::buffered_writer";
        };
    }
}
