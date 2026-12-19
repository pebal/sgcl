//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/os.h>
#include <sgcl/crypto/secure_zero.h>

#include <string>
#include <type_traits>
#include <utility>

// A local that held a secret and zeroes itself when it goes, on every path
// out of the function (an early return, an exception): a digest's state
// that hashed a password, a block of key material, the text of a secret on
// its way to being decoded. What a function would otherwise wipe by hand
// before each return, and forget on one of them.
//
// A value of a trivially copyable type (a digest of the module, an array
// of bytes) has its bytes zeroed; a std::string has its whole buffer zeroed,
// up to its capacity, the bytes past its size too. A std::string that is
// to hold a secret reserves what it will need first, so that no growth
// leaves a copy of the secret behind in a buffer it frees.
namespace sgcl::inline v1::crypto::detail {
    template<class T>
    class Wiped {
        static_assert(std::is_trivially_copyable_v<T> || std::is_same_v<T, std::string>,
                      "Wiped<T>: a trivially copyable value, or a std::string");

    public:
        template<class... A>
        SGCL_INLINE_HOT explicit Wiped(A&&... a) noexcept(std::is_nothrow_constructible_v<T, A...>)
        : _value(std::forward<A>(a)...) {
        }

        Wiped(const Wiped&) = delete;
        Wiped& operator=(const Wiped&) = delete;

        SGCL_INLINE_HOT ~Wiped() {
            wipe();
        }

        SGCL_INLINE_HOT T& operator*() noexcept {
            return _value;
        }

        SGCL_INLINE_HOT const T& operator*() const noexcept {
            return _value;
        }

        SGCL_INLINE_HOT T* operator->() noexcept {
            return &_value;
        }

        SGCL_INLINE_HOT const T* operator->() const noexcept {
            return &_value;
        }

        // Zeros over the value now; a string is left empty, its buffer kept
        SGCL_INLINE_HOT void wipe() noexcept {
            if constexpr (std::is_same_v<T, std::string>) {
                // the bytes past the size are the string's own only once
                // they are inside it: resize to the capacity reallocates
                // nothing
                _value.resize(_value.capacity());
                secure_zero(_value.data(), _value.size());
                _value.clear();
            } else {
                secure_zero_object(_value);
            }
        }

    private:
        T _value;
    };
}
