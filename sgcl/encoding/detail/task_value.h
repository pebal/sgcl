//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/from_range.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>

#include <ranges>
#include <string_view>
#include <type_traits>
#include <utility>

// What a task's save keeps for its job on the blocking pool (json, xml and
// csv async_save; RULES 3.9, pitfall 22; DESIGN 677). The task is lazy and
// its job may run after the caller's memory is gone (a task let go of runs
// to its end), so a value that views memory it does not own is made owned
// in the plain call, before the coroutine starts. task_value, a value of
// json or xml: a slice stays as it is (it holds its owner, which the job
// then holds), a std::string_view (string_view), a char pointer and a char array (to its
// first NUL or its end) a string (DESIGN 672); what else views memory those
// formats refuse to write (a std::span, an adaptor of std::views), so it is
// left as save takes it. task_range, the records of csv, which writes any
// range: also a view or a borrowed range (a std::span, an adaptor of
// std::views over a container) becomes a vector of its elements, written as
// the range is. An owning value is moved as it is. What lies inside the value is the
// program's: a field or an element that views memory (csv's rows of texts
// aside, csv.h) is kept as it is
namespace sgcl::inline v1::encoding::detail {
    template<class T>
    inline constexpr bool IsSlice = false;
    template<class U>
    inline constexpr bool IsSlice<slice<U>> = true;

    template<class T>
    concept ViewsOthers = !IsSlice<T> && !std::is_same_v<T, std::string_view> && std::ranges::input_range<T> && (std::ranges::view<T> || std::ranges::borrowed_range<T>);

    template<class T>
    struct OwnedForTask {
        using type = T;
    };

    template<>
    struct OwnedForTask<std::string_view> {
        using type = string;
    };

    // a char pointer: the string of its characters, to the NUL, a null
    // pointer the empty one (a char array is copied at the call, to its first
    // NUL or its end)
    template<>
    struct OwnedForTask<const char*> {
        using type = string;
    };

    template<>
    struct OwnedForTask<char*> {
        using type = string;
    };

    template<class T>
    using TaskValue = typename OwnedForTask<T>::type;

    template<class R>
    struct OwnedRangeForTask {
        using type = TaskValue<R>;
    };

    template<ViewsOthers R>
    struct OwnedRangeForTask<R> {
        using type = vector<std::remove_cv_t<std::ranges::range_value_t<R>>>;
    };

    template<class R>
    using TaskRange = typename OwnedRangeForTask<R>::type;

    // The making owned cannot throw: a move that cannot, a text (a refused
    // allocation ends the program), a slice (its copy), or elements that
    // copy without throwing out of contiguous memory (no adaptor's
    // function run)
    template<class T>
    consteval bool nothrow_task_value() noexcept {
        if constexpr (std::is_same_v<T, std::string_view> || std::is_same_v<T, const char*> || std::is_same_v<T, char*> || IsSlice<T>) {
            return true;
        } else {
            return std::is_nothrow_move_constructible_v<T>;
        }
    }

    template<class R>
    consteval bool nothrow_task_range() noexcept {
        if constexpr (ViewsOthers<R>) {
            return std::ranges::contiguous_range<R> && std::is_nothrow_copy_constructible_v<std::remove_cv_t<std::ranges::range_value_t<R>>>;
        } else {
            return nothrow_task_value<R>();
        }
    }

    template<class T>
    TaskValue<T> task_value(T& v) noexcept(nothrow_task_value<T>()) {
        if constexpr (std::is_same_v<T, std::string_view>) {
            return string(v);
        } else if constexpr (std::is_same_v<T, const char*> || std::is_same_v<T, char*>) {
            return string(v);
        } else if constexpr (IsSlice<T>) {
            return v;   // a slice holds its owner
        } else {
            return std::move(v);
        }
    }

    template<class R>
    TaskRange<R> task_range(R& r) noexcept(nothrow_task_range<R>()) {
        if constexpr (ViewsOthers<R>) {
            return TaskRange<R>(from_range, r);
        } else {
            return task_value(r);
        }
    }
}
