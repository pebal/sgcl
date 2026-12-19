//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the states of tar::reader and
// tar::writer, which the handles hold by one word (DESIGN 872)
#include <sgcl/async/coroutine.h>
#include <sgcl/compress/detail/block.h>
#include <sgcl/compress/detail/counted_engine.h>
#include <sgcl/compress/detail/files.h>
#include <sgcl/compress/detail/stream.h>
#include <sgcl/compress/error.h>
#include <sgcl/compress/tar.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/io/error.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/writer.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <utility>

namespace sgcl::inline v1::compress::detail {
    struct TarReaderState {
        using entry = tar::entry;

        static constexpr size_t BufferBytes = size_t(32) << 10;   // the largest block of whole pages

        explicit TarReaderState(const io::reader& in) noexcept
        : _in(in)
        , _buf(BufferBytes) {
        }

        expected<optional<entry>, error> next();

        // The task's forms: `keep` holds the state for the whole of the
        // task, which writes nothing but the state (DESIGN 866)
        async::task<expected<optional<entry>, error>> co_next(tracked_ptr<TarReaderState> keep) noexcept;

        expected<size_t, io::error> read(span<byte> out);

        async::task<expected<size_t, io::error>> async_read(slice<byte> out) noexcept {
            return co_read(tracked_ptr<TarReaderState>(this), std::move(out));   // held by a tracked_ptr: a handle's state
        }

        async::task<expected<size_t, io::error>> co_read(tracked_ptr<TarReaderState> keep, slice<byte> out) noexcept;

        // Closes in; the buffer and the records let go of, every later
        // next() and read io::errc::closed
        expected<void, io::error> close() {
            _close();
            return _in.close();
        }

        async::task<expected<void, io::error>> async_close() noexcept {
            _close();
            return _in.async_close();
        }

        SGCL_INLINE_HOT const optional<error>& last_error() const noexcept {
            return _error;
        }

        // Whether the archive's records are held (none once the work ended)
        SGCL_INLINE_HOT bool holds_engine() const noexcept {
            return _engine;
        }

        // The bytes the state holds as counted (the tests: the records)
        SGCL_INLINE_HOT size_t counted_bytes() const noexcept {
            return _records_counted.noted();
        }

    private:
        enum class Step : uint8_t { need, found, end, failed };

        enum class Phase : uint8_t {
            header,    // a header next
            special,   // the data of an extended header or a GNU long name
            sparse,    // the extension blocks of a GNU sparse header, then its data skipped
            data,      // an entry given: its data read by read(), or skipped by next()
            skip,      // the rest of the data and the padding skipped
            ended
        };

        enum class Format : uint8_t { v7, ustar, gnu, star };

        SGCL_INLINE_HOT size_t _avail() const noexcept {
            return _e - _b;
        }

        SGCL_INLINE_HOT void _take(size_t n) noexcept {
            _b += n;
            _at += n;
        }

        Step _fail(errc code, std::string text, bool stop = true) noexcept;

        // The work ended (the archive's end, a failure that stops the
        // reader, the close): the buffer, the names and the records let go of
        void _let_go() noexcept;

        // The records' bytes on the ordinary allocator, by their rooms: the
        // extended header's records whole, the global ones by their running
        // figures (so that a header costs its own records)
        size_t _records_bytes() const noexcept;

        // The records' bytes brought to the count, after every change
        SGCL_INLINE_HOT void _note_records() noexcept {
            _records_counted.set(_records_bytes());
        }

        void _close() noexcept;

        // What a read of the stream reports: the source's error as it was,
        // or the code of the module's category and the entry it was in
        io::error _stream_error() const noexcept;

        void _truncated() noexcept {
            _fail(errc::unexpected_end, tar_entry_text(_name.as_string_view()) + "unexpected end of data");
        }

        SGCL_INLINE_HOT size_t _hand_out(span<byte> out, size_t want) noexcept {
            size_t n = std::min(want, _avail());
            if (n) {
                sgcl::detail::copy_bytes(out.data(), _buf.data() + _b, n);
                _take(n);
                _remaining -= n;
            }
            return n;
        }

        expected<size_t, io::error> _took_data(const expected<size_t, io::error>& r, size_t want) noexcept;

        // A read's failure: the reader stopped, its buffer and records let go of
        expected<size_t, io::error> _read_failed() noexcept {
            _let_go();
            return io::detail::fail(_stream_error());
        }

        // Room at the end of the buffer: what is left moved to the front,
        // the buffer grown for the data of an extended header, and back to
        // its size after one
        size_t _make_room() noexcept;

        SGCL_INLINE_HOT void _fill() {
            size_t room = _make_room();
            if (source_bounces(_in, room)) [[unlikely]] {
                _fill_waited();
                return;
            }
            _took(_in.read(_buf.room(_e, room)), room);
        }

        // A source that bounces: its task on the managed buffer, waited for
        void _fill_waited();

        // An entry's data over a source that bounces: the buffer filled
        // (_fill_waited), the data handed out of it (tar.cpp)
        expected<size_t, io::error> _read_waited(span<byte> out, size_t want);

        async::task<void> _async_fill() noexcept;

        SGCL_INLINE_HOT void _took(const expected<size_t, io::error>& r, size_t room) noexcept {
            if (!r) {
                _error = error(r.error(), _at + _avail());
                _stopped = true;
                return;
            }
            if (*r == 0) {
                _source_ended = true;
            }
            _e += std::min(*r, room);   // a source that answers more than the room: the room (review F5, DESIGN 885)
        }

        // What next() gives for a step: the entry, the end, or the error
        // (the work ended with the last two)
        expected<optional<entry>, error> _result(Step s);

        // Works on the bytes held until an entry is found, the archive
        // ends, it fails, or more bytes are needed
        Step _step() noexcept;

        // The data of an extended header or a GNU long name, whole in the buffer
        optional<Step> _special(const uint8_t* p, size_t n) noexcept;

        // A header block: an extended header or a long name to read, or
        // an entry with everything before it merged in
        optional<Step> _header(const uint8_t* h) noexcept;

        optional<Step> _entry(const uint8_t* h, Format format, uint8_t flag, int64_t size) noexcept;

        io::reader _in;
        InputBuffer<BufferBytes> _buf;   // managed (detail/block.h): 32 KB, up to 1 MiB and some for an extended header
        size_t _b = 0;               // the bytes held and not yet used: [_b, _e)
        size_t _e = 0;
        uint64_t _at = 0;            // the archive's offset of _buf[_b]
        uint64_t _remaining = 0;     // of the current entry's data
        uint64_t _padding = 0;       // after it, to the block's end
        uint64_t _special_size = 0;
        uint8_t _special_flag = 0;
        bool _zero_block = false;
        bool _source_ended = false;
        bool _stopped = false;
        bool _engine = true;         // the records held (not yet let go of)
        Phase _phase = Phase::header;
        string _name;                // managed: of the current entry, for the messages
        string _long_name;           // managed: a GNU long name, up to 1 MiB
        string _long_link;
        // The engine: an extended header's records (up to 1 MiB) and the
        // archive's global records (up to 1 MiB together), std strings in
        // a std vector and a hashed index (TarGlobals), let go of at the
        // archive's end, a failure that stops the reader or the close; a
        // reader let go of before then keeps them until the sweep, counted
        // by _records_counted (DESIGN 1417; before, unseen by the
        // collector's trigger: the figures in DESIGN 872)
        TarRecords _local;      // plain: counted by _records_counted (tar_parse_records takes the std type); one extended header's records, at most TarMaxSpecial (1 MiB) of them (CompressCounted_Tests)
        TarGlobals _globals;    // plain: counted by _records_counted; the archive's global records, at most TarMaxSpecial (1 MiB) together
        compress::detail::CountedBytes _records_counted;
        uint64_t _globals_copied = 0;   // what the copies of the global records into entries took (TarGlobalCopyRatio)
        entry _found;
        optional<error> _error;
    };

    struct TarWriterState {
        using entry = tar::entry;

        static constexpr size_t KeepPending = size_t(32) << 10;   // the pending bytes' block kept up to this, given back past it

        explicit TarWriterState(const io::writer& out) noexcept
        : _out(out) {
        }

        SGCL_INLINE_HOT expected<void, error> write_header(const entry& e) {
            if (_header_kept(e) || _drain()) {
                return unexpected<error>(*_error);
            }
            return {};
        }

        async::task<expected<void, error>> co_write_header(tracked_ptr<TarWriterState> keep, entry e) noexcept;

        // The current entry's data: all of it, or nothing when it goes
        // past the entry's size
        SGCL_INLINE_HOT expected<size_t, io::error> write(span<const byte> data) {
            if (auto x = _check_write(data.size())) {
                return io::detail::fail(*x);
            }
            if (data.empty()) {
                return size_t(0);
            }
            return _wrote(_out.write(data), data.size());
        }

        async::task<expected<size_t, io::error>> async_write(slice<const byte> data) noexcept {
            return co_write(tracked_ptr<TarWriterState>(this), std::move(data));   // held by a tracked_ptr: a handle's state
        }

        async::task<expected<size_t, io::error>> co_write(tracked_ptr<TarWriterState> keep, slice<const byte> data) noexcept;

        SGCL_INLINE_HOT expected<void, io::error> close() {
            _close_ran = true;
            if (auto x = _check_close()) {
                return x->ok ? expected<void, io::error>() : io::detail::fail(x->e);
            }
            if (auto x = _drain()) {
                return io::detail::fail(*x);
            }
            _closed = true;
            _release();
            return {};
        }

        async::task<expected<void, io::error>> async_close() noexcept {
            return co_close(tracked_ptr<TarWriterState>(this));
        }

        async::task<expected<void, io::error>> co_close(tracked_ptr<TarWriterState> keep) noexcept;

        SGCL_INLINE_HOT const optional<error>& last_error() const noexcept {
            return _error;
        }

        // Whether close() was called (it ran, whether or not it succeeded)
        SGCL_INLINE_HOT bool close_ran() const noexcept {
            return _close_ran;
        }

        // Whether the names written are held (none once the work ended)
        SGCL_INLINE_HOT bool holds_engine() const noexcept {
            return _engine;
        }

        // The bytes the state holds as counted (the tests: the names written)
        SGCL_INLINE_HOT size_t counted_bytes() const noexcept {
            return _names.noted();
        }

    private:
        friend class tar::writer;   // add_file: the header, the file's data through the handle, the kept error

        struct Closing {
            bool ok;
            io::error e;
        };

        SGCL_INLINE_HOT std::string _where() const noexcept {
            return _name.empty() ? std::string("tar") : "tar entry " + std::string(_name.as_string_view());
        }

        // The first error kept, in the two forms the writer gives it: the
        // archive's (write_header, last_error) and the stream's (write,
        // close); the work ends with it
        SGCL_INLINE_HOT const io::error& _keep(const error& e, const io::error& stream) noexcept {
            if (!_error) {
                _error = e;
                _stream_error = stream;
                _release();
            }
            return *_stream_error;
        }

        SGCL_INLINE_HOT const io::error& _keep(const io::error& stream) noexcept {
            return _keep(no_place(stream), stream);
        }

        // The work ended (the close, the first error): the names written
        // and the pending bytes let go of
        void _release() noexcept;

        optional<io::error> _check_write(size_t n) noexcept;

        // The header of e made into _pending, or its error kept
        SGCL_INLINE_HOT bool _header_kept(const entry& e) noexcept {
            if (_error) {
                return true;
            }
            if (auto x = _header(e)) {
                _keep(*x, x->io_error() ? *x->io_error() : io::error(make_error_code(x->code()), "write_header", string(_where())));
                return true;
            }
            return false;
        }

        SGCL_INLINE_HOT expected<size_t, io::error> _wrote(const expected<size_t, io::error>& w, size_t n) noexcept {
            if (!w) {
                return io::detail::fail(_keep(w.error()));
            }
            _remaining -= n;
            return n;
        }

        // A close that ends here (done before, or failing), or nullopt with
        // the padding and the two blocks of zeros made into _pending
        optional<Closing> _check_close() noexcept;

        SGCL_INLINE_HOT optional<io::error> _drain() {
            auto w = _out.write(_pending.bytes());
            return _drained(w);
        }

        async::task<optional<io::error>> _async_drain() noexcept;

        SGCL_INLINE_HOT optional<io::error> _drained(const expected<size_t, io::error>& w) noexcept {
            if (_pending.size() > KeepPending) {
                _pending = ManagedOutput();   // a large pax header's bytes given back
            }
            _pending.clear();
            if (!w) {
                return _keep(w.error());
            }
            return nullopt;
        }

        // n bytes of zeros after the pending ones
        SGCL_INLINE_HOT void _zeros(size_t n) noexcept {
            uint8_t* p = _pending.room(n);
            sgcl::detail::fill_bytes(p, 0, n);
            _pending.end_at(p + n);
        }

        static void _octal(uint8_t* field, size_t width, uint64_t v) noexcept;

        SGCL_INLINE_HOT static void _text(uint8_t* field, size_t width, std::string_view s) noexcept {
            sgcl::detail::copy_bytes(field, s.data(), std::min(width, s.size()));
        }

        // A name that ustar holds as a prefix and a name split at a slash:
        // the position of the slash, 0 for none
        static size_t _split(std::string_view s) noexcept;

        // A string field: what a reader of ustar alone sees of a name only
        // pax holds, as Go's writer makes it — the ASCII characters, cut to
        // the field, and a cut name that would end in a slash (a directory
        // to such a reader) cut before its slashes. A string that fits is
        // written as it is.
        static void _plain(uint8_t* field, size_t width, std::string_view s) noexcept;

        static void _checksum(uint8_t* h) noexcept;

        SGCL_INLINE_HOT static void _magic(uint8_t* h) noexcept {
            std::memcpy(h + 257, "ustar\0" "00", 8);
        }

        optional<error> _invalid(std::string_view name, const char* text) const noexcept {
            return no_place(errc::invalid_argument, string(tar_entry_text(name) + text));
        }

        // The header of e, and a pax header before it when needed, made
        // into _pending after the last entry's padding
        optional<error> _header(const entry& e) noexcept;

        io::writer _out;
        ManagedOutput _pending;     // managed (detail/block.h): a header, its pax records, the padding; a task's write takes it as it is
        uint64_t _remaining = 0;    // of the current entry's data
        uint64_t _padding = 0;      // after it
        string _name;               // managed: of the current entry, for the messages
        optional<error> _error;               // the first error given, kept
        optional<io::error> _stream_error;    // the same, as write and close give it
        bool _closed = false;
        bool _close_ran = false;   // close() called, whatever it gave
        bool _engine = true;        // the names written held (not yet let go of)
        // The engine: the names and links written, against the archive's
        // symbolic links (as extract checks them), std strings in sorted
        // and hashed sets (files.h), let go of at the close or the first
        // error; a writer let go of before then keeps them until the
        // sweep, counted (DESIGN 1417; before, unseen by the collector's
        // trigger: the figures in DESIGN 872)
        WrittenNames _names;
    };
}
