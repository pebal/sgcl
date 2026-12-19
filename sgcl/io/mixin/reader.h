//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/error.h>
#include <sgcl/io/family.h>
#include <sgcl/io/functions.h>
#include <sgcl/io/reader.h>

#include <cstddef>
#include <memory>
#include <utility>

namespace sgcl::inline v1::io::mixin {
    // The provider of a reader's derived operations by name on the class
    // (MIXINS.md §6, DESIGN 763): read_full, read_all, read_all_text,
    // copy_to and their async forms, each a forward to the body compiled
    // once in the library (reader.h: generic_read_full, …) over a value of
    // this object — a handle of the library (io::file, net::connection):
    // its state bound, as io::reader(h) binds it; a plain class
    // (limit_reader, a decoder): bound for the duration of this call,
    // through a private path of the value (never public: a program's
    // stream is made with make_tracked). The async forms of a plain class
    // hold the object by reference in the task's frame, as any member
    // coroutine of a plain object does: the caller keeps it alive until the
    // task is done. Each form takes the constness of the class's
    // primitive: const on a handle and on a class whose read is const, so
    // that a const handle has every form; otherwise only on a mutable
    // object, so that a const object is never written through the
    // provider (the two declarations of a form never both apply). A
    // class's own method of the name hides the provider's by ordinary
    // lookup, and the value's table calls the class's own (reader.h:
    // own_read_all). The class declares its families itself (`using
    // families = sgcl::families<io::family::reader, …>;`): the provider
    // declares nothing. On an empty handle of io every form throws
    // std::logic_error at the call, before a value or a task is made, as
    // the handle's own operations do, and the async forms are noexcept
    // only for a class where that cannot happen; a port of nothing binds a
    // closed stream instead (detail::EmptyHandle, DESIGN 780). Over a
    // class with async_read alone, or one of the library's wrappers over
    // such a source, the derived reads run their async form or hold one
    // block for the whole call (reader.cpp: generic_read_full, …): linear.
    // A limit (DESIGN 831, the fix round): a program's own synchronous
    // wrapper class whose read hands the span on to a source that bounces
    // does not tell the table so (reads_through_async, tables.h), and its
    // derived reads take the bounce on every read — allocation that grows
    // with the square of the stream; it gives async_read alone instead.
    // That stops holding when a class can declare that its read forwards
    // to a bouncing source, a public form the coordinator decides.
    template<class D>
    class reader {
    public:
        reader() = default;

        SGCL_INLINE_HOT expected<size_t, error> read_full(span<byte> buffer) const
        requires (detail::IsStreamHandle<D> || detail::ConstReadPrimitives<D>) {
            return detail::generic_read_full(_value(), nullptr, buffer);
        }

        SGCL_INLINE_HOT expected<size_t, error> read_full(span<byte> buffer) {
            return detail::generic_read_full(_value(), nullptr, buffer);
        }

        SGCL_INLINE_HOT async::task<expected<size_t, error>> async_read_full(const slice<byte>& buffer) const noexcept(detail::NothrowEmpty<D>)
        requires (detail::IsStreamHandle<D> || detail::ConstReadPrimitives<D>) {
            return detail::generic_async_read_full(_value(), nullptr, buffer);
        }

        SGCL_INLINE_HOT async::task<expected<size_t, error>> async_read_full(const slice<byte>& buffer) noexcept(detail::NothrowEmpty<D>) {
            return detail::generic_async_read_full(_value(), nullptr, buffer);
        }

        SGCL_INLINE_HOT expected<vector<byte>, error> read_all() const
        requires (detail::IsStreamHandle<D> || detail::ConstReadPrimitives<D>) {
            return detail::generic_read_all(_value(), nullptr);
        }

        SGCL_INLINE_HOT expected<vector<byte>, error> read_all() {
            return detail::generic_read_all(_value(), nullptr);
        }

        SGCL_INLINE_HOT async::task<expected<vector<byte>, error>> async_read_all() const noexcept(detail::NothrowEmpty<D>)
        requires (detail::IsStreamHandle<D> || detail::ConstReadPrimitives<D>) {
            return detail::generic_async_read_all(_value(), nullptr);
        }

        SGCL_INLINE_HOT async::task<expected<vector<byte>, error>> async_read_all() noexcept(detail::NothrowEmpty<D>) {
            return detail::generic_async_read_all(_value(), nullptr);
        }

        SGCL_INLINE_HOT expected<string, error> read_all_text() const
        requires (detail::IsStreamHandle<D> || detail::ConstReadPrimitives<D>) {
            return detail::generic_read_all_text(_value(), nullptr);
        }

        SGCL_INLINE_HOT expected<string, error> read_all_text() {
            return detail::generic_read_all_text(_value(), nullptr);
        }

        SGCL_INLINE_HOT async::task<expected<string, error>> async_read_all_text() const noexcept(detail::NothrowEmpty<D>)
        requires (detail::IsStreamHandle<D> || detail::ConstReadPrimitives<D>) {
            return detail::generic_async_read_all_text(_value(), nullptr);
        }

        SGCL_INLINE_HOT async::task<expected<string, error>> async_read_all_text() noexcept(detail::NothrowEmpty<D>) {
            return detail::generic_async_read_all_text(_value(), nullptr);
        }

        // This stream to its end, written to w: the bytes copied
        SGCL_INLINE_HOT expected<size_t, error> copy_to(const io::writer& w) const
        requires (detail::IsStreamHandle<D> || detail::ConstReadPrimitives<D>) {
            return io::copy(w, _value());
        }

        SGCL_INLINE_HOT expected<size_t, error> copy_to(const io::writer& w) {
            return io::copy(w, _value());
        }

        SGCL_INLINE_HOT async::task<expected<size_t, error>> async_copy_to(io::writer w) const noexcept(detail::NothrowEmpty<D>)
        requires (detail::IsStreamHandle<D> || detail::ConstReadPrimitives<D>) {
            return io::async_copy(std::move(w), _value());
        }

        SGCL_INLINE_HOT async::task<expected<size_t, error>> async_copy_to(io::writer w) noexcept(detail::NothrowEmpty<D>) {
            return io::async_copy(std::move(w), _value());
        }

    protected:
        reader(const reader&) = default;
        reader& operator=(const reader&) = default;

    private:
        // The value of this object: a handle's state, or the plain object
        // bound for the call. The const form binds a const plain object
        // only where its primitives are const (the forwarders' constraint),
        // with the table of the const class, so every call through it is
        // chosen on the const object (the const read where the class has
        // two; the cast in bind.h's object_of removes a const that no call
        // writes through, DESIGN 774); the mutable form casts nothing
        SGCL_INLINE_HOT io::reader _value() const noexcept(detail::NothrowEmpty<D>) {
            const D& self = static_cast<const D&>(*this);
            if constexpr (detail::IsStreamHandle<D>) {
                if constexpr (detail::EmptyStream<D>) {
                    if (!self) [[unlikely]] {
                        return io::reader(detail::EmptyHandle<D>::stream());
                    }
                }
                detail::check_empty(self);
                return io::reader(self);
            } else {
                detail::check_empty(self);   // a handle bound as a plain class (net::smtp::message): its name, else nothing
                return io::reader(detail::Borrowed{}, detail::object_of(std::addressof(self)), &detail::reader_table<const D>());
            }
        }

        SGCL_INLINE_HOT io::reader _value() noexcept(detail::NothrowEmpty<D>) {
            D& self = static_cast<D&>(*this);
            if constexpr (detail::IsStreamHandle<D>) {
                if constexpr (detail::EmptyStream<D>) {
                    if (!self) [[unlikely]] {
                        return io::reader(detail::EmptyHandle<D>::stream());
                    }
                }
                detail::check_empty(self);
                return io::reader(self);
            } else {
                detail::check_empty(self);   // a handle bound as a plain class (net::smtp::message): its name, else nothing
                return io::reader(detail::Borrowed{}, static_cast<void*>(std::addressof(self)), &detail::reader_table<D>());
            }
        }
    };
}
