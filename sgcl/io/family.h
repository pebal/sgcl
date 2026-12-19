//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The families of io (DESIGN 763, MIXINS.md §2–§3): a stream is whatever
// declares the family in one line, `using families = sgcl::families<
// io::family::reader, …>;`, and meets its contract — read(span<byte>) ->
// expected<size_t, error>, write(span<const byte>), close(), seek(…), the
// primitives of the stream — checked where the stream is passed
// (req::declares<T, io::family::reader>). The synchronous primitives take
// a span: they read or write the caller's memory and keep nothing of it
// past the call; the asynchronous ones take a slice by value, which holds
// its owner for the task's life (DESIGN 833). Membership is nominal: a type with
// the methods and no line is refused. A callable of a stream's shape (a
// lambda that fills a buffer and says how much, one that takes the bytes)
// joins through the one specialization of sgcl::family_traits below; a type
// the program cannot change through its own specialization (MIXINS.md §4,
// "Foreign types"). The dynamic families (reader, writer, closer, seeker,
// reader_at, writer_at, file_system) have their values — io::reader,
// io::writer, io::stream, io::random_source, io::fs (reader.h, writer.h,
// stream.h, virtual_fs.h) — and file_status is static, read by
// mixin::file_status. No family implies another.
#pragma once

#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/io/error.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/family.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <type_traits>
#include <utility>

namespace sgcl::inline v1::io {
    enum class seek_from { begin, current, end };

    // Named by file_system's contract, complete in fs.h where the contract
    // is checked
    struct file_info;
    struct directory_entry;

    namespace detail {
        using namespace sgcl::detail;

        template<class R>
        concept ByteCount = std::convertible_to<R, expected<size_t, error>>;

        template<class R>
        concept ByteTask = std::same_as<std::remove_cvref_t<R>, async::task<expected<size_t, error>>>;

        // The primitives as methods of the class
        template<class T>
        concept MemberRead = requires(T& t, span<byte> b) { { t.read(b) } -> ByteCount; };

        template<class T>
        concept MemberAsyncRead = requires(T& t, const slice<byte>& b) { { t.async_read(b) } -> ByteTask; };

        template<class T>
        concept MemberWrite = requires(T& t, span<const byte> b) { { t.write(b) } -> ByteCount; };

        template<class T>
        concept MemberAsyncWrite = requires(T& t, const slice<const byte>& b) { { t.async_write(b) } -> ByteTask; };

        // A method of a primitive's name, or one that takes its slice: a
        // type with one is a class with members, never a callable
        template<class T>
        concept HasStreamMembers = requires { &T::read; } || requires { &T::write; } || requires { &T::async_read; } || requires { &T::async_write; }
                                || MemberRead<T> || MemberAsyncRead<T> || MemberWrite<T> || MemberAsyncWrite<T>;

        // The primitives as the object called (a lambda, a function object)
        template<class F>
        concept ReadsByCall = requires(F& f, span<byte> b) { { f(b) } -> ByteCount; };

        template<class F>
        concept AsyncReadsByCall = requires(F& f, const slice<byte>& b) { { f(b) } -> ByteTask; };

        template<class F>
        concept WritesByCall = requires(F& f, span<const byte> b) { { f(b) } -> ByteCount; };

        template<class F>
        concept VoidWritesByCall = requires(F& f, span<const byte> b) { { f(b) } -> std::same_as<void>; };

        template<class F>
        concept AsyncWritesByCall = requires(F& f, const slice<const byte>& b) { { f(b) } -> ByteTask; };

        // A callable of a stream's shape: a complete class (sizeof: an
        // incomplete type asked by a std trait is no callable) without the
        // members, invocable with a reader's or a writer's slice
        template<class F>
        concept StreamCallable = std::is_class_v<F> && requires { sizeof(F); } && !HasStreamMembers<F>
                              && (ReadsByCall<F> || AsyncReadsByCall<F> || WritesByCall<F> || VoidWritesByCall<F> || AsyncWritesByCall<F>);

        template<class F>
        inline constexpr bool CallableReads = ReadsByCall<F> || AsyncReadsByCall<F>;

        template<class F>
        inline constexpr bool CallableWrites = WritesByCall<F> || VoidWritesByCall<F> || AsyncWritesByCall<F>;
    }

    namespace family {
        struct reader;
        struct writer;
    }

    namespace detail {
        // The families a callable declares, by its shape: both where both
        // apply (a generic lambda; a lambda over span<const byte>, which a
        // span<byte> converts to, reads too)
        template<class F>
        using CallableFamilies = std::conditional_t<CallableReads<F> && CallableWrites<F>, families<family::reader, family::writer>,
                                 std::conditional_t<CallableReads<F>, families<family::reader>, families<family::writer>>>;

        // The primitives as adapters of a family_traits specialization (a
        // callable, a vendor's type under other names)
        template<class T>
        concept TraitRead = requires(T& t, span<byte> b) { { family_traits<T>::read(t, b) } -> ByteCount; };

        template<class T>
        concept TraitAsyncRead = requires(T& t, const slice<byte>& b) { { family_traits<T>::async_read(t, b) } -> ByteTask; };

        template<class T>
        concept TraitWrite = requires(T& t, span<const byte> b) { { family_traits<T>::write(t, b) } -> ByteCount; };

        template<class T>
        concept TraitAsyncWrite = requires(T& t, const slice<const byte>& b) { { family_traits<T>::async_write(t, b) } -> ByteTask; };

        template<class T>
        inline constexpr bool Reads = MemberRead<T> || TraitRead<T>;

        template<class T>
        inline constexpr bool AsyncReads = MemberAsyncRead<T> || TraitAsyncRead<T>;

        template<class T>
        inline constexpr bool Writes = MemberWrite<T> || TraitWrite<T>;

        template<class T>
        inline constexpr bool AsyncWrites = MemberAsyncWrite<T> || TraitAsyncWrite<T>;

        // The optional halves and the derived operations a class may have
        // of its own, asked by the tables (reader.h, writer.h, stream.h):
        // named here, never a requires-expression in a function body
        // (Apple clang's AST dump, which tools/header_budget.py's inline
        // rule reads, crashes on an unsatisfied one there)
        template<class T>
        concept HasAsyncClose = requires(T& t) { { t.async_close() } -> std::same_as<async::task<expected<void, error>>>; };

        template<class T>
        concept HasAsyncReadAt = requires(T& t, slice<byte> b, uint64_t offset) { { t.async_read_at(b, offset) } -> ByteTask; };

        template<class T>
        concept HasStreamSize = requires(T& t) { { t.stream_size() } -> std::convertible_to<expected<uint64_t, error>>; };

        template<class T>
        concept HasReadFull = requires(T& t, span<byte> b) { { t.read_full(b) } -> ByteCount; };

        template<class T>
        concept HasAsyncReadFull = requires(T& t, const slice<byte>& b) { { t.async_read_full(b) } -> ByteTask; };

        template<class T>
        concept HasReadAll = requires(T& t) { { t.read_all() } -> std::convertible_to<expected<vector<byte>, error>>; };

        template<class T>
        concept HasAsyncReadAll = requires(T& t) { { t.async_read_all() } -> std::same_as<async::task<expected<vector<byte>, error>>>; };

        template<class T>
        concept HasReadAllText = requires(T& t) { { t.read_all_text() } -> std::convertible_to<expected<string, error>>; };

        template<class T>
        concept HasAsyncReadAllText = requires(T& t) { { t.async_read_all_text() } -> std::same_as<async::task<expected<string, error>>>; };

        // The address of a member of the name: ill-formed for an overload
        // set or a template (then the class's own)
        template<class T>
        concept NamesReadFull = requires { &T::read_full; };

        template<class T>
        concept NamesAsyncReadFull = requires { &T::async_read_full; };

        template<class T>
        concept NamesReadAll = requires { &T::read_all; };

        template<class T>
        concept NamesAsyncReadAll = requires { &T::async_read_all; };

        template<class T>
        concept NamesReadAllText = requires { &T::read_all_text; };

        template<class T>
        concept NamesAsyncReadAllText = requires { &T::async_read_all_text; };

        // Whether the primitive, called the way the class offers it, cannot
        // throw (a lambda of the program's may, and the call through it then
        // may too)
        template<class T>
        SGCL_INLINE_HOT constexpr bool nothrow_read() noexcept {
            if constexpr (MemberRead<T>) {
                return noexcept(expected<size_t, error>(std::declval<T&>().read(std::declval<span<byte>>())));
            } else {
                return noexcept(expected<size_t, error>(family_traits<T>::read(std::declval<T&>(), std::declval<span<byte>>())));
            }
        }

        template<class T>
        SGCL_INLINE_HOT constexpr bool nothrow_write() noexcept {
            if constexpr (MemberWrite<T>) {
                return noexcept(expected<size_t, error>(std::declval<T&>().write(std::declval<span<const byte>>())));
            } else {
                return noexcept(expected<size_t, error>(family_traits<T>::write(std::declval<T&>(), std::declval<span<const byte>>())));
            }
        }

        // The primitives called the way the class offers them: its method,
        // or its adapter
        template<class T>
        SGCL_INLINE_HOT expected<size_t, error> call_read(T& t, span<byte> b) noexcept(nothrow_read<T>()) {
            if constexpr (MemberRead<T>) {
                return t.read(b);
            } else {
                return family_traits<T>::read(t, b);
            }
        }

        template<class T>
        SGCL_INLINE_HOT async::task<expected<size_t, error>> call_async_read(T& t, const slice<byte>& b) noexcept {
            if constexpr (MemberAsyncRead<T>) {
                return t.async_read(b);
            } else {
                return family_traits<T>::async_read(t, b);
            }
        }

        template<class T>
        SGCL_INLINE_HOT expected<size_t, error> call_write(T& t, span<const byte> b) noexcept(nothrow_write<T>()) {
            if constexpr (MemberWrite<T>) {
                return t.write(b);
            } else {
                return family_traits<T>::write(t, b);
            }
        }

        template<class T>
        SGCL_INLINE_HOT async::task<expected<size_t, error>> call_async_write(T& t, const slice<const byte>& b) noexcept {
            if constexpr (MemberAsyncWrite<T>) {
                return t.async_write(b);
            } else {
                return family_traits<T>::async_write(t, b);
            }
        }
    }

    namespace detail {
        // The contracts, each a concept (a compound requirement left
        // unsatisfied in a constexpr variable's initializer crashes Apple
        // clang's AST dump, which tools/header_budget.py's inline rule and
        // tools/inline_audit.py read; a concept's does not)
        template<class T>
        concept CloserContract = requires(T& t) { { t.close() } -> std::convertible_to<expected<void, error>>; };

        template<class T>
        concept SeekerContract = requires(T& t, int64_t offset) {
            { t.seek(offset, seek_from::begin) } -> std::convertible_to<expected<uint64_t, error>>;
            { t.stream_size() } -> std::convertible_to<expected<uint64_t, error>>;
        };

        template<class T>
        concept ReaderAtContract = requires(T& t, span<byte> b, uint64_t offset) {
            { t.read_at(b, offset) } -> ByteCount;
            { t.stream_size() } -> std::convertible_to<expected<uint64_t, error>>;
        };

        template<class T>
        concept WriterAtContract = requires(T& t, span<const byte> b, uint64_t offset) { { t.write_at(b, offset) } -> ByteCount; };

        template<class T>
        concept FileStatusContract = requires(const T& t) {
            { t.type == std::remove_cvref_t<decltype(t.type)>::regular } -> std::convertible_to<bool>;
            { t.type == std::remove_cvref_t<decltype(t.type)>::directory } -> std::convertible_to<bool>;
            { t.type == std::remove_cvref_t<decltype(t.type)>::symlink } -> std::convertible_to<bool>;
        };

        template<class T>
        concept FileSystemContract = requires(const T& t, string_view name) {
            { t.stat(name) } -> std::same_as<expected<file_info, error>>;
            { t.read_dir(name) } -> std::same_as<expected<vector<directory_entry>, error>>;
            { t.read_file(name) } -> std::same_as<expected<vector<byte>, error>>;
        };

        // The primitives callable on a const object, the class's method or
        // its adapter (a lambda's const call): a handle's are (they move the
        // state, not the handle); a plain stream's mostly not (its read
        // changes the object). A provider's const forms exist only where
        // they hold (mixin/reader.h, mixin/writer.h, mixin/seeker.h), and
        // their table is made for the const class, so a call chooses the
        // const overload (DESIGN 763, 774)
        template<class T>
        concept ConstReadPrimitives = (!MemberRead<T> || requires(const T& t, span<byte> b) { { t.read(b) } -> ByteCount; })
            && (!MemberAsyncRead<T> || requires(const T& t, const slice<byte>& b) { { t.async_read(b) } -> ByteTask; })
            && (!TraitRead<T> || TraitRead<const T>) && (!TraitAsyncRead<T> || TraitAsyncRead<const T>);

        template<class T>
        concept ConstWritePrimitives = (!MemberWrite<T> || requires(const T& t, span<const byte> b) { { t.write(b) } -> ByteCount; })
            && (!MemberAsyncWrite<T> || requires(const T& t, const slice<const byte>& b) { { t.async_write(b) } -> ByteTask; })
            && (!TraitWrite<T> || TraitWrite<const T>) && (!TraitAsyncWrite<T> || TraitAsyncWrite<const T>);

        template<class T>
        concept ConstSeek = requires(const T& t) { { t.seek(int64_t(0), seek_from::begin) } -> std::convertible_to<expected<uint64_t, error>>; };

        template<class T>
        concept ConstClose = (!CloserContract<T> || CloserContract<const T>) && (!HasAsyncClose<T> || HasAsyncClose<const T>);

        // The object of a tracked_ptr, a root_ptr or a unique_ptr a value
        // binds: a mutable one, or a const one whose every primitive —
        // read, async_read, write, async_write, close, async_close, read_at,
        // async_read_at, seek, stream_size, those the class has — has a
        // const form, so that none is dropped in silence (a mutable close, a
        // mutable async_read left for the pool) and the error names the one
        // that lacks it. The value's table is made for the const type
        // (reader.h, writer.h, stream.h), so every call it makes through the
        // object — a primitive, the class's own derived operation, fd — is
        // chosen on the const object: the const overload where the class
        // has two, a mutable own read_all or read_from left for the generic
        // body over the const primitive. A const object is never written
        // through (DESIGN 774). io::fs's table calls through a const object
        // alone (the contract's methods are const): any object binds
        template<class T>
        concept ReaderPointee = !std::is_const_v<T> || (ConstReadPrimitives<std::remove_cv_t<T>> && ConstClose<std::remove_cv_t<T>>);

        template<class T>
        concept WriterPointee = !std::is_const_v<T> || (ConstWritePrimitives<std::remove_cv_t<T>> && ConstClose<std::remove_cv_t<T>>);

        template<class T>
        concept RandomPointee = !std::is_const_v<T> || (ReaderAtContract<const T> && ConstSeek<std::remove_cv_t<T>>
                                                        && (!HasAsyncReadAt<std::remove_cv_t<T>> || HasAsyncReadAt<const T>));
    }

    // The tags, each with its contract over the full class: what the
    // family's value calls through its table, and what a function over
    // `const req::declares<io::family::x> auto&` may call by name
    namespace family {
        // A stream read where it stands: read(span<byte>) -> expected<size_t,
        // error>, the bytes read, 0 at the end of the stream (a plain size_t
        // is a stream that does not fail); or async_read(slice<byte>) ->
        // task<expected<size_t, error>> for a stream that waits without
        // holding a thread; at least one of them (the value makes the other:
        // reader.h). A callable of either shape through family_traits
        struct reader {
            template<class T>
            static constexpr bool contract = detail::Reads<T> || detail::AsyncReads<T>;
        };

        // write(span<const byte>) -> expected<size_t, error>: all of it, or
        // the error that says how far it got (Go's Write); or async_write; at
        // least one. A callable that returns nothing writes all of it
        struct writer {
            template<class T>
            static constexpr bool contract = detail::Writes<T> || detail::AsyncWrites<T>;
        };

        // close() -> expected<void, error>: what the stream holds released
        // now, and the error a release left to the collector could not report
        // (Go's io.Closer); async_close() optional, the value runs close on
        // the blocking pool where the class has only close
        struct closer {
            template<class T>
            static constexpr bool contract = detail::CloserContract<T>;
        };

        // seek(offset, from) -> expected<uint64_t, error>, the position after
        // it, and stream_size() -> expected<uint64_t, error>, the size with
        // the position kept (DESIGN 722: mixin::seeker derives it from seek;
        // a class gives its own, io::file by fstat)
        struct seeker {
            template<class T>
            static constexpr bool contract = detail::SeekerContract<T>;
        };

        // A file read at a position the call gives, its own position
        // untouched (pread, Go's io.ReaderAt): read_at(buffer, offset) ->
        // expected<size_t, error>, at most the buffer from the offset, 0 at
        // the end; and stream_size() (DESIGN 732 point 2: io::file by fstat,
        // io::fs_file by the tree's stat, net::sftp::file by the server's);
        // async_read_at optional (the value runs read_at on the pool)
        struct reader_at {
            template<class T>
            static constexpr bool contract = detail::ReaderAtContract<T>;
        };

        // write_at(data, offset) -> expected<size_t, error>: all of it at the
        // offset, or the error (pwrite, Go's io.WriterAt); async_write_at optional
        struct writer_at {
            template<class T>
            static constexpr bool contract = detail::WriterAtContract<T>;
        };

        // What a stat says about a file, as fields of a struct: the field
        // `type`, an enumeration with regular, directory and symlink
        // (io::file_type, net::sftp's), which mixin::file_status reads
        // (io::file_info, net::sftp::file_info). A static family: its members
        // are aggregates read per record, taken as the full class
        struct file_status {
            template<class T>
            static constexpr bool contract = detail::FileStatusContract<T>;
        };

        // What io::fs holds (virtual_fs.h): stat, read_dir and read_file of
        // a valid name given as a string_view, const (DESIGN 976); open, write_file, mkdir, mkdir_all, remove,
        // rename, resolve, lstat, read_link, symlink, link, open_file,
        // set_info and space when the class has them (the table answers for
        // the rest: a reader over read_file, EROFS, ENOTSUP)
        struct file_system {
            template<class T>
            static constexpr bool contract = detail::FileSystemContract<T>;
        };
    }
}

namespace sgcl::inline v1 {
    // A callable of a stream's shape is a member of io's families through
    // this one specialization (MIXINS.md §4, "Foreign types"): a reader
    // when it takes a span<byte> and answers a byte count, or a slice<byte>
    // and answers a byte task; a writer when it takes a span<const byte> and
    // answers a count or nothing (then it wrote all of it), or a
    // slice<const byte> and answers a task; both where both apply. The
    // value's table calls the adapters. A program's own type with the
    // methods declares the family in its class instead; a program's type it
    // cannot change gets its own specialization, with its own adapters
    template<io::detail::StreamCallable F>
    struct family_traits<F> {
        using families = io::detail::CallableFamilies<F>;

        SGCL_INLINE_HOT static expected<size_t, io::error> read(F& f, span<byte> b) noexcept(noexcept(expected<size_t, io::error>(f(b)))) requires io::detail::ReadsByCall<F> {
            return f(b);
        }

        SGCL_INLINE_HOT static async::task<expected<size_t, io::error>> async_read(F& f, const slice<byte>& b) noexcept requires io::detail::AsyncReadsByCall<F> {
            return f(b);
        }

        SGCL_INLINE_HOT static expected<size_t, io::error> write(F& f, span<const byte> b) noexcept(noexcept(f(b))) requires io::detail::WritesByCall<F> || io::detail::VoidWritesByCall<F> {
            if constexpr (io::detail::VoidWritesByCall<F>) {
                f(b);
                return b.size();
            } else {
                return f(b);
            }
        }

        SGCL_INLINE_HOT static async::task<expected<size_t, io::error>> async_write(F& f, const slice<const byte>& b) noexcept requires io::detail::AsyncWritesByCall<F> {
            return f(b);
        }
    };
}
