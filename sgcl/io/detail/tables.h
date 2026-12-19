//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The tables of a reader's and a writer's type (reader.h, writer.h): made
// where the type is complete, a constant per type in the function's static
// (one per image: nothing compares a table's address; the values compare
// by their object). A handle whose state the library hides declares the
// specialization of reader_table/writer_table for its state beside it, and
// the library defines it with these.
#pragma once

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/io/error.h>
#include <sgcl/io/family.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/writer.h>
#include <sgcl/async/coroutine.h>

#include <cstddef>
#include <utility>

namespace sgcl::inline v1::io::detail {
    struct ValueAccess {
        SGCL_INLINE_HOT static const ReaderTable* table(const reader& r) noexcept {
            return r._table;
        }

        SGCL_INLINE_HOT static const WriterTable* table(const writer& w) noexcept {
            return w._table;
        }

        SGCL_INLINE_HOT static void* object(const reader& r) noexcept {
            return r._object;
        }

        SGCL_INLINE_HOT static void* object(const writer& w) noexcept {
            return w._object;
        }

        SGCL_INLINE_HOT static const tracked_ptr<const void>& owner(const reader& r) noexcept {
            return r._owner;
        }

        SGCL_INLINE_HOT static const tracked_ptr<const void>& owner(const writer& w) noexcept {
            return w._owner;
        }
    };

    // Whether a derived read of `request` more bytes of r, now, runs its
    // async form once rather than a loop over read (reader.h: SourceBounce):
    // r's own read half missing, so that a read of it is the bounce of a
    // block sized by the request (read_through_async), or a wrapper's
    // answer for its source. Called once per derived operation or per
    // refill, never per byte; r is not empty
    SGCL_INLINE_HOT bool reads_through_async(const reader& r, size_t request) noexcept {
        const ReaderTable* table = ValueAccess::table(r);
        return !table->has_read || (table->source_reads_through_async && table->source_reads_through_async(ValueAccess::object(r), request));
    }

    // The class's own async way to hand its bytes to a writer, or to take
    // a reader's: a coroutine of its own keeps the other value in its frame
    // (the class's coroutine may hold it by reference)
    template<class T>
    constexpr auto async_write_to_entry() noexcept {
        if constexpr (own_async_write_to<T>()) {
            return +[](reader self, void* object, writer w) -> async::task<expected<size_t, error>> {
                (void)self;
                co_return co_await static_cast<T*>(object)->async_write_to(w);
            };
        } else {
            return static_cast<async::task<expected<size_t, error>> (*)(reader, void*, writer)>(nullptr);
        }
    }

    template<class T>
    constexpr auto async_read_from_entry() noexcept {
        if constexpr (own_async_read_from<T>()) {
            return +[](writer self, void* object, reader r) -> async::task<expected<size_t, error>> {
                (void)self;
                co_return co_await static_cast<T*>(object)->async_read_from(r);
            };
        } else {
            return static_cast<async::task<expected<size_t, error>> (*)(writer, void*, reader)>(nullptr);
        }
    }

    template<class T>
    const ReaderTable& make_reader_table() noexcept {
        // a hidden state is complete in the library alone: here it would
        // have no methods, and each half would call the other forever
        // (read through async_read on this thread, async_read through
        // read on the blocking pool)
        static_assert(sizeof(T) > 0, "a hidden state's stream table is the library's: declare its specialization beside the handle");
        static_assert(Reads<T> || AsyncReads<T>, "the object a reader binds reads (a handle's state too)");
        static constexpr ReaderTable table = {
            [](const reader& self, void* object, span<byte> buffer) -> expected<size_t, error> {
                if constexpr (Reads<T>) {
                    (void)self;
                    return call_read(*static_cast<T*>(object), buffer);
                } else {
                    (void)object;
                    return read_through_async(self, buffer);   // the class's slice holds its owner: a block of its own, copied out
                }
            },
            [](const reader& self, void* object, slice<byte> buffer) -> async::task<expected<size_t, error>> {
                if constexpr (AsyncReads<T>) {
                    (void)self;
                    return call_async_read(*static_cast<T*>(object), buffer);
                } else {
                    (void)object;
                    return read_on_pool(self, std::move(buffer));
                }
            },
            [](const reader& self, void* object) -> expected<void, error> {
                (void)self;
                if constexpr (family::closer::contract<T>) {
                    return static_cast<T*>(object)->close();
                } else if constexpr (HasAsyncClose<T>) {
                    return async::spawn(static_cast<T*>(object)->async_close()).wait();
                } else {
                    (void)object;
                    return expected<void, error>();
                }
            },
            [](const reader& self, void* object) -> async::task<expected<void, error>> {
                if constexpr (HasAsyncClose<T>) {
                    (void)self;
                    return static_cast<T*>(object)->async_close();
                } else if constexpr (family::closer::contract<T>) {
                    (void)object;
                    return close_on_pool(self);
                } else {
                    (void)self;
                    (void)object;
                    return closed_now();
                }
            },
            read_full_entry<T>(),
            async_read_full_entry<T>(),
            read_all_entry<T>(),
            async_read_all_entry<T>(),
            read_all_text_entry<T>(),
            async_read_all_text_entry<T>(),
            write_to_entry<T>(),
            async_write_to_entry<T>(),
            &fd_of<T>,
            &StreamDescriptor::of<T>,
            source_reads_through_async_entry<T>(),
            Reads<T>,
            AsyncReads<T>,
            family::closer::contract<T> || HasAsyncClose<T>
        };
        return table;
    }

    template<class T>
    const WriterTable& make_writer_table() noexcept {
        static_assert(sizeof(T) > 0, "a hidden state's stream table is the library's: declare its specialization beside the handle");
        static_assert(Writes<T> || AsyncWrites<T>, "the object a writer binds writes (a handle's state too)");
        static constexpr WriterTable table = {
            [](const writer& self, void* object, span<const byte> data) -> expected<size_t, error> {
                if constexpr (Writes<T>) {
                    (void)self;
                    return call_write(*static_cast<T*>(object), data);
                } else {
                    (void)object;
                    return write_through_async(self, data);   // the class's slice holds its owner: the bytes copied into a block of their own
                }
            },
            [](const writer& self, void* object, slice<const byte> data) -> async::task<expected<size_t, error>> {
                if constexpr (AsyncWrites<T>) {
                    (void)self;
                    return call_async_write(*static_cast<T*>(object), data);
                } else {
                    (void)object;
                    return write_on_pool(self, std::move(data));
                }
            },
            [](const writer& self, void* object) -> expected<void, error> {
                (void)self;
                if constexpr (family::closer::contract<T>) {
                    return static_cast<T*>(object)->close();
                } else if constexpr (HasAsyncClose<T>) {
                    return async::spawn(static_cast<T*>(object)->async_close()).wait();
                } else {
                    (void)object;
                    return expected<void, error>();
                }
            },
            [](const writer& self, void* object) -> async::task<expected<void, error>> {
                if constexpr (HasAsyncClose<T>) {
                    (void)self;
                    return static_cast<T*>(object)->async_close();
                } else if constexpr (family::closer::contract<T>) {
                    (void)object;
                    return close_on_pool(self);
                } else {
                    (void)self;
                    (void)object;
                    return closed_now();
                }
            },
            read_from_entry<T>(),
            async_read_from_entry<T>(),
            &fd_of<T>,
            &StreamDescriptor::of<T>,
            Writes<T>,
            AsyncWrites<T>,
            family::closer::contract<T> || HasAsyncClose<T>
        };
        return table;
    }
}
