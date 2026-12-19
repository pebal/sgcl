//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/deque.h>
#include <sgcl/core/detail/from_range.h>
#include <sgcl/core/detail/nothrow_function.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/family.h>
#include <sgcl/core/mixin/container_adapter.h>
#include <sgcl/core/vector.h>

#include <algorithm>
#include <compare>
#include <concepts>
#include <iterator>
#include <ranges>
#include <type_traits>
#include <utility>

namespace sgcl::inline v1 {
    // std::queue and std::priority_queue over managed containers. The
    // containers hold tracked pointers, so an adapter lives where a
    // tracked_ptr may: on a thread's stack or inside a managed object.
    // empty() and size() are mixin::container_adapter's, over c.
    template<class T, class Container = deque<T>>
    class queue
    : public mixin::container_adapter<queue<T, Container>> {
        friend class mixin::container_adapter<queue>;   // c, for empty and size

    public:
        using container_type = Container;
        using value_type = typename Container::value_type;
        using families = sgcl::families<family::container_adapter<value_type>>;
        using size_type = typename Container::size_type;
        using reference = typename Container::reference;
        using const_reference = typename Container::const_reference;

        SGCL_INLINE_HOT queue() noexcept(std::is_nothrow_default_constructible_v<Container> && std::is_nothrow_move_constructible_v<Container>)
        : queue(Container()) {
        }

        SGCL_INLINE_HOT explicit queue(const Container& cont) noexcept(std::is_nothrow_copy_constructible_v<Container>)
        : c(cont) {
        }

        SGCL_INLINE_HOT explicit queue(Container&& cont) noexcept(std::is_nothrow_move_constructible_v<Container>)
        : c(std::move(cont)) {
        }

        template<std::input_iterator InputIt>
        SGCL_INLINE_HOT queue(InputIt first, InputIt last)
        : c(first, last) {
        }

        // From a range, as C++23's from_range: the container made of it
        template<detail::CompatibleRange<T> R>
        SGCL_INLINE_HOT queue(from_range_t, R&& r)
        : c(detail::container_of<Container>(std::forward<R>(r))) {
        }

        SGCL_INLINE_HOT reference front() noexcept(noexcept(c.front())) {
            return c.front();
        }

        SGCL_INLINE_HOT const_reference front() const noexcept(noexcept(c.front())) {
            return c.front();
        }

        SGCL_INLINE_HOT reference back() noexcept(noexcept(c.back())) {
            return c.back();
        }

        SGCL_INLINE_HOT const_reference back() const noexcept(noexcept(c.back())) {
            return c.back();
        }

        SGCL_INLINE_HOT void push(const value_type& value) noexcept(noexcept(c.push_back(value))) {
            c.push_back(value);
        }

        SGCL_INLINE_HOT void push(value_type&& value) noexcept(noexcept(c.push_back(std::move(value)))) {
            c.push_back(std::move(value));
        }

        template<class... A>
        SGCL_INLINE_HOT decltype(auto) emplace(A&&... a) noexcept(noexcept(c.emplace_back(std::forward<A>(a)...))) {
            return c.emplace_back(std::forward<A>(a)...);
        }

        // The elements of a range pushed in order (C++23): by the
        // container's append_range when it has one
        template<detail::CompatibleRange<T> R> SGCL_INLINE_HOT void push_range(R&& r) { detail::append_to(c, std::forward<R>(r)); }

        SGCL_INLINE_HOT void pop() noexcept(noexcept(c.pop_front())) {
            c.pop_front();
        }

        SGCL_INLINE_HOT void swap(queue& other) noexcept(std::is_nothrow_swappable_v<Container>) {
            using std::swap;
            swap(c, other.c);
        }

        // As the container compares, and only where it does
        SGCL_INLINE_HOT friend bool operator==(const queue& lhs, const queue& rhs) requires std::equality_comparable<Container> {
            return lhs.c == rhs.c;
        }

        SGCL_INLINE_HOT friend auto operator<=>(const queue& lhs, const queue& rhs) requires std::three_way_comparable<Container> {
            return lhs.c <=> rhs.c;
        }

    protected:
        Container c;
    };

    template<class T, class Container>
    SGCL_INLINE_HOT void swap(queue<T, Container>& lhs, queue<T, Container>& rhs) noexcept(noexcept(lhs.swap(rhs))) {
        lhs.swap(rhs);
    }

    template<class T, class Container = vector<T>, class Compare = sgcl::less<typename Container::value_type>>
    class priority_queue
    : public mixin::container_adapter<priority_queue<T, Container, Compare>> {
        friend class mixin::container_adapter<priority_queue>;   // c, for empty and size

    public:
        using container_type = Container;
        using value_compare = Compare;
        using value_type = typename Container::value_type;
        using families = sgcl::families<family::container_adapter<value_type>>;
        using size_type = typename Container::size_type;
        using reference = typename Container::reference;
        using const_reference = typename Container::const_reference;

        static_assert(detail::nothrow_function_object<Compare, const value_type&, const value_type&>, "sgcl::priority_queue: Compare must be noexcept");

        // An empty container is a heap already: nothing is moved
        SGCL_INLINE_HOT priority_queue() noexcept(std::is_nothrow_default_constructible_v<Container> && std::is_nothrow_default_constructible_v<Compare>)
        : c()
        , comp() {
        }

        SGCL_INLINE_HOT explicit priority_queue(const Compare& compare) noexcept(std::is_nothrow_default_constructible_v<Container> && std::is_nothrow_copy_constructible_v<Compare>)
        : c()
        , comp(compare) {
        }

        SGCL_INLINE_HOT priority_queue(const Compare& compare, const Container& cont) noexcept(_nothrow_made_of<const Container&>())
        : c(cont)
        , comp(compare) {
            std::make_heap(c.begin(), c.end(), comp);
        }

        SGCL_INLINE_HOT priority_queue(const Compare& compare, Container&& cont) noexcept(_nothrow_made_of<Container&&>())
        : c(std::move(cont))
        , comp(compare) {
            std::make_heap(c.begin(), c.end(), comp);
        }

        template<std::input_iterator InputIt>
        SGCL_INLINE_HOT priority_queue(InputIt first, InputIt last, const Compare& compare = Compare())
        : c(first, last)
        , comp(compare) {
            std::make_heap(c.begin(), c.end(), comp);
        }

        // From a range, as C++23's from_range: the container made of it,
        // then the heap made once
        template<detail::CompatibleRange<T> R>
        SGCL_INLINE_HOT priority_queue(from_range_t, R&& r, const Compare& compare = Compare())
        : c(detail::container_of<Container>(std::forward<R>(r)))
        , comp(compare) {
            std::make_heap(c.begin(), c.end(), comp);
        }

        template<std::input_iterator InputIt>
        SGCL_INLINE_HOT priority_queue(InputIt first, InputIt last, const Compare& compare, const Container& cont)
        : c(cont)
        , comp(compare) {
            c.insert(c.end(), first, last);
            std::make_heap(c.begin(), c.end(), comp);
        }

        template<std::input_iterator InputIt>
        SGCL_INLINE_HOT priority_queue(InputIt first, InputIt last, const Compare& compare, Container&& cont)
        : c(std::move(cont))
        , comp(compare) {
            c.insert(c.end(), first, last);
            std::make_heap(c.begin(), c.end(), comp);
        }

        SGCL_INLINE_HOT const_reference top() const noexcept(noexcept(c.front())) {
            return c.front();
        }

        SGCL_INLINE_HOT void push(const value_type& value) noexcept(noexcept(c.push_back(value)) && _nothrow_heap()) {
            c.push_back(value);
            std::push_heap(c.begin(), c.end(), comp);
        }

        SGCL_INLINE_HOT void push(value_type&& value) noexcept(noexcept(c.push_back(std::move(value))) && _nothrow_heap()) {
            c.push_back(std::move(value));
            std::push_heap(c.begin(), c.end(), comp);
        }

        template<class... A>
        SGCL_INLINE_HOT void emplace(A&&... a) noexcept(noexcept(c.emplace_back(std::forward<A>(a)...)) && _nothrow_heap()) {
            c.emplace_back(std::forward<A>(a)...);
            std::push_heap(c.begin(), c.end(), comp);
        }

        // The elements of a range appended, then the heap made again once
        // (C++23: make_heap over the whole container)
        template<detail::CompatibleRange<T> R>
        SGCL_INLINE_HOT void push_range(R&& r) {
            detail::append_to(c, std::forward<R>(r));
            std::make_heap(c.begin(), c.end(), comp);
        }

        SGCL_INLINE_HOT void pop() noexcept(noexcept(c.pop_back()) && _nothrow_heap()) {
            std::pop_heap(c.begin(), c.end(), comp);
            c.pop_back();
        }

        SGCL_INLINE_HOT void swap(priority_queue& other) noexcept(std::is_nothrow_swappable_v<Container> && std::is_nothrow_swappable_v<Compare>) {
            using std::swap;
            swap(c, other.c);
            swap(comp, other.comp);
        }

    protected:
        Container c;
        Compare comp;

        // The heap's steps move the elements (the comparator is noexcept)
        SGCL_INLINE_HOT static constexpr bool _nothrow_heap() noexcept {
            return std::is_nothrow_move_constructible_v<value_type> && std::is_nothrow_move_assignable_v<value_type>;
        }

        // A queue made of a container: the container copied or moved in,
        // the comparator copied, and the heap made of the elements
        template<class C>
        SGCL_INLINE_HOT static constexpr bool _nothrow_made_of() noexcept {
            return std::is_nothrow_constructible_v<Container, C> && std::is_nothrow_copy_constructible_v<Compare> && _nothrow_heap();
        }
    };

    template<class T, class Container, class Compare>
    SGCL_INLINE_HOT void swap(priority_queue<T, Container, Compare>& lhs, priority_queue<T, Container, Compare>& rhs) noexcept(noexcept(lhs.swap(rhs))) {
        lhs.swap(rhs);
    }

    // Deduction, as for std::queue and std::priority_queue
    template<class Container>
    queue(Container) -> queue<typename Container::value_type, Container>;
    template<class InputIt> queue(InputIt, InputIt) -> queue<std::iter_value_t<InputIt>>;
    template<class Compare, class Container>
    priority_queue(Compare, Container) -> priority_queue<typename Container::value_type, Container, Compare>;
    template<class InputIt, class Compare = sgcl::less<std::iter_value_t<InputIt>>> priority_queue(InputIt, InputIt, Compare = Compare()) -> priority_queue<std::iter_value_t<InputIt>, vector<std::iter_value_t<InputIt>>, Compare>;
    template<class InputIt, class Compare, class Container> priority_queue(InputIt, InputIt, Compare, Container) -> priority_queue<typename Container::value_type, Container, Compare>;
    template<std::ranges::input_range R> queue(from_range_t, R&&) -> queue<std::ranges::range_value_t<R>>;
    template<std::ranges::input_range R, class Compare = sgcl::less<std::ranges::range_value_t<R>>> priority_queue(from_range_t, R&&, Compare = Compare()) -> priority_queue<std::ranges::range_value_t<R>, vector<std::ranges::range_value_t<R>>, Compare>;
}
