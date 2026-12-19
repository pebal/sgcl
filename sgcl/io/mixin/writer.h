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
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/error.h>
#include <sgcl/io/family.h>
#include <sgcl/io/functions.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/writer.h>

#include <concepts>
#include <cstddef>
#include <memory>
#include <utility>

namespace sgcl::inline v1::io::mixin {
    // The provider of a writer's derived operations by name on the class
    // (MIXINS.md §6, DESIGN 763): write of any data, the type telling what
    // it is — a string, a text slice (a line of a buffered_reader, a piece
    // of a string), a literal or a character array (to its first NUL), a C
    // string, a std::string_view, one byte — and copy_from, each over a
    // value of this object as mixin::reader makes it (a handle: its state;
    // a plain class: bound for the call; the async forms of a plain class
    // hold the object by reference, the caller keeps it alive). A class
    // that defines write hides the provider's overloads of the name, as C++
    // hides a base's name, and brings them back by using:
    //     using mixin::writer<file>::write;
    //     using mixin::writer<file>::async_write;
    // Each form takes the constness of the class's primitive: const on a
    // handle and on a class whose write is const, otherwise only on a
    // mutable object (mixin::reader says why). The async forms keep the
    // text for the task's life: a text of the library by its owner, any
    // other copied on entry. On an empty handle of io every form throws
    // std::logic_error at the call, as mixin::reader's do (DESIGN 780).
    template<class D>
    class writer {
    public:
        writer() = default;

        // The text forms convert and call the class's own primitive by
        // name (no value: a write of a literal to a buffer is 4 ns, and a
        // value made per call doubled it); the async and the copying forms
        // go through the value. The mutable twin of each form stands
        // unconstrained: on a mutable object it is the better match, so a
        // class whose own write is not const (a plain stream, the standard
        // streams) never finds the provider's const form in a tie with
        // its own
        template<detail::Text T>
        SGCL_INLINE_HOT expected<size_t, error> write(const T& text) const
        requires (detail::IsStreamHandle<D> || detail::ConstWritePrimitives<D>) {
            return _self().write(detail::text_bytes(text));
        }

        template<detail::Text T>
        SGCL_INLINE_HOT expected<size_t, error> write(const T& text) {
            return _self().write(detail::text_bytes(text));
        }

        template<std::same_as<byte> B>
        SGCL_INLINE_HOT expected<size_t, error> write(B b) const
        requires (detail::IsStreamHandle<D> || detail::ConstWritePrimitives<D>) {
            return _self().write(span<const byte>(&b, 1));
        }

        template<std::same_as<byte> B>
        SGCL_INLINE_HOT expected<size_t, error> write(B b) {
            return _self().write(span<const byte>(&b, 1));
        }

        template<detail::Text T>
        SGCL_INLINE_HOT async::task<expected<size_t, error>> async_write(const T& text) const
        requires (detail::IsStreamHandle<D> || detail::ConstWritePrimitives<D>) {
            return _value().async_write(detail::owned_bytes(text));
        }

        template<detail::Text T>
        SGCL_INLINE_HOT async::task<expected<size_t, error>> async_write(const T& text) {
            return _value().async_write(detail::owned_bytes(text));
        }

        template<std::same_as<byte> B>
        SGCL_INLINE_HOT async::task<expected<size_t, error>> async_write(B b) const noexcept(detail::NothrowEmpty<D>)
        requires (detail::IsStreamHandle<D> || detail::ConstWritePrimitives<D>) {
            return _value().async_write(b);
        }

        template<std::same_as<byte> B>
        SGCL_INLINE_HOT async::task<expected<size_t, error>> async_write(B b) noexcept(detail::NothrowEmpty<D>) {
            return _value().async_write(b);
        }

        // Everything from r to its end, written here: the bytes copied
        SGCL_INLINE_HOT expected<size_t, error> copy_from(const io::reader& r) const
        requires (detail::IsStreamHandle<D> || detail::ConstWritePrimitives<D>) {
            return io::copy(_value(), r);
        }

        SGCL_INLINE_HOT expected<size_t, error> copy_from(const io::reader& r) {
            return io::copy(_value(), r);
        }

        SGCL_INLINE_HOT async::task<expected<size_t, error>> async_copy_from(io::reader r) const noexcept(detail::NothrowEmpty<D>)
        requires (detail::IsStreamHandle<D> || detail::ConstWritePrimitives<D>) {
            return io::async_copy(_value(), std::move(r));
        }

        SGCL_INLINE_HOT async::task<expected<size_t, error>> async_copy_from(io::reader r) noexcept(detail::NothrowEmpty<D>) {
            return io::async_copy(_value(), std::move(r));
        }

    protected:
        writer(const writer&) = default;
        writer& operator=(const writer&) = default;

    private:
        SGCL_INLINE_HOT const D& _self() const noexcept {
            return static_cast<const D&>(*this);
        }

        SGCL_INLINE_HOT D& _self() noexcept {
            return static_cast<D&>(*this);
        }

        // As mixin::reader's: the const form only where the primitives
        // are const, with the table of the const class (every call chosen
        // on the const object); the mutable form casts nothing
        SGCL_INLINE_HOT io::writer _value() const noexcept(detail::NothrowEmpty<D>) {
            const D& self = static_cast<const D&>(*this);
            if constexpr (detail::IsStreamHandle<D>) {
                if constexpr (detail::EmptyStream<D>) {
                    if (!self) [[unlikely]] {
                        return io::writer(detail::EmptyHandle<D>::stream());
                    }
                }
                detail::check_empty(self);
                return io::writer(self);
            } else {
                detail::check_empty(self);   // a handle bound as a plain class (net::smtp::message): its name, else nothing
                return io::writer(detail::Borrowed{}, detail::object_of(std::addressof(self)), &detail::writer_table<const D>());
            }
        }

        SGCL_INLINE_HOT io::writer _value() noexcept(detail::NothrowEmpty<D>) {
            D& self = static_cast<D&>(*this);
            if constexpr (detail::IsStreamHandle<D>) {
                if constexpr (detail::EmptyStream<D>) {
                    if (!self) [[unlikely]] {
                        return io::writer(detail::EmptyHandle<D>::stream());
                    }
                }
                detail::check_empty(self);
                return io::writer(self);
            } else {
                detail::check_empty(self);   // a handle bound as a plain class (net::smtp::message): its name, else nothing
                return io::writer(detail::Borrowed{}, static_cast<void*>(std::addressof(self)), &detail::writer_table<D>());
            }
        }
    };
}
