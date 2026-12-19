//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/async/coroutine.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/core/root_ptr.h>
#include <sgcl/core/unique_ptr.h>
#include <sgcl/io/error.h>
#include <sgcl/io/family.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>

#include <cassert>
#include <cerrno>
#include <concepts>
#include <cstddef>
#include <type_traits>
#include <utility>

namespace sgcl::inline v1::io {
    class reader;
    class writer;
    class stream;

    namespace mixin {
        template<class D>
        class reader;
    }

    namespace detail {
        template<>
        inline constexpr bool IsValue<io::reader> = true;

        // The operations of a reader's type, called through the object: the
        // primitives (the half the class lacks made here), and the derived
        // operations, each the class's own method where the class has one
        // (ConnImpl's read_all with its line buffer, a buffer's write_to
        // that hands over what it holds), else the body compiled once in
        // src/io/reader.cpp over the value
        struct ReaderTable {
            expected<size_t, error> (*read)(const reader& self, void* object, span<byte> buffer);   // the caller's memory, kept by nothing past the call (DESIGN 833)
            async::task<expected<size_t, error>> (*async_read)(const reader& self, void* object, slice<byte> buffer);
            expected<void, error> (*close)(const reader& self, void* object);
            async::task<expected<void, error>> (*async_close)(const reader& self, void* object);
            expected<size_t, error> (*read_full)(const reader& self, void* object, span<byte> buffer);
            async::task<expected<size_t, error>> (*async_read_full)(reader self, void* object, slice<byte> buffer);
            expected<vector<byte>, error> (*read_all)(const reader& self, void* object);
            async::task<expected<vector<byte>, error>> (*async_read_all)(reader self, void* object);
            expected<string, error> (*read_all_text)(const reader& self, void* object);
            async::task<expected<string, error>> (*async_read_all_text)(reader self, void* object);
            expected<size_t, error> (*write_to)(const reader& self, void* object, const writer& w);   // the class's own way to hand its bytes to a writer (Go's WriterTo), else null
            async::task<expected<size_t, error>> (*async_write_to)(reader self, void* object, writer w);
            int (*fd)(void* object);
            int (*dup_fd)(void* object);
            bool (*source_reads_through_async)(const void* object, size_t request) noexcept;   // a wrapper's answer for the reader it reads from and a read of `request` bytes (SourceBounce), else null
            bool has_read;
            bool has_async_read;
            bool has_close;
        };

        template<class T>
        const ReaderTable& reader_table() noexcept;

        // The derived operations over any reader, compiled once (src/io/reader.cpp)
        SGCL_API expected<size_t, error> generic_read_full(const reader& self, void* object, span<byte> buffer);
        SGCL_API async::task<expected<size_t, error>> generic_async_read_full(reader self, void* object, slice<byte> buffer) noexcept;
        SGCL_API expected<vector<byte>, error> generic_read_all(const reader& self, void* object);
        SGCL_API async::task<expected<vector<byte>, error>> generic_async_read_all(reader self, void* object) noexcept;
        SGCL_API expected<string, error> generic_read_all_text(const reader& self, void* object);
        SGCL_API async::task<expected<string, error>> generic_async_read_all_text(reader self, void* object) noexcept;

        // The close of a stream that has none
        SGCL_API async::task<expected<void, error>> closed_now() noexcept;

        // The halves a class lacks, made from the other: the blocking call
        // on the pool (the value copied into the job, so the stream lives
        // while it runs); a task waited for on this thread is made in the table
        SGCL_API async::task<expected<size_t, error>> read_on_pool(reader self, slice<byte> buffer) noexcept;

        // read of a class that has only async_read, whose slice must hold
        // its owner while the task may run: a managed block of the
        // request's size (io::detail::AsyncStage::room), the task waited
        // for on this thread, what it read copied into the caller's memory
        SGCL_API expected<size_t, error> read_through_async(const reader& self, span<byte> buffer);

        // read_full of a value whose read goes through the bounce, from
        // `done` bytes already in the buffer's front on: one managed block
        // for the rest of the operation, of the rest's size up to 1 MB
        // (reader.cpp: BounceChunk; AsyncStage rounds a request up to 8 or
        // 32 KB), filled by the async form a chunk at a time, each waited
        // for and copied out; an end part way is errc::unexpected_eof with
        // the whole operation's count
        SGCL_API expected<size_t, error> read_full_through_async(const reader& self, span<byte> buffer, size_t done);

        // Whether a derived read of so many bytes of a value runs its
        // async form once rather than a loop over read: a class with
        // async_read alone (its read is that bounce, a block sized by the
        // request whatever the stream gives), or a wrapper whose read
        // reaches such a reader (limit_reader, tee_reader, transform_reader
        // and multi_reader hand the caller's span on, limit_reader cut to
        // what remains; buffered_reader answers yes only for a request of
        // 8 KB or more — a smaller one its block serves by a copy, or a
        // refill of the block does, a spawn on its own block and no block
        // of the bounce). The derived operations that would call read in a
        // loop (read_all, read_all_text, read_full) ask once, with the
        // request's size (the rest of the stream for read_all), and run
        // their async form once instead, so that a stream arriving in
        // small pieces costs no block per piece of the remaining size (a
        // quadratic cost, review of 831); through a buffered_reader that
        // async form gives what the block holds and then hands a room of
        // 8 KB or more straight to the source. A wrapper answers through a
        // private _reads_through_async(request), which this friend reaches
        // for the table (tables.h)
        struct SourceBounce {
            template<class T>
            static constexpr bool has = requires(const T& t, size_t n) { requires std::same_as<decltype(t._reads_through_async(n)), bool>; requires noexcept(t._reads_through_async(n)); };   // nested requirements: see StreamDescriptor

            template<class T>
            static bool of(const void* object, size_t request) noexcept {
                return static_cast<const T*>(object)->_reads_through_async(request);
            }
        };

        SGCL_API async::task<expected<void, error>> close_on_pool(reader self) noexcept;

        // The provider's binding of a plain class for the duration of its
        // own member's call (mixin/reader.h): never a public path
        struct Borrowed {};

        // The descriptor of a reader's or a writer's stream duplicated for
        // a child process (io::command): a dup above 2 and close-on-exec,
        // made while the stream holds the descriptor where it can (a
        // stream's dup_for_child, public in a state of detail, private
        // with this struct a friend in a public type: a file's, under its
        // descriptor's hold, so that a close meanwhile cannot give the
        // number to another file, its mode changed and recorded there),
        // else from fd(), an open file in non-blocking mode put in blocking
        // mode here (a stream of the program's own: nothing records its
        // mode); -1 and errno (EBADF for a stream without one, or closed)
        struct StreamDescriptor {
            SGCL_API static int dup(const reader& r) noexcept;
            SGCL_API static int dup(const writer& w) noexcept;

            // Whether T gives its own dup (checked here, where a private
            // dup_for_child is reachable: the types that have one assert it
            // after their class, so a lookup that missed it never falls
            // back to fd() unnoticed). Nested requirements here and in fd_of,
            // not `{ e } -> concept`: clang's AST dump (Apple clang 21)
            // crashes on an unsatisfied compound requirement, and the inline
            // rule of tools/header_budget.py reads that dump
            template<class T>
            static constexpr bool has_dup_for_child = requires(T& t) { t.dup_for_child(); requires std::convertible_to<decltype(t.dup_for_child()), int>; };

            template<class T>
            static int of(void* object) noexcept {
                if constexpr (has_dup_for_child<T>) {
                    return static_cast<T*>(object)->dup_for_child();
                } else if constexpr (requires(T& t) { t.fd(); requires std::convertible_to<decltype(t.fd()), int>; }) {
                    const int fd = static_cast<T*>(object)->fd();
                    if (fd < 0) {
                        errno = EBADF;
                        return -1;
                    }
                    const int own = ::fcntl(fd, F_DUPFD_CLOEXEC, 3);
                    if (own >= 0) {
                        // the mode as Go's File.Fd() leaves it: a child's read
                        // or write never fails with EAGAIN (audit io-slog 7)
                        if (const int status = ::fcntl(own, F_GETFL); status >= 0 && (status & O_NONBLOCK)) {
                            (void)::fcntl(own, F_SETFL, status & ~O_NONBLOCK);
                        }
                    }
                    return own;
                } else {
                    (void)object;
                    errno = EBADF;
                    return -1;
                }
            }
        };
    }

    // Any reader, as a value (Go's interface value; MIXINS.md §8): the
    // tracked_ptr of what keeps the object, the object, the table of its
    // type's operations. Three words; a copy is the same stream; it may be
    // a field, a capture, a coroutine parameter or sent to another thread,
    // because its owner holds the object, and a cycle through it is
    // collected. Made from a handle of the library (its state bound, so the
    // handle may go first), a tracked_ptr or a root_ptr (held), a unique_ptr
    // from make_tracked given as a temporary (taken over), a temporary or a
    // callable (copied into a managed object of its own), a type the program
    // cannot change through sgcl::family_traits, and the streams the
    // library keeps for the life of the process (io::stdin, io::stdout,
    // io::stderr, io::discard). An lvalue of any other object does not
    // bind (a deleted constructor): a program's stream is made with
    // make_tracked and passed as a tracked_ptr (DESIGN 734 point 5).
    //
    // The half the class lacks is made here, and only here: read of a
    // class that has only async_read waits for its task on this thread,
    // given a managed block of the request's size whose bytes are copied
    // into the caller's span after (the class's slice must hold its owner;
    // the block and the copy are that path's cost, beside the task's),
    // async_read of one that has only read runs it on the blocking pool
    // (async/blocking.h), which a socket read waiting for data would hold;
    // has_read() and has_async_read() tell which halves are the class's
    // own. close and async_close are the class's when it has them (Go's
    // ReadCloser): a file held as an io::reader is closed through it.
    //
    // An empty reader (default-constructed, or made of a null pointer, an
    // empty unique_ptr or an empty handle): operator bool is false and ==
    // compares; every other operation, close and the observers included,
    // throws std::logic_error at the call, an async form before a task is
    // made (DESIGN 781): one test of the table word the call loads anyway.
    class reader {
    public:
        using families = sgcl::families<family::reader, family::closer>;

        reader() noexcept = default;
        reader(const reader&) noexcept = default;
        reader(reader&&) noexcept = default;
        reader& operator=(const reader&) noexcept = default;
        reader& operator=(reader&&) noexcept = default;

        // A handle of the library: its state bound, never the handle object
        template<class H>
        requires detail::Handle<H> && detail::Lists<H> && req::declares<H, family::reader>
        SGCL_INLINE_HOT reader(const H& h) noexcept
        : reader(detail::bind_handle(h), &detail::reader_table<detail::TableType<H>>()) {
        }

        // A tracked_ptr, a root_ptr: the object held; a null pointer makes
        // an empty value. The table is made for T as it is, so a pointer
        // to a const object binds only an object that reads as a const one,
        // and every call through it is chosen on the const object (family.h:
        // ReaderPointee; DESIGN 774)
        template<class T>
        requires detail::Lists<T> && req::declares<T, family::reader> && detail::ReaderPointee<T>
        SGCL_INLINE_HOT reader(const tracked_ptr<T>& p) noexcept
        : reader(detail::bind(p), &detail::reader_table<T>()) {
        }

        template<class T>
        requires detail::Lists<T> && req::declares<T, family::reader> && detail::ReaderPointee<T>
        SGCL_INLINE_HOT reader(const root_ptr<T>& p) noexcept
        : reader(detail::bind(p), &detail::reader_table<T>()) {
        }

        // A unique_ptr from make_tracked, given as a temporary: taken over
        template<class T>
        requires detail::Lists<T> && req::declares<T, family::reader> && detail::ReaderPointee<T>
        SGCL_INLINE_HOT reader(sgcl::unique_ptr<T>&& u) noexcept
        : reader(detail::bind(std::move(u)), &detail::reader_table<T>()) {
        }

        // A temporary, or a callable: copied into a managed object of its own
        template<class R>
        requires detail::Temporary<R> && detail::Lists<R> && req::declares<R, family::reader>
        SGCL_INLINE_HOT reader(R&& r) noexcept(detail::nothrow_bind<R>())
        : reader(detail::bind_temporary(std::forward<R>(r)), &detail::reader_table<detail::Plain<R>>()) {
        }

        // A stream the library keeps for the life of the process: no owner
        template<class S>
        requires detail::Static<S> && detail::Lists<S> && req::declares<S, family::reader>
        SGCL_INLINE_HOT reader(S& s) noexcept
        : reader(detail::bind_static(s), &detail::reader_table<S>()) {
        }

        // An lvalue of a plain object does not bind: make it with
        // make_tracked and pass the tracked_ptr, or give it as a temporary
        template<class R>
        requires detail::PlainLvalue<R&> && detail::Lists<R> && req::declares<R, family::reader>
        reader(R&) = delete;

        // A stream is a reader: the owner shared (stream.h)
        reader(const stream& s) noexcept;

        // A dead slot or frame roots nothing (RULES 3.5)
        SGCL_INLINE_HOT ~reader() {
            *const_cast<void* volatile*>(&_object) = nullptr;
        }

        // const, as a call through a pointer is: the value is not what a
        // read changes
        SGCL_INLINE_HOT expected<size_t, error> read(span<byte> buffer) const {
            return _ops().read(*this, _object, buffer);
        }

        SGCL_INLINE_HOT async::task<expected<size_t, error>> async_read(const slice<byte>& buffer) const {
            return _ops().async_read(*this, _object, buffer);
        }

        // The stream's close; of a stream that has none, nothing closed
        // and success. async_close of a stream that has only close runs it
        // on the blocking pool.
        SGCL_INLINE_HOT expected<void, error> close() const {
            return _ops().close(*this, _object);
        }

        SGCL_INLINE_HOT async::task<expected<void, error>> async_close() const {
            return _ops().async_close(*this, _object);
        }

        // Fills the whole buffer: its size; the stream ending part way is
        // errc::unexpected_eof, the bytes read the error's count(); ending
        // before the first byte is 0, the end of the stream (Go's ReadFull)
        SGCL_INLINE_HOT expected<size_t, error> read_full(span<byte> buffer) const {
            return _ops().read_full(*this, _object, buffer);
        }

        SGCL_INLINE_HOT async::task<expected<size_t, error>> async_read_full(const slice<byte>& buffer) const {
            return _ops().async_read_full(*this, _object, buffer);
        }

        // Everything to the end of the stream
        SGCL_INLINE_HOT expected<vector<byte>, error> read_all() const {
            return _ops().read_all(*this, _object);
        }

        SGCL_INLINE_HOT async::task<expected<vector<byte>, error>> async_read_all() const {
            return _ops().async_read_all(*this, _object);
        }

        SGCL_INLINE_HOT expected<string, error> read_all_text() const {
            return _ops().read_all_text(*this, _object);
        }

        SGCL_INLINE_HOT async::task<expected<string, error>> async_read_all_text() const {
            return _ops().async_read_all_text(*this, _object);
        }

        // This stream to its end, written to w: the bytes copied (io::copy)
        SGCL_API expected<size_t, error> copy_to(const writer& w) const;

        SGCL_API async::task<expected<size_t, error>> async_copy_to(writer w) const;

        SGCL_INLINE_HOT bool has_read() const {
            return _ops().has_read;
        }

        SGCL_INLINE_HOT bool has_async_read() const {
            return _ops().has_async_read;
        }

        SGCL_INLINE_HOT bool has_close() const {
            return _ops().has_close;
        }

        // The descriptor under the stream, -1 for a stream without one
        SGCL_INLINE_HOT int fd() const {
            return _ops().fd(_object);
        }

        SGCL_INLINE_HOT explicit operator bool() const noexcept {
            return _table != nullptr;
        }

        // The same stream: the same object
        SGCL_INLINE_HOT friend bool operator==(const reader& a, const reader& b) noexcept {
            return a._object == b._object;
        }

    private:
        friend struct detail::StreamDescriptor;
        friend struct detail::ValueAccess;
        friend class stream;

        template<class D>
        friend class mixin::reader;

        // an empty handle, or a null pointer, makes an empty reader
        SGCL_INLINE_HOT reader(detail::Bound b, const detail::ReaderTable* table) noexcept
        : _owner(std::move(b.owner)), _object(b.object), _table(b.object ? table : nullptr) {
        }

        // The provider's call-scoped binding of a plain class (mixin/reader.h)
        SGCL_INLINE_HOT reader(detail::Borrowed, void* object, const detail::ReaderTable* table) noexcept
        : _object(object), _table(table) {
        }

        // A stream's half (stream::as_reader)
        SGCL_INLINE_HOT reader(const tracked_ptr<const void>& owner, void* object, const detail::ReaderTable* table) noexcept
        : _owner(owner), _object(object), _table(table) {
        }

        // The table, or the logic_error of an empty reader at the call
        SGCL_INLINE_HOT const detail::ReaderTable& _ops() const {
            if (!_table) [[unlikely]] {
                detail::used_empty_value("io::reader");
            }
            return *_table;
        }

        tracked_ptr<const void> _owner;
        void* _object = nullptr;
        const detail::ReaderTable* _table = nullptr;
    };

    namespace detail {
        // Whether a derived operation is the class's own: the expression
        // valid on the class as the table has it (a const object's: only a
        // const method), and the member declared by the class itself (an
        // overload set or a template in it counts as its own; a member
        // inherited from a provider or another base is not)
        template<class T>
        constexpr bool own_read_full() noexcept {
            if constexpr (!HasReadFull<T>) {
                return false;
            } else if constexpr (!NamesReadFull<T>) {
                return true;
            } else {
                return std::is_same_v<typename MemberClass<decltype(&T::read_full)>::type, std::remove_cv_t<T>>;
            }
        }

        template<class T>
        constexpr bool own_async_read_full() noexcept {
            if constexpr (!HasAsyncReadFull<T>) {
                return false;
            } else if constexpr (!NamesAsyncReadFull<T>) {
                return true;
            } else {
                return std::is_same_v<typename MemberClass<decltype(&T::async_read_full)>::type, std::remove_cv_t<T>>;
            }
        }

        template<class T>
        constexpr bool own_read_all() noexcept {
            if constexpr (!HasReadAll<T>) {
                return false;
            } else if constexpr (!NamesReadAll<T>) {
                return true;
            } else {
                return std::is_same_v<typename MemberClass<decltype(&T::read_all)>::type, std::remove_cv_t<T>>;
            }
        }

        template<class T>
        constexpr bool own_async_read_all() noexcept {
            if constexpr (!HasAsyncReadAll<T>) {
                return false;
            } else if constexpr (!NamesAsyncReadAll<T>) {
                return true;
            } else {
                return std::is_same_v<typename MemberClass<decltype(&T::async_read_all)>::type, std::remove_cv_t<T>>;
            }
        }

        template<class T>
        constexpr bool own_read_all_text() noexcept {
            if constexpr (!HasReadAllText<T>) {
                return false;
            } else if constexpr (!NamesReadAllText<T>) {
                return true;
            } else {
                return std::is_same_v<typename MemberClass<decltype(&T::read_all_text)>::type, std::remove_cv_t<T>>;
            }
        }

        template<class T>
        constexpr bool own_async_read_all_text() noexcept {
            if constexpr (!HasAsyncReadAllText<T>) {
                return false;
            } else if constexpr (!NamesAsyncReadAllText<T>) {
                return true;
            } else {
                return std::is_same_v<typename MemberClass<decltype(&T::async_read_all_text)>::type, std::remove_cv_t<T>>;
            }
        }

        // A class with a way of its own to hand its bytes to a writer
        // (Go's WriterTo): a buffer writes what it holds in one call
        template<class T>
        concept OwnWriteTo = requires(T& t, const writer& w) { { t.write_to(w) } -> ByteCount; };

        template<class T>
        concept OwnAsyncWriteTo = requires(T& t, writer& w) { { t.async_write_to(w) } -> ByteTask; };

        template<class T>
        constexpr bool own_write_to() noexcept {
            return OwnWriteTo<T>;
        }

        template<class T>
        constexpr bool own_async_write_to() noexcept {
            return OwnAsyncWriteTo<T>;
        }

        template<class T>
        constexpr auto read_full_entry() noexcept {
            if constexpr (own_read_full<T>()) {
                return +[](const reader&, void* object, span<byte> buffer) -> expected<size_t, error> {
                    return static_cast<T*>(object)->read_full(buffer);
                };
            } else {
                return &generic_read_full;
            }
        }

        template<class T>
        constexpr auto async_read_full_entry() noexcept {
            if constexpr (own_async_read_full<T>()) {
                return +[](reader, void* object, slice<byte> buffer) -> async::task<expected<size_t, error>> {
                    return static_cast<T*>(object)->async_read_full(buffer);
                };
            } else {
                return &generic_async_read_full;
            }
        }

        template<class T>
        constexpr auto read_all_entry() noexcept {
            if constexpr (own_read_all<T>()) {
                return +[](const reader&, void* object) -> expected<vector<byte>, error> {
                    return static_cast<T*>(object)->read_all();
                };
            } else {
                return &generic_read_all;
            }
        }

        template<class T>
        constexpr auto async_read_all_entry() noexcept {
            if constexpr (own_async_read_all<T>()) {
                return +[](reader, void* object) -> async::task<expected<vector<byte>, error>> {
                    return static_cast<T*>(object)->async_read_all();
                };
            } else {
                return &generic_async_read_all;
            }
        }

        template<class T>
        constexpr auto read_all_text_entry() noexcept {
            if constexpr (own_read_all_text<T>()) {
                return +[](const reader&, void* object) -> expected<string, error> {
                    return static_cast<T*>(object)->read_all_text();
                };
            } else {
                return &generic_read_all_text;
            }
        }

        template<class T>
        constexpr auto async_read_all_text_entry() noexcept {
            if constexpr (own_async_read_all_text<T>()) {
                return +[](reader, void* object) -> async::task<expected<string, error>> {
                    return static_cast<T*>(object)->async_read_all_text();
                };
            } else {
                return &generic_async_read_all_text;
            }
        }

        template<class T>
        constexpr auto source_reads_through_async_entry() noexcept {
            if constexpr (SourceBounce::has<T>) {
                return &SourceBounce::of<T>;
            } else {
                return static_cast<bool (*)(const void*, size_t) noexcept>(nullptr);
            }
        }

        template<class T>
        constexpr auto write_to_entry() noexcept {
            if constexpr (own_write_to<T>()) {
                return +[](const reader&, void* object, const writer& w) -> expected<size_t, error> {
                    return static_cast<T*>(object)->write_to(w);
                };
            } else {
                return static_cast<expected<size_t, error> (*)(const reader&, void*, const writer&)>(nullptr);
            }
        }

        // The table of T's operations, made where T is complete. A handle
        // whose state the library hides (DESIGN 571 point 2: file, pty)
        // declares the specialization of reader_table for its state beside
        // it, and the library defines it with this
        template<class T>
        const ReaderTable& make_reader_table() noexcept;

        template<class T>
        const ReaderTable& reader_table() noexcept {
            return make_reader_table<T>();
        }
    }
}

#include <sgcl/io/writer.h>   // the tables of both (detail/tables.h) after both classes
