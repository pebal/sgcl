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
#include <sgcl/io/reader.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/detail/bytes.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>

#include <cassert>
#include <concepts>
#include <cstddef>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

namespace sgcl::inline v1::io {
    namespace mixin {
        template<class D>
        class writer;
    }

    namespace detail {
        template<>
        inline constexpr bool IsValue<io::writer> = true;

        struct WriterTable {
            expected<size_t, error> (*write)(const writer& self, void* object, span<const byte> data);   // the caller's memory, kept by nothing past the call (DESIGN 833)
            async::task<expected<size_t, error>> (*async_write)(const writer& self, void* object, slice<const byte> data);
            expected<void, error> (*close)(const writer& self, void* object);
            async::task<expected<void, error>> (*async_close)(const writer& self, void* object);
            expected<size_t, error> (*read_from)(const writer& self, void* object, const reader& r);   // the class's own way to take a reader's bytes (Go's ReaderFrom), else null
            async::task<expected<size_t, error>> (*async_read_from)(writer self, void* object, reader r);
            int (*fd)(void* object);
            int (*dup_fd)(void* object);
            bool has_write;
            bool has_async_write;
            bool has_close;
        };

        template<class T>
        const WriterTable& writer_table() noexcept;

        SGCL_API async::task<expected<size_t, error>> write_on_pool(writer self, slice<const byte> data) noexcept;

        // write of a class that has only async_write, whose slice must hold
        // its owner while the task may run: the bytes copied into a managed
        // block of their size (io::detail::AsyncStage::room), the task
        // waited for on this thread
        SGCL_API expected<size_t, error> write_through_async(const writer& self, span<const byte> data);

        SGCL_API async::task<expected<void, error>> close_on_pool(writer self) noexcept;

        // The bytes of a text, from where they lie, for a write that
        // reads them and keeps nothing (DESIGN 833)
        SGCL_INLINE_HOT span<const byte> text_bytes(const string& t) noexcept {
            return span<const byte>(reinterpret_cast<const byte*>(t.data()), t.size());
        }

        SGCL_INLINE_HOT span<const byte> text_bytes(const string_slice& t) noexcept {
            return span<const byte>(reinterpret_cast<const byte*>(t.data()), t.size());
        }

        SGCL_INLINE_HOT span<const byte> text_bytes(const slice<char>& t) noexcept {
            return span<const byte>(reinterpret_cast<const byte*>(t.data()), t.size());
        }

        SGCL_INLINE_HOT span<const byte> text_bytes(std::string_view t) noexcept {
            return bytes_of(t);
        }

        // A std::string: its characters where they lie (an exact match;
        // through a view or a string it would tie)
        SGCL_INLINE_HOT span<const byte> text_bytes(const std::string& t) noexcept {
            return span<const byte>(reinterpret_cast<const byte*>(t.data()), t.size());
        }

        // A literal or a character array: up to its first NUL, never past
        // its end (an array filled to the brim has none)
        template<size_t N>
        SGCL_INLINE_HOT span<const byte> text_bytes(const char (&t)[N]) noexcept {
            const char* nul = std::char_traits<char>::find(t, N, '\0');
            return bytes_of(std::string_view(t, nul ? size_t(nul - t) : N));
        }

        // A C string, to its NUL; a null pointer does not compile
        template<class P>
        requires std::same_as<P, const char*> || std::same_as<P, char*>
        SGCL_INLINE_HOT span<const byte> text_bytes(P t) noexcept {
            return bytes_of(std::string_view(t));
        }

        template<class T>
        concept Text = requires(const T& t) { text_bytes(t); };

        // Data to write, read from where it lies: a text's bytes, or bytes
        // (a slice, a vector, an array, a span, a secret's bytes)
        template<class D>
        requires Text<D> || std::convertible_to<const D&, span<const byte>>
        SGCL_INLINE_HOT span<const byte> data_bytes(const D& data) noexcept(Text<D> || std::is_nothrow_convertible_v<const D&, span<const byte>>) {
            if constexpr (Text<D>) {
                return text_bytes(data);
            } else {
                return span<const byte>(data);
            }
        }

        // The same kept for a task's life: the bytes as they are when they
        // have an owner (a string's, a text slice's, a vector's, a
        // buffer's: a slice always has one, DESIGN 825), else copied into
        // a vector the task holds (a literal, a std::string_view, a
        // character array: RULES §4 "Text in", pitfall 22). Bytes that convert only to a
        // span (a secret's) are not taken: a copy nobody zeroes would keep
        // them (RULES 3.17)
        template<class D>
        requires Text<D> || std::convertible_to<const D&, slice<const byte>>
        SGCL_INLINE_HOT slice<const byte> owned_bytes(const D& data) {
            if constexpr (std::is_same_v<D, string> || std::is_same_v<D, string_slice>) {
                return bytes_of(data);
            } else if constexpr (std::is_same_v<D, slice<char>>) {
                return bytes_of(string_slice(data));
            } else if constexpr (!Text<D>) {
                return slice<const byte>(data);
            } else {
                const span<const byte> b = text_bytes(data);
                return b.empty() ? slice<const byte>() : copied_bytes(b);
            }
        }
    }

    // Any writer, as a value, as reader is; with the stream's close and
    // async_close when it has them (close of a stream that has none closes
    // nothing and succeeds, and so does its async_close, touching no pool;
    // async_close of a stream that has only close runs it on the blocking
    // pool). The forms of write are the forms of io::write (functions.h):
    // bytes (a slice, a vector, an array), text (a string, a text slice, a
    // literal or a character array to its first NUL, a C string, a
    // std::string_view), one byte; the async forms keep what they write for
    // the task's life (a text of the library by its owner, any other text
    // copied on entry). An empty writer: operator bool is false and ==
    // compares; every other operation, close and the observers included,
    // throws std::logic_error at the call, an async form before a task is
    // made (DESIGN 781).
    class writer {
    public:
        using families = sgcl::families<family::writer, family::closer>;

        writer() noexcept = default;
        writer(const writer&) noexcept = default;
        writer(writer&&) noexcept = default;
        writer& operator=(const writer&) noexcept = default;
        writer& operator=(writer&&) noexcept = default;

        template<class H>
        requires detail::Handle<H> && detail::Lists<H> && req::declares<H, family::writer>
        SGCL_INLINE_HOT writer(const H& h) noexcept
        : writer(detail::bind_handle(h), &detail::writer_table<detail::TableType<H>>()) {
        }

        template<class T>
        requires detail::Lists<T> && req::declares<T, family::writer> && detail::WriterPointee<T>
        SGCL_INLINE_HOT writer(const tracked_ptr<T>& p) noexcept
        : writer(detail::bind(p), &detail::writer_table<T>()) {
        }

        template<class T>
        requires detail::Lists<T> && req::declares<T, family::writer> && detail::WriterPointee<T>
        SGCL_INLINE_HOT writer(const root_ptr<T>& p) noexcept
        : writer(detail::bind(p), &detail::writer_table<T>()) {
        }

        template<class T>
        requires detail::Lists<T> && req::declares<T, family::writer> && detail::WriterPointee<T>
        SGCL_INLINE_HOT writer(sgcl::unique_ptr<T>&& u) noexcept
        : writer(detail::bind(std::move(u)), &detail::writer_table<T>()) {
        }

        template<class W>
        requires detail::Temporary<W> && detail::Lists<W> && req::declares<W, family::writer>
        SGCL_INLINE_HOT writer(W&& w) noexcept(detail::nothrow_bind<W>())
        : writer(detail::bind_temporary(std::forward<W>(w)), &detail::writer_table<detail::Plain<W>>()) {
        }

        template<class S>
        requires detail::Static<S> && detail::Lists<S> && req::declares<S, family::writer>
        SGCL_INLINE_HOT writer(S& s) noexcept
        : writer(detail::bind_static(s), &detail::writer_table<S>()) {
        }

        // An lvalue of a plain object does not bind: make it with
        // make_tracked and pass the tracked_ptr, or give it as a temporary
        template<class W>
        requires detail::PlainLvalue<W&> && detail::Lists<W> && req::declares<W, family::writer>
        writer(W&) = delete;

        // A stream is a writer: the owner shared (stream.h)
        writer(const stream& s) noexcept;

        SGCL_INLINE_HOT ~writer() {
            *const_cast<void* volatile*>(&_object) = nullptr;
        }

        SGCL_INLINE_HOT expected<size_t, error> write(span<const byte> data) const {
            return _ops().write(*this, _object, data);
        }

        SGCL_INLINE_HOT async::task<expected<size_t, error>> async_write(const slice<const byte>& data) const {
            return _ops().async_write(*this, _object, data);
        }

        // Text, from where it lies, no string made
        template<detail::Text D>
        SGCL_INLINE_HOT expected<size_t, error> write(const D& text) const {
            return write(detail::text_bytes(text));
        }

        template<std::same_as<byte> B>
        SGCL_INLINE_HOT expected<size_t, error> write(B b) const {
            return write(span<const byte>(&b, 1));
        }

        // The text kept for the task's life: a string's or a text slice's
        // by its owner, any other copied on entry (an empty writer's
        // logic_error before the copy)
        template<detail::Text D>
        SGCL_INLINE_HOT async::task<expected<size_t, error>> async_write(const D& text) const {
            const detail::WriterTable& ops = _ops();
            return ops.async_write(*this, _object, detail::owned_bytes(text));
        }

        template<std::same_as<byte> B>
        SGCL_API async::task<expected<size_t, error>> async_write(B b) const;

        SGCL_INLINE_HOT expected<void, error> close() const {
            return _ops().close(*this, _object);
        }

        SGCL_INLINE_HOT async::task<expected<void, error>> async_close() const {
            return _ops().async_close(*this, _object);
        }

        // Everything from r to its end, written here: the bytes copied (io::copy)
        SGCL_API expected<size_t, error> copy_from(const reader& r) const;

        SGCL_API async::task<expected<size_t, error>> async_copy_from(reader r) const;

        SGCL_INLINE_HOT bool has_write() const {
            return _ops().has_write;
        }

        SGCL_INLINE_HOT bool has_async_write() const {
            return _ops().has_async_write;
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
        SGCL_INLINE_HOT friend bool operator==(const writer& a, const writer& b) noexcept {
            return a._object == b._object;
        }

    private:
        friend struct detail::StreamDescriptor;
        friend struct detail::ValueAccess;
        friend class stream;

        template<class D>
        friend class mixin::writer;

        SGCL_INLINE_HOT writer(detail::Bound b, const detail::WriterTable* table) noexcept
        : _owner(std::move(b.owner)), _object(b.object), _table(b.object ? table : nullptr) {
        }

        SGCL_INLINE_HOT writer(detail::Borrowed, void* object, const detail::WriterTable* table) noexcept
        : _object(object), _table(table) {
        }

        SGCL_INLINE_HOT writer(const tracked_ptr<const void>& owner, void* object, const detail::WriterTable* table) noexcept
        : _owner(owner), _object(object), _table(table) {
        }

        // The table, or the logic_error of an empty writer at the call
        SGCL_INLINE_HOT const detail::WriterTable& _ops() const {
            if (!_table) [[unlikely]] {
                detail::used_empty_value("io::writer");
            }
            return *_table;
        }

        // A coroutine over a copy of the value, never over `this`: the
        // provider calls the byte form on a temporary value, which is gone
        // when the task runs
        SGCL_API static async::task<expected<size_t, error>> _async_write_byte(writer self, byte b) noexcept;

        tracked_ptr<const void> _owner;
        void* _object = nullptr;
        const detail::WriterTable* _table = nullptr;
    };

    template<std::same_as<byte> B>
    async::task<expected<size_t, error>> writer::async_write(B b) const {
        (void)_ops();   // an empty writer's logic_error before the task
        return _async_write_byte(*this, b);
    }

    namespace detail {
        // A class with a way of its own to take a reader's bytes (Go's
        // ReaderFrom)
        template<class T>
        concept OwnReadFrom = requires(T& t, const reader& r) { { t.read_from(r) } -> ByteCount; };

        template<class T>
        concept OwnAsyncReadFrom = requires(T& t, reader& r) { { t.async_read_from(r) } -> ByteTask; };

        template<class T>
        constexpr bool own_read_from() noexcept {
            return OwnReadFrom<T>;
        }

        template<class T>
        constexpr bool own_async_read_from() noexcept {
            return OwnAsyncReadFrom<T>;
        }

        template<class T>
        constexpr auto read_from_entry() noexcept {
            if constexpr (own_read_from<T>()) {
                return +[](const writer&, void* object, const reader& r) -> expected<size_t, error> {
                    return static_cast<T*>(object)->read_from(r);
                };
            } else {
                return static_cast<expected<size_t, error> (*)(const writer&, void*, const reader&)>(nullptr);
            }
        }

        template<class T>
        const WriterTable& make_writer_table() noexcept;

        template<class T>
        const WriterTable& writer_table() noexcept {
            return make_writer_table<T>();
        }
    }
}

#include <sgcl/io/detail/tables.h>
