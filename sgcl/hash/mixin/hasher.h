//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/api.h>   // SGCL_API
#include <sgcl/async/coroutine.h>
#include <sgcl/core/array.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/io/detail/bytes.h>
#include <sgcl/io/error.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/stream.h>   // IWYU pragma: keep (io::stream complete where _co_of_file instantiates task<expected<io::reader, io::error>>, whose reader converts from a stream)

#include <concepts>
#include <cstddef>
#include <cstring>
#include <span>
#include <type_traits>
#include <utility>

namespace sgcl::inline v1::hash {
    namespace detail {
        // The file at path opened for reading, as a stream (io::open,
        // io::async_open): of_file's open, in the library (hasher.cpp) so
        // that the hashers' header does not bring io's file
        SGCL_API expected<io::reader, io::error> open_for_hash(string_view path);
        SGCL_API async::task<expected<io::reader, io::error>> async_open_for_hash(string path) noexcept;

        // The bytes of a text as a span: two words, no barrier and no
        // registration of the thread, which is what a short key can
        // afford. Every caller below holds the text for the whole call (a
        // view's text lives while its caller holds it) and no hasher keeps
        // the bytes past the call it was given them in.
        SGCL_INLINE_HOT span<const byte> text_bytes(const char* data, size_t size) noexcept {
            return span<const byte>(reinterpret_cast<const byte*>(data), size);
        }

        // The bytes of every form update() takes, one overload a form: what
        // the mixin's update() hands to the class's, and what of() hands to
        // a class's one-shot. A span of bytes is passed on as it is (a form
        // that converts to one, as a vector<byte> or a slice does, lives to
        // the end of the call it was made for); every text through its view
        // (a string, a text slice, a std::string, a literal, an array of
        // char or a pointer to a C string, a std::string_view: one
        // conversion each, no owner copied)
        SGCL_INLINE_HOT span<const byte> as_bytes(span<const byte> data) noexcept {
            return data;
        }

        SGCL_INLINE_HOT span<const byte> as_bytes(string_view text) noexcept {
            return text_bytes(text.data(), text.size());
        }

        template<size_t N>
        SGCL_INLINE_HOT span<const byte> as_bytes(const array<byte, N>& digest) noexcept {
            return span<const byte>(digest.data(), N);
        }

    }

    namespace mixin {
        // The mixin of every hasher, over one primitive of the class that
        // carries it: D::update(span<const byte>), which
        // takes in bytes and never fails. What it gives is the rest of the
        // common shape, so that a reader learns it once:
        //
        //   update() for text — a string, a text slice, a std::string, a
        //     literal, an array of char, a pointer to a C string, a
        //     std::string_view — through one form, update(string_view)
        //     (RULES 4 "Text in": the text is only read), each hashed as its
        //     UTF-8 bytes where they lie, no string made and no owner copied.
        //     A literal, an array or a pointer is read as a std::string_view
        //     made from it reads it, to its first NUL (DESIGN 980): an array
        //     must hold one, and a literal with a NUL inside is cut there.
        //     A text built per call (a document node, a
        //     class with as_string() alone) has no view: it is hashed through
        //     its as_string(), spelled at the call (DESIGN 962);
        //   update() for the other forms bytes come in: a digest
        //     (array<byte, N>, so that one hash can go into another) and a
        //     span of bytes that are not const (the span of const bytes is
        //     the class's primitive). A class that declares its own update() hides all these,
        //     so it names them with `using hasher::update;`;
        //   of(), the one-shot form: `crc32::of(data)` is
        //     `crc32 h; h.update(data); return h.value();`, for bytes or
        //     text or a C string, and
        //     `xxh3_64::of(data, seed)` for a class with a seed or a key,
        //     which hashes in one call with no state made;
        //   copy_from(): a stream read to its end
        //     into the hasher, as Go's io.Copy(h, r), the bytes read or the
        //     stream's error;
        //   of_file(): the one-shot form of a whole file, read through
        //     copy_from, what of() of its bytes gives, or the file's error.
        //
        // The class itself gives the rest, the contract of
        // hash::family::hasher (family.h): digest_size, value() (the
        // result in its natural type, and the hasher goes on), digest()
        // (the same as big-endian bytes) and reset(); and it declares the
        // family in a line of its own, `using families =
        // sgcl::families<hash::family::hasher>;` — the provider declares
        // nothing, and a class may derive it without being a member (KMAC,
        // whose tag's length is chosen at run time, has no digest_size).
        // block_size, where a class has one, is its own.
        //
        // The provider in the form of MIXINS.md §6: D is the final class,
        // reached by self(); a public default constructor, a protected copy
        // (a provider is never taken by value); every result named in the
        // signature, computed at the call (D is still incomplete in its
        // base list). The class's own form of a name hides the provider's
        // by ordinary lookup (hmac's of(data, key)).
        //
        // A hasher is a plain value, not an io::writer: a writer holds its
        // object through the collector and calls it through a table, which
        // an update of a few bytes would pay for on every call. copy_from
        // is the bridge to streams instead.
        template<class D>
        class hasher {
            // of()'s result: the class's own one-shot's where it has one for
            // these arguments, else its value()'s; a member, so that a
            // private _of is asked with the friendship the class gives the
            // provider (V is void: the partial specialization needs a
            // parameter before the pack). Always a value: a value() that
            // returns a reference into the hasher of() makes and drops is
            // copied, never handed out; a C array, which no function returns
            // by value, is refused (no of() but the class's own one-shot's, no of_file())
            template<class V, class... Args>
            struct OfResult {
                using type = std::remove_cvref_t<decltype(std::declval<const D&>().value())>;
            };

            template<class V, class... Args>
            requires requires(const Args&... args) { D::_of(std::declval<span<const byte>>(), args...); }
            struct OfResult<V, Args...> {
                using type = std::remove_cvref_t<decltype(D::_of(std::declval<span<const byte>>(), std::declval<const Args&>()...))>;
            };

            // what of_file() returns: of()'s value, or the error of the file
            template<class H>
            using FileResult = expected<std::remove_cvref_t<decltype(std::declval<const H&>().value())>, io::error>;

        public:
            hasher() noexcept = default;

            SGCL_INLINE_HOT void update(string_view text) noexcept {
                self().update(detail::as_bytes(text));
            }

            template<size_t N>
            SGCL_INLINE_HOT void update(const array<byte, N>& digest) noexcept {
                self().update(detail::as_bytes(digest));
            }

            // A span of bytes the caller may write, passed on as read-only
            // bytes. The span of const bytes is the class's own primitive:
            // a form of it here would hide a class whose update() takes
            // another type and call itself for ever
            template<class S>
            requires std::same_as<S, std::span<byte>>
            SGCL_INLINE_HOT void update(S bytes) noexcept {
                self().update(span<const byte>(bytes));
            }

            // The hash of the data in one call: bytes, a span or anything
            // one is made from (a vector<byte>, a slice, a digest, uint8_t[N]); text
            // and the other forms update() takes below. A class
            // with a seed or a key takes it after the data
            // (xxh3_64::of(data, seed), siphash::of(data, key)), and so does
            // only such a class: it says so with a one-shot of its own,
            // _of(bytes, arguments...), which of() calls with no state made.
            // Any other class is made, updated once and asked its value
            // (noexcept unless the class's own one-shot may throw: hash::crc
            // refuses a model out of range)
            template<class... Args>
            SGCL_INLINE_HOT static constexpr bool _nothrow_of() noexcept {
                if constexpr (requires(const Args&... args) { D::_of(std::declval<span<const byte>>(), args...); }) {
                    return noexcept(D::_of(std::declval<span<const byte>>(), std::declval<const Args&>()...));
                } else {
                    return true;
                }
            }

            template<class... Args>
            requires (sizeof...(Args) == 0 ? std::default_initializable<D>
                                           : requires(const Args&... args) { D::_of(std::declval<span<const byte>>(), args...); })
            SGCL_INLINE_HOT static auto of(span<const byte> data, const Args&... args) noexcept(_nothrow_of<Args...>())
                -> typename OfResult<void, Args...>::type {
                if constexpr (requires { D::_of(data, args...); }) {
                    return D::_of(data, args...);
                } else {
                    D h;
                    h.update(data);
                    return h.value();
                }
            }

            // The other forms update() takes, each as update() hands it on:
            // a text as a span of its bytes through its view (a slice's
            // owner, a tracked_ptr's copy, would cost a short key more than
            // its hash); a C string or an array of char is read as the view
            // reads it, to its first NUL (DESIGN 980). By reference, so that
            // an owner (a vector<byte>, a string) is not copied
            template<class Data, class... Args>
            requires (!std::is_same_v<Data, span<const byte>>)
                  && requires(const Data& data) { detail::as_bytes(data); }
                  && requires(span<const byte> bytes, const Args&... args) { hasher::of(bytes, args...); }
            SGCL_INLINE_HOT static auto of(const Data& data, const Args&... args) noexcept(_nothrow_of<Args...>())
                -> typename OfResult<void, Args...>::type {
                return hasher::of(detail::as_bytes(data), args...);
            }

            // Everything from r to its end, hashed here: the bytes read, or
            // the stream's error (what was read before it is hashed). One
            // block of io's copy size per call, io::copy's: on the stack of
            // copy_from, managed for async_copy_from (its reads may run on
            // the pool); the bytes handed to update() straight from it.
            // `copy_from(...)` on this thread, `co_await async_copy_from(...)` in a task
            SGCL_INLINE_HOT expected<size_t, io::error> copy_from(const io::reader& r) {
                return _block_copy_from(r);
            }

            SGCL_INLINE_HOT async::task<expected<size_t, io::error>> async_copy_from(const io::reader& r) noexcept {
                return _co_copy_from(r);
            }

            // The hash of the whole file at path, what of() gives of its
            // bytes: the file opened, read to its end by copy_from (the
            // block on the stack; managed for async_of_file, whose reads
            // may run on the pool) and closed, never held whole in memory;
            // or the error of the open or of a read. For a class made
            // without a seed or a key, as of(data) is.
            // `of_file(...)` on this thread, `co_await async_of_file(...)` in a task
            // (H is D itself: a template only so that the result is named
            // at the call, where D is complete)
            template<class H = D>
            requires std::same_as<H, D> && std::default_initializable<H>
                  && (!std::is_array_v<std::remove_cvref_t<decltype(std::declval<const H&>().value())>>)
            SGCL_INLINE_HOT static auto of_file(string_view path) -> FileResult<H> {
                return _block_of_file<H>(path);
            }

            template<class H = D>
            requires std::same_as<H, D> && std::default_initializable<H>
                  && (!std::is_array_v<std::remove_cvref_t<decltype(std::declval<const H&>().value())>>)
            SGCL_INLINE_HOT static auto async_of_file(const string& path) noexcept -> async::task<FileResult<H>> {
                return _co_of_file<H>(path);
            }

        protected:
            hasher(const hasher&) noexcept = default;
            hasher& operator=(const hasher&) noexcept = default;

        private:
            SGCL_INLINE_HOT D& self() noexcept {
                return static_cast<D&>(*this);
            }

            // the two halves of the operations above: a thread's and a task's
            expected<size_t, io::error> _block_copy_from(const io::reader& r)  {
                io::detail::StackCopyBlock block;
                size_t total = 0;
                for (;;) {
                    auto n = r.read(span<byte>(block.data(), block.size()));
                    if (!n) {
                        return io::detail::fail(n);
                    }
                    if (*n == 0) {
                        return total;
                    }
                    self().update(span<const byte>(block.data(), *n));
                    total += *n;
                }
            }

            async::task<expected<size_t, io::error>> _co_copy_from(io::reader r) noexcept {
                tracked_ptr<io::detail::CopyBlock> block = make_tracked<io::detail::CopyBlock>();   // managed: the read may run on the pool, its slice holds the block
                size_t total = 0;
                for (;;) {
                    auto n = co_await r.async_read(slice<byte>(block, block->data(), block->size()));
                    if (!n) {
                        co_return io::detail::fail(n);
                    }
                    if (*n == 0) {
                        co_return total;
                    }
                    self().update(span<const byte>(block->data(), *n));
                    total += *n;
                }
            }

            template<class H>
            static FileResult<H> _block_of_file(string_view path) {
                using result = FileResult<H>;
                auto f = detail::open_for_hash(path);
                if (!f) {
                    return result(io::detail::fail(f));
                }
                H h;
                auto n = h.copy_from(*f);
                (void)f->close();
                if (!n) {
                    return result(io::detail::fail(n));
                }
                return result(h.value());
            }

            template<class H>
            static async::task<FileResult<H>> _co_of_file(string path) noexcept {   // by value: a task is lazy, the caller's string may be gone before it runs
                auto f = co_await detail::async_open_for_hash(std::move(path));
                if (!f) {
                    co_return io::detail::fail(f);
                }
                H h;
                auto n = co_await h.async_copy_from(*f);
                (void)f->close();
                if (!n) {
                    co_return io::detail::fail(n);
                }
                co_return h.value();
            }
        };
    }
}
