//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/handle_word.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/core/root_ptr.h>
#include <sgcl/core/string.h>
#include <sgcl/core/unique_ptr.h>
#include <sgcl/io/detail/tables.h>
#include <sgcl/io/error.h>
#include <sgcl/io/family.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/writer.h>
#include <sgcl/io/mixin/reader.h>
#include <sgcl/io/mixin/seeker.h>
#include <sgcl/io/mixin/writer.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/detail/bytes.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>

#include <algorithm>
#include <cassert>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

namespace sgcl::inline v1::io {
    // The streams of io. A stream is whatever declares a family of io
    // (family.h) and has its primitive: read(span<byte>) and
    // write(span<const byte>), which do their work now, on the calling
    // thread, on the caller's memory, and keep nothing of it; and where a
    // stream can wait without holding a thread, async_read(slice<byte>) and
    // async_write(slice<const byte>), which return a task that holds the
    // slice, and with it its owner, until it ends. No base class and
    // nothing virtual on the side of the stream: the functions of io
    // (functions.h) take any of them as a value (reader.h, writer.h), a
    // lambda too, and the values hold any of them where a stream must be
    // kept (the source of a buffered_reader, the output of an encoder).
    // Errors are values: expected<T, error> (error.h), never exceptions;
    // the end of a stream is not an error, a read returns 0.
    //
    // A stream's destructor runs on the collector's thread, after the
    // sweep that finds the object dead, which may be long after the last
    // use: a file or a socket is closed then, but its descriptor is held
    // until then. A stream that is done is close()d, which releases what
    // it holds now and reports the error a deferred close cannot.

    class stream;
    class random_source;

    namespace detail {
        template<>
        inline constexpr bool IsValue<io::stream> = true;

        template<>
        inline constexpr bool IsValue<io::random_source> = true;

        // A stream's table: the reader's and the writer's of its type
        struct StreamTable {
            const ReaderTable* reader;
            const WriterTable* writer;
        };

        template<class T>
        const StreamTable& stream_table() noexcept {
            static const StreamTable table{&reader_table<T>(), &writer_table<T>()};
            return table;
        }

        // The operations of a random source's type: read_at (and
        // async_read_at, the class's own or read_at on the pool), seek and
        // stream_size, each through the object
        struct RandomTable {
            expected<size_t, error> (*read_at)(const random_source& self, void* object, span<byte> buffer, uint64_t offset);
            async::task<expected<size_t, error>> (*async_read_at)(const random_source& self, void* object, slice<byte> buffer, uint64_t offset);
            expected<uint64_t, error> (*seek)(const random_source& self, void* object, int64_t offset, seek_from from);
            expected<uint64_t, error> (*stream_size)(const random_source& self, void* object);
            bool has_async_read_at;
        };

        template<class T>
        const RandomTable& random_table() noexcept;

        SGCL_API async::task<expected<size_t, error>> read_at_on_pool(random_source self, slice<byte> buffer, uint64_t offset) noexcept;

        SGCL_API expected<uint64_t, error> stream_size_by_seek(const random_source& self);
    }

    // A stream read, written and closed, as one value (a pty, a serial
    // port, a net::connection, a stream of the program's that declares the
    // three families): reader + writer + closer (DESIGN 734, 763), made
    // from what io::reader is made from, of a type that declares all three
    // and meets their contracts. Its halves are values of their own
    // (as_reader, as_writer), sharing the owner; every operation of either
    // half is here, through them. An empty stream: operator bool is false
    // and == compares, and it converts to an empty io::reader or io::writer;
    // every other operation, close, the observers and as_reader/as_writer
    // included, throws std::logic_error at the call, an async form before a
    // task is made (DESIGN 781).
    class stream {
    public:
        using families = sgcl::families<family::reader, family::writer, family::closer>;

        stream() noexcept = default;
        stream(const stream&) noexcept = default;
        stream(stream&&) noexcept = default;
        stream& operator=(const stream&) noexcept = default;
        stream& operator=(stream&&) noexcept = default;

        template<class H>
        requires detail::Handle<H> && detail::Lists<H> && req::declares<H, family::reader> && req::declares<H, family::writer> && req::declares<H, family::closer>
        SGCL_INLINE_HOT stream(const H& h) noexcept
        : stream(detail::bind_handle(h), &detail::stream_table<detail::TableType<H>>()) {
        }

        template<class T>
        requires detail::Lists<T> && req::declares<T, family::reader> && req::declares<T, family::writer> && req::declares<T, family::closer> && detail::ReaderPointee<T> && detail::WriterPointee<T>
        SGCL_INLINE_HOT stream(const tracked_ptr<T>& p) noexcept
        : stream(detail::bind(p), &detail::stream_table<T>()) {
        }

        template<class T>
        requires detail::Lists<T> && req::declares<T, family::reader> && req::declares<T, family::writer> && req::declares<T, family::closer> && detail::ReaderPointee<T> && detail::WriterPointee<T>
        SGCL_INLINE_HOT stream(const root_ptr<T>& p) noexcept
        : stream(detail::bind(p), &detail::stream_table<T>()) {
        }

        template<class T>
        requires detail::Lists<T> && req::declares<T, family::reader> && req::declares<T, family::writer> && req::declares<T, family::closer> && detail::ReaderPointee<T> && detail::WriterPointee<T>
        SGCL_INLINE_HOT stream(sgcl::unique_ptr<T>&& u) noexcept
        : stream(detail::bind(std::move(u)), &detail::stream_table<T>()) {
        }

        template<class S>
        requires detail::Temporary<S> && detail::Lists<S> && req::declares<S, family::reader> && req::declares<S, family::writer> && req::declares<S, family::closer>
        SGCL_INLINE_HOT stream(S&& s) noexcept(detail::nothrow_bind<S>())
        : stream(detail::bind_temporary(std::forward<S>(s)), &detail::stream_table<detail::Plain<S>>()) {
        }

        template<class S>
        requires detail::Static<S> && detail::Lists<S> && req::declares<S, family::reader> && req::declares<S, family::writer> && req::declares<S, family::closer>
        SGCL_INLINE_HOT stream(S& s) noexcept
        : stream(detail::bind_static(s), &detail::stream_table<S>()) {
        }

        // An lvalue of a plain object does not bind: make it with
        // make_tracked and pass the tracked_ptr, or give it as a temporary
        template<class S>
        requires detail::PlainLvalue<S&> && detail::Lists<S> && req::declares<S, family::reader> && req::declares<S, family::writer> && req::declares<S, family::closer>
        stream(S&) = delete;

        SGCL_INLINE_HOT ~stream() {
            *const_cast<void* volatile*>(&_object) = nullptr;
        }

        // The halves, sharing the owner
        SGCL_INLINE_HOT reader as_reader() const {
            return reader(_owner, _object, _ops().reader);
        }

        SGCL_INLINE_HOT writer as_writer() const {
            return writer(_owner, _object, _ops().writer);
        }

        SGCL_INLINE_HOT expected<size_t, error> read(span<byte> buffer) const {
            return as_reader().read(buffer);
        }

        SGCL_INLINE_HOT async::task<expected<size_t, error>> async_read(const slice<byte>& buffer) const {
            return as_reader().async_read(buffer);
        }

        SGCL_INLINE_HOT expected<size_t, error> write(span<const byte> data) const {
            return as_writer().write(data);
        }

        SGCL_INLINE_HOT async::task<expected<size_t, error>> async_write(const slice<const byte>& data) const {
            return as_writer().async_write(data);
        }

        template<detail::Text D>
        SGCL_INLINE_HOT expected<size_t, error> write(const D& text) const {
            return as_writer().write(text);
        }

        template<std::same_as<byte> B>
        SGCL_INLINE_HOT expected<size_t, error> write(B b) const {
            return as_writer().write(b);
        }

        template<detail::Text D>
        SGCL_INLINE_HOT async::task<expected<size_t, error>> async_write(const D& text) const {
            return as_writer().async_write(text);
        }

        template<std::same_as<byte> B>
        SGCL_INLINE_HOT async::task<expected<size_t, error>> async_write(B b) const {
            return as_writer().async_write(b);
        }

        SGCL_INLINE_HOT expected<void, error> close() const {
            return as_reader().close();
        }

        SGCL_INLINE_HOT async::task<expected<void, error>> async_close() const {
            return as_reader().async_close();
        }

        // The derived operations of the two halves (reader.h, writer.h)
        SGCL_API expected<size_t, error> read_full(span<byte> buffer) const;

        SGCL_API async::task<expected<size_t, error>> async_read_full(const slice<byte>& buffer) const;

        SGCL_API expected<vector<byte>, error> read_all() const;

        SGCL_API async::task<expected<vector<byte>, error>> async_read_all() const;

        SGCL_API expected<string, error> read_all_text() const;

        SGCL_API async::task<expected<string, error>> async_read_all_text() const;

        SGCL_API expected<size_t, error> copy_to(const writer& w) const;

        SGCL_API async::task<expected<size_t, error>> async_copy_to(writer w) const;

        SGCL_API expected<size_t, error> copy_from(const reader& r) const;

        SGCL_API async::task<expected<size_t, error>> async_copy_from(reader r) const;

        SGCL_INLINE_HOT bool has_read() const {
            return _ops().reader->has_read;
        }

        SGCL_INLINE_HOT bool has_async_read() const {
            return _ops().reader->has_async_read;
        }

        SGCL_INLINE_HOT bool has_write() const {
            return _ops().writer->has_write;
        }

        SGCL_INLINE_HOT bool has_async_write() const {
            return _ops().writer->has_async_write;
        }

        // The descriptor under the stream, -1 for a stream without one
        SGCL_INLINE_HOT int fd() const {
            return _ops().reader->fd(_object);
        }

        SGCL_INLINE_HOT explicit operator bool() const noexcept {
            return _table != nullptr;
        }

        // The same stream: the same object
        SGCL_INLINE_HOT friend bool operator==(const stream& a, const stream& b) noexcept {
            return a._object == b._object;
        }

    private:
        friend struct detail::ValueAccess;
        friend class reader;
        friend class writer;

        SGCL_INLINE_HOT stream(detail::Bound b, const detail::StreamTable* table) noexcept
        : _owner(std::move(b.owner)), _object(b.object), _table(b.object ? table : nullptr) {
        }

        // The table, or the logic_error of an empty stream at the call
        SGCL_INLINE_HOT const detail::StreamTable& _ops() const {
            if (!_table) [[unlikely]] {
                detail::used_empty_value("io::stream");
            }
            return *_table;
        }

        tracked_ptr<const void> _owner;
        void* _object = nullptr;
        const detail::StreamTable* _table = nullptr;
    };

    // an empty stream makes an empty half
    SGCL_INLINE_HOT reader::reader(const stream& s) noexcept
    : reader(s._owner, s._object, s._table ? s._table->reader : nullptr) {
    }

    SGCL_INLINE_HOT writer::writer(const stream& s) noexcept
    : writer(s._owner, s._object, s._table ? s._table->writer : nullptr) {
    }

    // A source read at positions that knows its size, as one value (what
    // opening an archive from any source needs: DESIGN 732, 734): reader_at
    // + seeker, made from what io::reader is made from, of a type that
    // declares both (io::file, net::sftp::file, a type of the program's);
    // io::fs_file reads at positions but does not seek, and a pread-only
    // type of the program's is refused the same way. An empty random
    // source: operator bool is false and == compares; every other
    // operation throws std::logic_error at the call, an async form before a
    // task is made (DESIGN 781).
    class random_source {
    public:
        using families = sgcl::families<family::reader_at, family::seeker>;

        random_source() noexcept = default;
        random_source(const random_source&) noexcept = default;
        random_source(random_source&&) noexcept = default;
        random_source& operator=(const random_source&) noexcept = default;
        random_source& operator=(random_source&&) noexcept = default;

        template<class H>
        requires detail::Handle<H> && detail::Lists<H> && req::declares<H, family::reader_at> && req::declares<H, family::seeker>
        SGCL_INLINE_HOT random_source(const H& h) noexcept
        : random_source(detail::bind_handle(h), &detail::random_table<detail::TableType<H>>()) {
        }

        template<class T>
        requires detail::Lists<T> && req::declares<T, family::reader_at> && req::declares<T, family::seeker> && detail::RandomPointee<T>
        SGCL_INLINE_HOT random_source(const tracked_ptr<T>& p) noexcept
        : random_source(detail::bind(p), &detail::random_table<T>()) {
        }

        template<class T>
        requires detail::Lists<T> && req::declares<T, family::reader_at> && req::declares<T, family::seeker> && detail::RandomPointee<T>
        SGCL_INLINE_HOT random_source(const root_ptr<T>& p) noexcept
        : random_source(detail::bind(p), &detail::random_table<T>()) {
        }

        template<class T>
        requires detail::Lists<T> && req::declares<T, family::reader_at> && req::declares<T, family::seeker> && detail::RandomPointee<T>
        SGCL_INLINE_HOT random_source(sgcl::unique_ptr<T>&& u) noexcept
        : random_source(detail::bind(std::move(u)), &detail::random_table<T>()) {
        }

        template<class S>
        requires detail::Temporary<S> && detail::Lists<S> && req::declares<S, family::reader_at> && req::declares<S, family::seeker>
        SGCL_INLINE_HOT random_source(S&& s) noexcept(detail::nothrow_bind<S>())
        : random_source(detail::bind_temporary(std::forward<S>(s)), &detail::random_table<detail::Plain<S>>()) {
        }

        template<class S>
        requires detail::Static<S> && detail::Lists<S> && req::declares<S, family::reader_at> && req::declares<S, family::seeker>
        SGCL_INLINE_HOT random_source(S& s) noexcept
        : random_source(detail::bind_static(s), &detail::random_table<S>()) {
        }

        template<class S>
        requires detail::PlainLvalue<S&> && detail::Lists<S> && req::declares<S, family::reader_at> && req::declares<S, family::seeker>
        random_source(S&) = delete;

        SGCL_INLINE_HOT ~random_source() {
            *const_cast<void* volatile*>(&_object) = nullptr;
        }

        // pread: at most buffer.size() bytes from offset, 0 at the end, the
        // source's own position untouched; the async form the class's own,
        // else read_at on the blocking pool
        SGCL_INLINE_HOT expected<size_t, error> read_at(span<byte> buffer, uint64_t offset) const {
            return _ops().read_at(*this, _object, buffer, offset);
        }

        SGCL_INLINE_HOT async::task<expected<size_t, error>> async_read_at(const slice<byte>& buffer, uint64_t offset) const {
            return _ops().async_read_at(*this, _object, buffer, offset);
        }

        SGCL_INLINE_HOT expected<uint64_t, error> seek(int64_t offset, seek_from from = seek_from::begin) const {
            return _ops().seek(*this, _object, offset, from);
        }

        // The size, the position kept (the class's: fstat, the tree's stat,
        // the server's)
        SGCL_INLINE_HOT expected<uint64_t, error> stream_size() const {
            return _ops().stream_size(*this, _object);
        }

        // The position; the position put back at the start
        SGCL_API expected<uint64_t, error> tell() const;

        SGCL_API expected<void, error> rewind() const;

        SGCL_INLINE_HOT bool has_async_read_at() const {
            return _ops().has_async_read_at;
        }

        SGCL_INLINE_HOT explicit operator bool() const noexcept {
            return _table != nullptr;
        }

        SGCL_INLINE_HOT friend bool operator==(const random_source& a, const random_source& b) noexcept {
            return a._object == b._object;
        }

    private:
        friend struct detail::ValueAccess;

        SGCL_INLINE_HOT random_source(detail::Bound b, const detail::RandomTable* table) noexcept
        : _owner(std::move(b.owner)), _object(b.object), _table(b.object ? table : nullptr) {
        }

        // The table, or the logic_error of an empty random source at the call
        SGCL_INLINE_HOT const detail::RandomTable& _ops() const {
            if (!_table) [[unlikely]] {
                detail::used_empty_value("io::random_source");
            }
            return *_table;
        }

        tracked_ptr<const void> _owner;
        void* _object = nullptr;
        const detail::RandomTable* _table = nullptr;
    };

    namespace detail {
        template<class T>
        const RandomTable& make_random_table() noexcept {
            static_assert(sizeof(T) > 0, "a hidden state's table is the library's: declare its specialization beside the handle");
            static constexpr RandomTable table = {
                [](const random_source&, void* object, span<byte> buffer, uint64_t offset) -> expected<size_t, error> {
                    return static_cast<T*>(object)->read_at(buffer, offset);
                },
                [](const random_source& self, void* object, slice<byte> buffer, uint64_t offset) -> async::task<expected<size_t, error>> {
                    if constexpr (HasAsyncReadAt<T>) {
                        (void)self;
                        return static_cast<T*>(object)->async_read_at(buffer, offset);
                    } else {
                        (void)object;
                        return read_at_on_pool(self, std::move(buffer), offset);
                    }
                },
                [](const random_source&, void* object, int64_t offset, seek_from from) -> expected<uint64_t, error> {
                    return static_cast<T*>(object)->seek(offset, from);
                },
                [](const random_source& self, void* object) -> expected<uint64_t, error> {
                    if constexpr (HasStreamSize<T>) {
                        (void)self;
                        return static_cast<T*>(object)->stream_size();
                    } else {
                        (void)object;
                        return stream_size_by_seek(self);   // a hidden state without one: the end, the position, back
                    }
                },
                HasAsyncReadAt<T>
            };
            return table;
        }

        template<class T>
        const RandomTable& random_table() noexcept {
            return make_random_table<T>();
        }
    }

    // A reader of the first n bytes of r, then the end
    class limit_reader final : public mixin::reader<limit_reader> {
    public:
        using families = sgcl::families<family::reader>;

        // An empty r is refused at the call (std::invalid_argument, DESIGN 782)
        SGCL_INLINE_HOT limit_reader(const io::reader& r, uint64_t n)
        : _reader(detail::kept(r, "io::limit_reader", "reader")), _remaining(n) {
        }

        SGCL_INLINE_HOT expected<size_t, error> read(span<byte> buffer) {
            if (_remaining == 0 || buffer.empty()) {
                return 0;
            }
            auto r = _reader.read(buffer.first(static_cast<size_t>(std::min<uint64_t>(buffer.size(), _remaining))));
            if (r) {
                _remaining -= *r;
            }
            return r;
        }

        SGCL_API async::task<expected<size_t, error>> async_read(slice<byte> buffer) noexcept;

        SGCL_INLINE_HOT uint64_t remaining() const noexcept {
            return _remaining;
        }

    private:
        friend struct detail::SourceBounce;

        // read hands the caller's span on to r, cut to what remains
        // (reader.h: SourceBounce); nothing remaining is the end, no read
        SGCL_INLINE_HOT bool _reads_through_async(size_t request) const noexcept {
            return _remaining != 0 && detail::reads_through_async(_reader, static_cast<size_t>(std::min<uint64_t>(request, _remaining)));
        }

        io::reader _reader;
        uint64_t _remaining;
    };

    // A reader that writes what it reads to w as well (io.TeeReader); an
    // error of the write is the read's error
    class tee_reader final : public mixin::reader<tee_reader> {
    public:
        using families = sgcl::families<family::reader>;

        // An empty r or w is refused at the call (DESIGN 782)
        SGCL_INLINE_HOT tee_reader(const io::reader& r, const io::writer& w)
        : _reader(detail::kept(r, "io::tee_reader", "reader")), _writer(detail::kept(w, "io::tee_reader", "writer")) {
        }

        SGCL_INLINE_HOT expected<size_t, error> read(span<byte> buffer) {
            auto r = _reader.read(buffer);
            if (r && *r) {
                auto w = _writer.write(buffer.first(*r));
                if (!w) {
                    return detail::fail(w);
                }
            }
            return r;
        }

        SGCL_API async::task<expected<size_t, error>> async_read(slice<byte> buffer) noexcept;

    private:
        friend struct detail::SourceBounce;

        SGCL_INLINE_HOT bool _reads_through_async(size_t request) const noexcept {
            return detail::reads_through_async(_reader, request);
        }

        io::reader _reader;
        io::writer _writer;
    };

    // The readers one after another, as one stream
    class multi_reader final : public mixin::reader<multi_reader> {
    public:
        using families = sgcl::families<family::reader>;

        // An empty reader among them is refused at the call (DESIGN 782)
        SGCL_INLINE_HOT explicit multi_reader(vector<io::reader> readers)   // by value: a vector's copy copies the elements, its move does not
        : _readers(detail::every_kept(std::move(readers), "io::multi_reader", "reader")) {
        }

        SGCL_API expected<size_t, error> read(span<byte> buffer);

        SGCL_API async::task<expected<size_t, error>> async_read(slice<byte> buffer) noexcept;

    private:
        friend struct detail::SourceBounce;

        // any reader still to be read (its read gets the caller's span)
        SGCL_INLINE_HOT bool _reads_through_async(size_t request) const noexcept {
            return std::any_of(_readers.begin() + static_cast<std::ptrdiff_t>(_current), _readers.end(), [request](const io::reader& r) noexcept { return detail::reads_through_async(r, request); });
        }

        vector<io::reader> _readers;
        size_t _current = 0;
    };

    // A writer that writes to every one of the writers; the first error
    // stops it
    class multi_writer final : public mixin::writer<multi_writer> {
    public:
        using families = sgcl::families<family::writer>;

        using mixin::writer<multi_writer>::write;
        using mixin::writer<multi_writer>::async_write;

        // An empty writer among them is refused at the call (DESIGN 782)
        SGCL_INLINE_HOT explicit multi_writer(vector<io::writer> writers)
        : _writers(detail::every_kept(std::move(writers), "io::multi_writer", "writer")) {
        }

        SGCL_API expected<size_t, error> write(span<const byte> data);

        SGCL_API async::task<expected<size_t, error>> async_write(slice<const byte> data) noexcept;

    private:
        vector<io::writer> _writers;
    };

    // A reader that hands on what r reads after f has changed it in place
    // (f(span<byte>) with the bytes just read, the caller's memory, of which
    // f keeps nothing past its call): the most common wrapper, in both
    // forms, each over the source's own
    template<class F>
    class transform_reader final : public mixin::reader<transform_reader<F>> {
    public:
        using families = sgcl::families<family::reader>;

        // An empty r is refused at the call (DESIGN 782)
        SGCL_INLINE_HOT transform_reader(const io::reader& r, F f)
        : _reader(detail::kept(r, "io::transform_reader", "reader")), _f(std::move(f)) {
        }

        SGCL_INLINE_HOT expected<size_t, error> read(span<byte> buffer) {
            auto r = _reader.read(buffer);
            if (r && *r) {
                _f(buffer.first(*r));
            }
            return r;
        }

        async::task<expected<size_t, error>> async_read(slice<byte> buffer) noexcept {
            auto r = co_await _reader.async_read(buffer);
            if (r && *r) {
                _f(span<byte>(buffer.first(*r)));
            }
            co_return r;
        }

    private:
        friend struct detail::SourceBounce;

        SGCL_INLINE_HOT bool _reads_through_async(size_t request) const noexcept {
            return detail::reads_through_async(_reader, request);
        }

        io::reader _reader;
        F _f;
    };

    template<class F>
    transform_reader(reader, F) -> transform_reader<F>;

    // The writer that drops everything (io.Discard): an object the library
    // keeps for the life of the process, as io::stdout is, written to as it
    // stands: io::copy(io::discard, r)
    class discard_writer final : public mixin::writer<discard_writer> {
    public:
        using families = sgcl::families<family::writer>;

        using mixin::writer<discard_writer>::write;
        using mixin::writer<discard_writer>::async_write;

        SGCL_INLINE_HOT expected<size_t, error> write(span<const byte> data) noexcept {
            return data.size();
        }

        SGCL_API async::task<expected<size_t, error>> async_write(slice<const byte> data) noexcept;
    };

    SGCL_API extern constinit discard_writer discard;

    namespace detail {
        template<>
        inline constexpr bool ProcessLifetime<discard_writer> = true;
    }

    // A growing block of bytes in memory that is read from the front and
    // written at the back (bytes.Buffer), a vector inside the managed
    // object. A read consumes; data() is what remains, a view valid until
    // the next write, text() the same as a string.
    //
    // It seeks as a file does, for writing: the write position counts from
    // the first byte held (data()), follows the end until a seek moves it,
    // and a write there overwrites what is held and runs on past the end;
    // a seek past the end is allowed, and a write there fills the gap with
    // zeros (os.File, pwrite). Reads still consume from the front, and the
    // position moves back with the bytes they take. A seek before the first
    // byte is std::errc::invalid_argument. What a writer that must come
    // back to its start needs (7z's signature header), in memory.
    //
    // The state of a buffer, the object its handles share (io::buffer
    // below): the bytes and the two positions.
    namespace detail {
    class BufferState final {
        // ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
        static void _abi_layout() noexcept {
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winvalid-offsetof"
            static_assert(sizeof(BufferState) == 48);
            static_assert(alignof(BufferState) == 8);
            static_assert(offsetof(BufferState, _data) == 0);
            static_assert(offsetof(BufferState, _read) == 24);
            static_assert(offsetof(BufferState, _put) == 32);
            static_assert(offsetof(BufferState, _at_end) == 40);
#pragma GCC diagnostic pop
        }
#endif
        // ABI layout end
    public:
        BufferState() noexcept = default;

        SGCL_INLINE_HOT explicit BufferState(span<const byte> initial) noexcept
        : _data(initial.begin(), initial.end()) {
        }

        SGCL_INLINE_HOT expected<size_t, error> read(span<byte> out) noexcept {
            if (out.empty()) {
                return 0;
            }
            size_t n = std::min(out.size(), size());
            if (n) {
                sgcl::detail::copy_bytes(out.data(), _data.data() + _read, n);
                _read += n;
                if (!_at_end) {
                    _put = _put > n ? _put - n : 0;
                }
                if (_read == _data.size()) {
                    bool at_end = _at_end;
                    size_t put = _put;
                    clear();
                    _at_end = at_end;
                    _put = put;
                }
            }
            return n;
        }

        SGCL_API async::task<expected<size_t, error>> async_read(slice<byte> out) noexcept;

        SGCL_INLINE_HOT expected<size_t, error> write(span<const byte> in) {
            if (_at_end) {
                const size_t held = _data.size();
                if (in.size() == 1 && held < _data.capacity()) {   // io::write(w, byte): a store, no range insert (io.buf, regress-modules 2)
                    _data.push_back(in[0]);
                    return 1;
                }
                // an append that fits the capacity: the bytes copied into the
                // tail and the count raised, what the vector's range insert
                // does there, without its call (a 24-byte text through
                // io::writer, bench_io writetext); from 32 bytes copy_bytes
                // makes its one call, detail::copy_long. A source that starts
                // inside the vector's own block (a slice data() gave before a
                // clear(), whose bytes now lie past the size, where this
                // copy writes) is moved instead: one subtraction and one
                // compare, the address unsigned
                if (in.size() <= _data.capacity() - held) [[likely]] {
                    sgcl::detail::VectorOverwrite::grow_within_capacity(_data, held + in.size());   // every new byte written below
                    if (uintptr_t(in.data()) - uintptr_t(_data.data()) < _data.capacity()) [[unlikely]] {
                        _move_within(held, in);
                    } else {
                        sgcl::detail::copy_bytes(_data.data() + held, in.data(), in.size());
                    }
                    return in.size();
                }
                if (_read) [[unlikely]] {   // the capacity first: the test insert makes too
                    return _slide_append(in);
                }
                _data.insert(_data.end(), in.begin(), in.end());
                return in.size();
            }
            return _write_at(in);
        }

        // The write position moved: to offset from the first byte held, from
        // the position, or from the end; the new position. One before the
        // first byte is invalid_argument, one past what int64_t holds
        // value_too_large, and the position stays
        SGCL_API expected<uint64_t, error> seek(int64_t offset, seek_from from = seek_from::begin) noexcept;

        SGCL_API async::task<expected<size_t, error>> async_write(slice<const byte> in) noexcept;

        // What io::copy calls with a buffer as the source (the table's
        // write_to entry, reader.h): what it holds, in one write to any
        // writer as a value; the bytes written are taken from the front, as a
        // read takes them (the buffer itself as the writer appends a copy
        // and keeps it, as Go's io.Copy(b, b) does)
        SGCL_INLINE_HOT expected<size_t, error> write_to(const io::writer& w) {
            auto r = w.write(data());
            if (r) {
                _consume(*r);
            }
            return r;
        }

        // The same in a task, what io::async_copy calls: the writer's value
        // in the frame, its owner holding the writer across the wait
        SGCL_API async::task<expected<size_t, error>> async_write_to(io::writer w) noexcept;

        SGCL_INLINE_HOT slice<const byte> data() const noexcept {
            // rules-lint: ok E5: _read never passes _data.size(): _consume clamps it, and every rebuild sets it to 0
            return _data.as_slice(_read);
        }

        // What remains, as a string (a copy)
        SGCL_INLINE_HOT string text() const {
            return detail::text_of(data());
        }

        SGCL_INLINE_HOT size_t size() const noexcept {
            return _data.size() - _read;
        }

        SGCL_INLINE_HOT bool empty() const noexcept {
            return size() == 0;
        }

        SGCL_INLINE_HOT void clear() noexcept {
            _data.clear();
            _read = 0;
            _put = 0;
            _at_end = true;
        }

        // Room for n bytes from the first byte not yet read: the vector's
        // reserve counts from its front, so the sum with what reads left
        // there is tested first (a count near SIZE_MAX wrapped it into a
        // small reserve that threw nothing); past the largest vector, the
        // vector's own length_error (SIZE_MAX), the buffer as it was
        SGCL_INLINE_HOT void reserve(size_t n) {
            _data.reserve(n <= _data.max_size() - _read ? _read + n : SIZE_MAX);
        }

        // Takes the bytes out, leaving the buffer empty
        SGCL_INLINE_HOT vector<byte> release() noexcept {
            vector<byte> out(_data.begin() + _read, _data.end());
            clear();
            return out;
        }

    private:
        // A write at the position a seek set: over what is held from there
        // and on past the end, a gap filled with zeros first. A size past
        // the largest vector is length_error before anything changes; bytes
        // of the buffer's own block (what it holds, and past it what a slice
        // taken before a clear() still views) are copied aside first, since
        // the overwrite would change them under the copy (pwrite writes what
        // it was given)
        SGCL_API expected<size_t, error> _write_at(span<const byte> in);

        // An append that would grow the vector while reads have consumed
        // its front: the live bytes and the new ones into a new vector,
        // with room for one more of the larger of the two, the consumed
        // front left behind. Else a queue
        // that is never read empty (a reader that leaves a byte behind
        // each time) would keep every byte ever written: 4096 rounds of a
        // 4 KiB write held 33.5 MB for 4 KiB live. A slice that data()
        // gave keeps the old vector, its bytes unchanged
        SGCL_API expected<size_t, error> _slide_append(span<const byte> in);

        // The append's copy where its source lies in the vector's own
        // block: a move, out of line, so the common path stays as short
        SGCL_API void _move_within(size_t held, span<const byte> in) noexcept;

        // n bytes taken from the front, as a read takes them
        SGCL_API void _consume(size_t n) noexcept;

        vector<byte> _data;
        size_t _read = 0;   // the front: consumed up to here
        size_t _put = 0;    // the write position from the front, when not at the end
        bool _at_end = true;
    };
    }

    // A buffer as a handle: one tracked word to the state above, copied
    // and passed by value, the copies sharing one buffer. `io::buffer out;`
    // makes its state at once, as every other constructor does, so that a
    // copy always shares it and the word is written only by the
    // constructors and the assignments, as any tracked_ptr's. A handle is a
    // tracked word: on a stack, in a task, in a managed object; in a global
    // or a std container, a root_ptr to it, as to any managed object.
    class buffer final
    : public mixin::reader<buffer>
    , public mixin::seeker<buffer>
    , public mixin::writer<buffer> {
    public:
        using families = sgcl::families<family::reader, family::seeker, family::writer>;

        using mixin::writer<buffer>::write;
        using mixin::writer<buffer>::async_write;

        SGCL_INLINE_HOT buffer() noexcept
        : _state(make_tracked<detail::BufferState>()) {
        }

        buffer(const buffer&) noexcept = default;
        buffer(buffer&&) noexcept = default;
        buffer& operator=(const buffer&) noexcept = default;
        buffer& operator=(buffer&&) noexcept = default;

        SGCL_INLINE_HOT explicit buffer(span<const byte> initial) noexcept
        : _state(make_tracked<detail::BufferState>(initial)) {
        }

        // A text's bytes copied in: a string, a literal, a std::string, a
        // text slice, read as a view beside the bytes' span (DESIGN 963)
        SGCL_INLINE_HOT explicit buffer(string_view initial) noexcept
        : buffer(detail::bytes_of(initial)) {
        }

        // A char array is read up to its first NUL or its end, never past
        // (RULES 4, DESIGN 980): the better match for an array, which never
        // decays into the view's strlen
        template<size_t N>
        SGCL_INLINE_HOT explicit buffer(const char (&initial)[N]) noexcept
        : buffer(sgcl::detail::array_text<char, std::char_traits<char>>(initial)) {
        }

        // A null pointer is no text (a string_view would take it, C++20)
        buffer(std::nullptr_t) = delete;

        // A read consumes from the front; of an empty buffer, 0
        SGCL_INLINE_HOT expected<size_t, error> read(span<byte> out) const noexcept {
            return _get()->read(out);
        }

        SGCL_INLINE_HOT async::task<expected<size_t, error>> async_read(const slice<byte>& out) const noexcept {
            return _get()->async_read(out);
        }

        SGCL_INLINE_HOT expected<size_t, error> write(span<const byte> in) const {
            return _get()->write(in);
        }

        SGCL_INLINE_HOT async::task<expected<size_t, error>> async_write(const slice<const byte>& in) const noexcept {
            return _get()->async_write(in);
        }

        // The write position moved: to offset from the first byte held, from
        // the position, or from the end; the new position
        SGCL_INLINE_HOT expected<uint64_t, error> seek(int64_t offset, seek_from from = seek_from::begin) const noexcept {
            return _get()->seek(offset, from);
        }

        // What io::copy calls with a buffer as the source: what it holds,
        // in one write to any writer as a value
        SGCL_INLINE_HOT expected<size_t, error> write_to(const io::writer& w) const {
            return _get()->write_to(w);
        }

        // The same in a task, what io::async_copy calls
        SGCL_INLINE_HOT async::task<expected<size_t, error>> async_write_to(io::writer w) const noexcept {
            return _get()->async_write_to(std::move(w));
        }

        // What remains: a view valid until the next write; as a string (a copy)
        SGCL_INLINE_HOT slice<const byte> data() const noexcept {
            return _get()->data();
        }

        SGCL_INLINE_HOT string text() const {
            return _get()->text();
        }

        SGCL_INLINE_HOT size_t size() const noexcept {
            return _get()->size();
        }

        SGCL_INLINE_HOT bool empty() const noexcept {
            return size() == 0;
        }

        SGCL_INLINE_HOT void clear() const noexcept {
            _get()->clear();
        }

        SGCL_INLINE_HOT void reserve(size_t n) const {
            _get()->reserve(n);
        }

        // Takes the bytes out, leaving the buffer empty
        [[nodiscard]] SGCL_INLINE_HOT vector<byte> release() const noexcept {
            return _get()->release();
        }

        // The same buffer: the same state
        SGCL_INLINE_HOT friend bool operator==(const buffer& a, const buffer& b) noexcept {
            return a._state == b._state;
        }

    private:
        friend struct detail::HandleAccess;

        SGCL_INLINE_HOT detail::BufferState* _get() const noexcept {
            return _state.get();
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::BufferState>& _stream_state() const noexcept {
            return _state;
        }

        // The handle's word, for the atomics (core/detail/handle_word.h)
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT buffer(sgcl::detail::FromWord, const tracked_ptr<detail::BufferState>& w) noexcept
        : _state(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::BufferState>& _handle_word() noexcept {
            return _state;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::BufferState>& _handle_word() const noexcept {
            return _state;
        }

        tracked_ptr<detail::BufferState> _state;
    };

    namespace detail {
        template<>
        inline constexpr bool IsStreamHandle<buffer> = true;
    }
}
