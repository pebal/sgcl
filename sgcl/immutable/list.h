//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/vector.h>
#include <sgcl/core/detail/from_range.h>
#include <sgcl/core/detail/held_access.h>
#include <sgcl/core/mixin/mixin.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/unique_ptr.h>
#include <sgcl/immutable/detail/nothrow_iteration.h>

#include <algorithm>
#include <cassert>
#include <concepts>
#include <cstddef>
#include <initializer_list>
#include <iterator>
#include <limits>
#include <ranges>
#include <type_traits>
#include <utility>

namespace sgcl::inline v1::immutable {
    namespace detail {
        // A cell of list: the element and the rest of the list. Never
        // modified once a list holds it: a push_front is a new cell in
        // front of the old first one, and every cell behind is shared
        // with every list that reaches it. A type of its own (its pool),
        // made by make() only, so that a cell is always a managed object.
        template<class T>
        struct ListCell {
            T value;
            tracked_ptr<ListCell> next;

            template<class... A>
            SGCL_INLINE_HOT static unique_ptr<ListCell> make(const tracked_ptr<ListCell>& next, A&&... a) noexcept(std::is_nothrow_constructible_v<T, A...>) {
                return make_tracked<ListCell>(next, std::forward<A>(a)...);
            }

        private:
            friend class sgcl::detail::MakerBase;

            template<class... A>
            SGCL_INLINE_HOT explicit ListCell(const tracked_ptr<ListCell>& n, A&&... a) noexcept(std::is_nothrow_constructible_v<T, A...>)
            : value(std::forward<A>(a)...)
            , next(n) {
            }
        };
    }

    // The immutable list (the list of Lisp, ML and Elm, Go's container/
    // list being something else): a sequence read from the front, every
    // change of which returns a new list and leaves the old one as it
    // was. A chain of cells, each holding an element and the rest; a
    // push_front is one new cell in front of the old chain, which the
    // new list shares with the old, so the old list stays a list of its
    // own and the two share everything but the first cell: O(1), one
    // allocation, whatever the length. pop_front is the rest of the
    // chain, no allocation at all; front and empty read the first cell.
    // What is not O(1) is not offered: no index, no push_back, no size
    // kept per cell — size() is a word of the list, kept as cells are
    // added and dropped. The tail of a list is a list; a list built from
    // a range holds the elements in the range's order (the cells made
    // from the back).
    //
    // The list is two words: the count and a tracked_ptr to the first
    // cell. It lives where a tracked_ptr may, on a stack or inside a
    // managed object, and a copy of it is a copy of those words. The
    // cells are managed objects that no version owns: a cell reached by
    // ten lists is one cell, collected once the last of them is dropped.
    // Elements are const through the list; an element holding tracked
    // pointers is traced where it lives, in its cell. A list of a
    // million cells is dropped in one sweep, not by a chain of
    // destructors: the cells die together, in no particular order.
    template<class T>
    class list   // read as any range; == its own (a version and its copy by the chain)
    : public mixin::comparable<list<T>, T>
    , public mixin::container_ops<list<T>, T> {
        using Cell = detail::ListCell<T>;

        // What a change may throw: the construction of an element (a
        // copy of every one for reverse). Out of memory ends the program
        // (make_tracked) and throws nothing.
        static constexpr bool NothrowCopy = std::is_nothrow_copy_constructible_v<T>;

        // A range read into cells: from the back when the iterator can
        // step back, else through a buffer the elements are then moved out of
        template<class It, class S = It>
        static constexpr bool NothrowRange = detail::nothrow_iteration<It, S> && std::is_nothrow_constructible_v<T, std::iter_reference_t<It>>
            && (std::bidirectional_iterator<It> || std::is_nothrow_move_constructible_v<T>);

    public:
        using families = sgcl::families<sgcl::family::immutable<T>, sgcl::family::ordered<T>>;
        using value_type = T;
        using reference = const T&;
        using const_reference = const T&;
        using pointer = const T*;
        using const_pointer = const T*;
        using size_type = size_t;
        using difference_type = ptrdiff_t;

        // The iterator: a raw pointer to a cell, valid while the list
        // that gave it holds the chain (a cell reached is alive while its
        // list is; a copy of the iterator kept past the list roots
        // nothing). Forward only.
        class const_iterator {
        public:
            using iterator_concept = std::forward_iterator_tag;
            using iterator_category = std::forward_iterator_tag;
            using value_type = T;
            using reference = const T&;
            using pointer = const T*;
            using difference_type = ptrdiff_t;

            const_iterator() noexcept = default;
            const_iterator(const const_iterator&) noexcept = default;
            const_iterator& operator=(const const_iterator&) noexcept = default;

            // A dead iterator keeps no word that the conservative scan of
            // the stack could take for a root
            SGCL_INLINE_HOT ~const_iterator() noexcept {   // volatile, as tracked_ptr's: a store the compiler may not drop as dead
                *(const void* volatile*)&_cell = nullptr;
            }

            SGCL_INLINE_HOT reference operator*() const noexcept {
                return _cell->value;
            }

            SGCL_INLINE_HOT pointer operator->() const noexcept {
                return &_cell->value;
            }

            SGCL_INLINE_HOT const_iterator& operator++() noexcept {
                _cell = _cell->next.get();
                return *this;
            }

            SGCL_INLINE_HOT const_iterator operator++(int) noexcept {
                auto t = *this;
                ++*this;
                return t;
            }

            SGCL_INLINE_HOT friend bool operator==(const const_iterator& a, const const_iterator& b) noexcept {
                return a._cell == b._cell;
            }

        private:
            friend class list;

            SGCL_INLINE_HOT explicit const_iterator(const Cell* cell) noexcept
            : _cell(cell) {
            }

            // rules-lint: ok P1: an iterator of the list's, valid while a list holds the chain, whose words keep every cell; zeroed at its end (RULES 3.5)
            const Cell* _cell = nullptr;
        };

        using iterator = const_iterator;

        // Empty
        list() noexcept = default;

        // The elements of a range, in its order: the cells made from the
        // back, one allocation each
        template<std::input_iterator InputIt>
        SGCL_INLINE_HOT list(InputIt first, InputIt last) noexcept(NothrowRange<InputIt>) {
            _construct_range(std::move(first), std::move(last));
        }

        SGCL_INLINE_HOT list(std::initializer_list<T> ilist) noexcept(NothrowCopy)
        : list(ilist.begin(), ilist.end()) {
        }

        // From a range of what the elements are made of (as the mutable
        // containers take one), as C++23's from_range, its one form (DESIGN
        // 1021)
        template<sgcl::detail::CompatibleRange<T> R>
        SGCL_INLINE_HOT list(from_range_t, R&& r) noexcept(noexcept(std::ranges::begin(r)) && noexcept(std::ranges::end(r)) && NothrowRange<std::ranges::iterator_t<R>, std::ranges::sentinel_t<R>>) {
            _construct_range(std::ranges::begin(r), std::ranges::end(r));
        }

        list(const list&) noexcept = default;
        list(list&&) noexcept = default;
        list& operator=(const list&) noexcept = default;
        list& operator=(list&&) noexcept = default;

        SGCL_INLINE_HOT const_iterator begin() const noexcept {
            return const_iterator(_head.get());
        }

        SGCL_INLINE_HOT const_iterator end() const noexcept {
            return const_iterator();
        }

        SGCL_INLINE_HOT const_iterator cbegin() const noexcept {
            return begin();
        }

        SGCL_INLINE_HOT const_iterator cend() const noexcept {
            return end();
        }

        SGCL_INLINE_HOT size_type size() const noexcept {
            return _size;
        }

        // The most elements a list may hold: a cell each, as many as the
        // address space has room for and an iterator's difference counts
        // (PTRDIFF_MAX / sizeof(cell), as std::list's). Never passed: every
        // element is a cell of its own, made by the operation that adds it,
        // so memory ends the program first (make_tracked), and no operation
        // checks it
        SGCL_INLINE_HOT constexpr size_type max_size() const noexcept {
            return size_type(std::numeric_limits<difference_type>::max()) / sizeof(Cell);
        }

        SGCL_INLINE_HOT bool empty() const noexcept {
            return _size == 0;
        }

        // The first element: undefined on an empty list, as front() of any sequence
        SGCL_INLINE_HOT const_reference front() const noexcept {
            assert(!empty());
            return _head->value;
        }

        // The list with value in front: a new cell, the rest shared
        SGCL_INLINE_HOT list push_front(const T& value) const noexcept(NothrowCopy) {
            return list(_size + 1, Cell::make(_head, value));
        }

        SGCL_INLINE_HOT list push_front(T&& value) const noexcept(std::is_nothrow_move_constructible_v<T>) {
            return list(_size + 1, Cell::make(_head, std::move(value)));
        }

        template<class... A>
        SGCL_INLINE_HOT list emplace_front(A&&... a) const noexcept(std::is_nothrow_constructible_v<T, A...>) {
            return list(_size + 1, Cell::make(_head, std::forward<A>(a)...));
        }

        // The list without its first element: the rest of the chain, no
        // allocation; undefined on an empty list
        SGCL_INLINE_HOT list pop_front() const noexcept {
            assert(!empty());
            return list(_size - 1, _head->next);
        }

        // The elements in the reverse order: a new chain of every cell
        list reverse() const noexcept(NothrowCopy) {
            list r;
            for (auto& v : *this) {
                r._push(v);
            }
            return r;
        }

        // The elements pred accepts, in their order: the cells after the
        // last one left out shared, the ones before it made anew for the
        // elements kept; this list itself when pred accepts them all
        template<class Pred>
        requires std::predicate<Pred&, const T&>
        list filter(Pred pred) const noexcept(NothrowCopy && std::is_nothrow_invocable_v<Pred&, const T&>) {
            return _rebuilt([&](const T& v, auto& keep, auto&) { if (pred(v)) keep(v); }, [&](const T& v) { return !pred(v); });
        }

        // f(element) in place of every element pred accepts: the cells
        // after the last one changed shared; this list itself when pred
        // accepts none
        template<class Pred, class F>
        requires std::predicate<Pred&, const T&> && std::invocable<F&, const T&> && std::convertible_to<std::invoke_result_t<F&, const T&>, T>
        list update_if(Pred pred, F f) const {
            return _rebuilt([&](const T& v, auto& keep, auto& make) { if (pred(v)) make(f(v)); else keep(v); }, [&](const T& v) { return bool(pred(v)); });
        }

        // Comparison by the elements, in order; a version and its copy
        // are equal by their chain
        SGCL_INLINE_HOT friend bool operator==(const list& a, const list& b) requires req::equatable<T> {
            if (a._head == b._head) {
                return true;
            }
            return a._size == b._size && std::equal(a.begin(), a.end(), b.begin());
        }

        SGCL_INLINE_HOT friend bool operator!=(const list& a, const list& b) requires req::equatable<T> {
            return !(a == b);
        }

    private:
        // The cells of a range made from the back (the constructors from a
        // range): a bidirectional range ending in an iterator walked back,
        // any other gathered first; the end may be a sentinel
        template<class It, class S>
        void _construct_range(It first, S last) noexcept(NothrowRange<It, S>) {
            if constexpr(std::bidirectional_iterator<It> && std::same_as<It, S>) {
                for (auto it = last; it != first;) {
                    --it;
                    _push(*it);
                }
            } else {
                sgcl::vector<T> items(sgcl::from_range, std::ranges::subrange<It, S>(std::move(first), std::move(last)));
                for (auto it = items.rbegin(); it != items.rend(); ++it) {
                    _push(std::move(*it));
                }
            }
        }

        friend struct detail::DiffAccess;

        SGCL_INLINE_HOT list(size_t size, tracked_ptr<Cell> head) noexcept
        : _size(size)
        , _head(std::move(head)) {
        }

        // The list made by `each` over the elements up to the last one
        // `touched` says changes (each calls keep(v) for an element kept
        // as it is, make(x) for a new one, neither for one left out), the
        // cells after it shared. The new elements are made in order into a
        // managed buffer, then linked from the back.
        template<class Each, class Touched>
        list _rebuilt(Each each, Touched touched) const {
            size_t last = 0, i = 0;   // one past the last element touched
            for (auto c = _head.get(); c; c = c->next.get()) {
                ++i;
                if (touched(c->value)) {
                    last = i;
                }
            }
            if (last == 0) {
                return *this;
            }
            sgcl::vector<T> made;   // the elements may hold tracked pointers: a managed buffer
            auto keep = [&](const T& v) { made.push_back(v); };
            auto make = [&](auto&& x) { made.emplace_back(std::forward<decltype(x)>(x)); };
            const Cell* c = _head.get();
            for (i = 0; i < last; ++i, c = c->next.get()) {
                each(c->value, keep, make);
            }
            list r(_size - last, c ? tracked_ptr<Cell>(const_cast<Cell*>(c)) : tracked_ptr<Cell>());
            for (size_t k = made.size(); k-- > 0;) {
                r._push(std::move(made[k]));
            }
            return r;
        }

        // A cell in front, on a list nobody else holds (one being built)
        template<class U>
        SGCL_INLINE_HOT void _push(U&& value) noexcept(std::is_nothrow_constructible_v<T, U&&>) {
            _head = Cell::make(_head, std::forward<U>(value));
            ++_size;
        }

        // The words that keep this version whole, for a walk that keeps an
        // element across the program's code (sgcl::detail::HeldAccess,
        // DESIGN 1511): a version is never changed, an assignment only
        // replaces these words, so a place read under them stays valid
        SGCL_INLINE_HOT size_t _sgcl_hold_version(tracked_ptr<const void>* out) const noexcept {
            out[0] = _head;
            return 1;
        }

        friend struct sgcl::detail::HeldAccess;

        size_t _size = 0;
        tracked_ptr<Cell> _head;
    };

    template<std::input_iterator It>
    list(It, It) -> list<std::iter_value_t<It>>;

    template<std::ranges::input_range R>
    list(from_range_t, R&&) -> list<std::ranges::range_value_t<R>>;

}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::immutable::list<int>) == 16);
    static_assert(alignof(sgcl::immutable::list<int>) == 8);
}
#endif
// ABI layout end
