//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/io/error.h>
#include <sgcl/io/family.h>

#include <cstdint>
#include <utility>

namespace sgcl::inline v1::io::mixin {
    // The provider over D::seek(offset, from) -> expected<uint64_t, error>,
    // the position after the seek (MIXINS.md §6): tell(), stream_size()
    // (the end, the position, back; DESIGN 722 — the family's contract, a
    // class gives its own where it has a cheaper way, io::file by fstat)
    // and rewind(). size() is each class's own, in its own form (io::file's
    // expected, io::buffer's count of the bytes held), not the family's.
    // Each form takes the constness of the class's seek: const on a handle
    // and on a class whose seek is const, so that a const handle has every
    // form; otherwise only on a mutable object, so that a const object is
    // never written through the provider (the two declarations of a form
    // never both apply: on a mutable object the non-const form is the
    // better match). The class declares the family itself (`using families =
    // sgcl::families<io::family::seeker, …>;`): the provider declares nothing.
    template<class D>
    class seeker {
    public:
        seeker() = default;

        SGCL_INLINE_HOT expected<uint64_t, error> tell() const noexcept(_nothrow_seek<const D>())
        requires detail::ConstSeek<D> {
            return _self().seek(0, seek_from::current);
        }

        SGCL_INLINE_HOT expected<uint64_t, error> tell() noexcept(_nothrow_seek<D>()) {
            return _self().seek(0, seek_from::current);
        }

        // The size, the position kept
        expected<uint64_t, error> stream_size() const noexcept(_nothrow_seek<const D>())
        requires detail::ConstSeek<D> {
            return _size_of(_self());
        }

        expected<uint64_t, error> stream_size() noexcept(_nothrow_seek<D>()) {
            return _size_of(_self());
        }

        SGCL_INLINE_HOT expected<void, error> rewind() const noexcept(_nothrow_seek<const D>())
        requires detail::ConstSeek<D> {
            auto r = _self().seek(0, seek_from::begin);
            if (!r) {
                return detail::fail(r);
            }
            return {};
        }

        SGCL_INLINE_HOT expected<void, error> rewind() noexcept(_nothrow_seek<D>()) {
            auto r = _self().seek(0, seek_from::begin);
            if (!r) {
                return detail::fail(r);
            }
            return {};
        }

    protected:
        seeker(const seeker&) = default;
        seeker& operator=(const seeker&) = default;

    private:
        // Whether Self's seek (const D or D) cannot throw; false where it
        // cannot be called at all, so that the specifier of a form the
        // constraint excludes is never ill-formed
        template<class Self>
        SGCL_INLINE_HOT static constexpr bool _nothrow_seek() noexcept {
            if constexpr (requires(Self& s) { s.seek(int64_t(0), seek_from::begin); }) {
                return noexcept(expected<uint64_t, error>(std::declval<Self&>().seek(int64_t(0), seek_from::begin)));
            } else {
                return false;
            }
        }

        // the end, the position, back: three seeks
        template<class Self>
        static expected<uint64_t, error> _size_of(Self& s) noexcept(_nothrow_seek<Self>()) {
            auto here = s.seek(0, seek_from::current);
            if (!here) {
                return here;
            }
            auto end = s.seek(0, seek_from::end);
            if (!end) {
                return end;
            }
            auto back = s.seek(static_cast<int64_t>(*here), seek_from::begin);
            if (!back) {
                return back;
            }
            return end;
        }

        SGCL_INLINE_HOT const D& _self() const noexcept {
            return static_cast<const D&>(*this);
        }

        SGCL_INLINE_HOT D& _self() noexcept {
            return static_cast<D&>(*this);
        }
    };
}
