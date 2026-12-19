//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/family.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>

#include <array>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <type_traits>
#include <utility>

// The plain memory one call works in, lent by the thread (txt, the formats).
//
// The scratch of a call — the code points of a text being normalized, the
// mapped copy of a text a search walks, the arrays of the bidirectional
// algorithm — holds no pointer and never leaves the call, so it belongs in
// plain memory and not on the managed heap, where it was the garbage of
// every call until the next cycle (the audit of 2026-09-26: 262 KB for one
// search through ten kilobytes). But plain memory from the allocator is a
// malloc and a free per array per call, and a large one is fresh pages
// from the system every time, where the managed pools cost a few
// nanoseconds on the calling thread and leave the rest to the collector's:
// the levels of a short line went from 1.28 to 1.84 us with the paragraph's
// arrays as fresh std::vectors. So a thread keeps a few of each kind and
// lends them out. The call after the first allocates nothing; a call made
// while all of the thread's are out (a scratch inside a scratch) gets one of
// its own.
//
// What goes back is emptied. A slot that holds more than LentKeep is let go
// after the call, and so is one that would take what the thread keeps past
// LentThreadKeep, so that a thread which once searched a text of some
// megabytes does not hold their room for the rest of its life: at most 2 MB
// a thread, whatever it has done.
namespace sgcl::inline v1::detail {
    inline constexpr size_t LentKeep = size_t(256) << 10;
    inline constexpr size_t LentThreadKeep = size_t(2) << 20;
    inline constexpr size_t LentSlots = 8;

    // What ScratchVector's elements must be is what keeps the collector's
    // words out of it: its memory is plain and nothing scans it, so a
    // tracked_ptr there would not keep its target (README, rule 1). None
    // of the library's types that hold one is trivially copyable — a store
    // to a tracked word is a barrier — so the requirement below is the
    // rule, and these say so where it would be broken first.
    static_assert(!std::is_trivially_copyable_v<tracked_ptr<int>>, "a tracked word has a barrier");
    static_assert(!std::is_trivially_copyable_v<string>, "a string holds a tracked word");
    static_assert(!std::is_trivially_copyable_v<string_slice>, "a slice holds its owner");

    // The array of the scratch: plain memory, elements that are bytes to
    // copy. Not a std::vector, because the loops of this module fill their
    // arrays one element at a time, and std::vector's push_back measured
    // 2.0 ns an element where this one, a count and a capacity beside a
    // pointer as the library's vector keeps them, costs 0.6 — which over
    // the mapping of a text was a search a quarter slower than on the
    // managed heap.
    template<class T>
    class ScratchVector {
        static_assert(std::is_trivially_copyable_v<T> && std::is_trivially_destructible_v<T>,
                      "ScratchVector holds elements that are bytes to copy, never a tracked word: "
                      "its memory is not scanned");

    public:
        using value_type = T;
        using size_type = size_t;
        using iterator = T*;
        using const_iterator = const T*;

        ScratchVector() noexcept = default;

        SGCL_INLINE_HOT ScratchVector(const ScratchVector& other) noexcept {
            assign(other.begin(), other.end());
        }

        SGCL_INLINE_HOT ScratchVector(ScratchVector&& other) noexcept
        : _data(std::exchange(other._data, nullptr))
        , _size(std::exchange(other._size, 0))
        , _capacity(std::exchange(other._capacity, 0)) {
        }

        SGCL_INLINE_HOT ScratchVector& operator=(const ScratchVector& other) noexcept {
            if (this != &other) {
                assign(other.begin(), other.end());
            }
            return *this;
        }

        SGCL_INLINE_HOT ScratchVector& operator=(ScratchVector&& other) noexcept {
            if (this != &other) {
                std::free(_data);
                _data = std::exchange(other._data, nullptr);
                _size = std::exchange(other._size, 0);
                _capacity = std::exchange(other._capacity, 0);
            }
            return *this;
        }

        SGCL_INLINE_HOT ~ScratchVector() {
            std::free(_data);
        }

        SGCL_INLINE_HOT size_t size() const noexcept {
            return _size;
        }

        SGCL_INLINE_HOT bool empty() const noexcept {
            return _size == 0;
        }

        SGCL_INLINE_HOT size_t capacity() const noexcept {
            return _capacity;
        }

        SGCL_INLINE_HOT T* data() noexcept {
            return _data;
        }

        SGCL_INLINE_HOT const T* data() const noexcept {
            return _data;
        }

        SGCL_INLINE_HOT T* begin() noexcept {
            return _data;
        }

        SGCL_INLINE_HOT T* end() noexcept {
            return _data + _size;
        }

        SGCL_INLINE_HOT const T* begin() const noexcept {
            return _data;
        }

        SGCL_INLINE_HOT const T* end() const noexcept {
            return _data + _size;
        }

        SGCL_INLINE_HOT T& operator[](size_t i) noexcept {
            return _data[i];
        }

        SGCL_INLINE_HOT const T& operator[](size_t i) const noexcept {
            return _data[i];
        }

        SGCL_INLINE_HOT T& front() noexcept {
            return _data[0];
        }

        SGCL_INLINE_HOT const T& front() const noexcept {
            return _data[0];
        }

        SGCL_INLINE_HOT T& back() noexcept {
            return _data[_size - 1];
        }

        SGCL_INLINE_HOT const T& back() const noexcept {
            return _data[_size - 1];
        }

        SGCL_INLINE_HOT void clear() noexcept {
            _size = 0;
        }

        // The members that grow cannot throw: a failed realloc ends the
        // program (os::memory_refused)
        SGCL_INLINE_HOT void reserve(size_t n) noexcept {
            if (n > _capacity) {
                _grow_to(n);
            }
        }

        SGCL_INLINE_HOT void resize(size_t n) noexcept {
            reserve(n);
            if (n > _size) {
                fill_bytes(static_cast<void*>(_data + _size), 0, (n - _size) * sizeof(T));
            }
            _size = n;
        }

        void assign(size_t n, const T& value) noexcept {
            _size = 0;
            reserve(n);
            for (size_t i = 0; i < n; ++i) {
                _data[i] = value;
            }
            _size = n;
        }

        template<class It>
        SGCL_INLINE_HOT void assign(It first, It last) noexcept {
            _size = 0;
            append(first, last);
        }

        SGCL_INLINE_HOT void push_back(const T& value) noexcept {
            if (_size == _capacity) [[unlikely]] {
                _grow_to(_size + 1);
            }
            _data[_size++] = value;
        }

        template<class... A>
        SGCL_INLINE_HOT T& emplace_back(A&&... a) noexcept(noexcept(T{std::forward<A>(a)...})) {
            push_back(T{std::forward<A>(a)...});
            return back();
        }

        SGCL_INLINE_HOT void pop_back() noexcept {
            --_size;
        }

        // The elements [first, last) at the end
        template<class It>
        void append(It first, It last) noexcept {
            size_t n = size_t(last - first);
            reserve(_size + n);
            for (size_t i = 0; i < n; ++i) {
                _data[_size + i] = first[i];
            }
            _size += n;
        }

        // One element in front of `at`, the rest moved up
        SGCL_INLINE_HOT void insert(const T* at, const T& value) noexcept {
            size_t i = size_t(at - _data);
            T copy = value;
            push_back(copy);
            // the two runs overlap by all but one element
            sgcl::detail::move_bytes(_data + i + 1, _data + i, (_size - 1 - i) * sizeof(T));
            _data[i] = copy;
        }

        SGCL_INLINE_HOT friend bool operator==(const ScratchVector& a, const ScratchVector& b) noexcept {
            return a._size == b._size && (a._size == 0 || std::memcmp(a._data, b._data, a._size * sizeof(T)) == 0);
        }

    private:
        SGCL_NOINLINE void _grow_to(size_t n) noexcept {
            size_t cap = _capacity * 2;
            if (cap < n) {
                cap = n;
            }
            if (cap < 16) {
                cap = 16;
            }
            void* p = std::realloc(_data, cap * sizeof(T));
            if (!p) [[unlikely]] {
                sgcl::detail::os::memory_refused("a scratch array", cap * sizeof(T));
            }
            _data = static_cast<T*>(p);
            _capacity = cap;
        }

        T* _data = nullptr;
        size_t _size = 0;
        size_t _capacity = 0;
    };

    template<class T>
    struct IsScratchVector : std::false_type {};

    template<class T>
    struct IsScratchVector<ScratchVector<T>> : std::true_type {};

    // Every array of a scratch, handed to f: a ScratchVector is its own
    // one, a struct of them has a lent_each of its own, found by argument
    // dependent lookup
    template<class T, class F>
    SGCL_INLINE_HOT void lent_arrays(T& value, F&& f) noexcept {
        if constexpr (IsScratchVector<T>::value) {
            f(value);
        } else {
            lent_each(value, f);
        }
    }

    // The bytes the slots of every kind keep on this thread while they
    // are not lent
    SGCL_API size_t& lent_kept_bytes() noexcept;

    // A T of the thread's for as long as this lives. T is a ScratchVector
    // or a struct of them (lent_arrays).
    template<class T>
    class Lent {
    public:
        Lent() noexcept {
            for (auto& s : _slots()) {
                if (!s.busy) {
                    s.busy = true;
                    lent_kept_bytes() -= s.kept;
                    s.kept = 0;
                    _held = &s;
                    _value = &s.value;
                    return;
                }
            }
            _value = &_own.emplace();
        }

        Lent(const Lent&) = delete;
        Lent& operator=(const Lent&) = delete;

        // What goes back is emptied, and kept only while the slot and
        // the thread stay within their bounds
        ~Lent() {
            if (!_held) {
                return;
            }
            size_t bytes = 0;
            lent_arrays(_held->value, [&](auto& v) {
                bytes += v.capacity() * sizeof(*v.data());
            });
            auto& kept = lent_kept_bytes();
            if (bytes > LentKeep || kept + bytes > LentThreadKeep) {
                _held->value = T{};
            } else {
                lent_arrays(_held->value, [](auto& v) {
                    v.clear();
                });
                _held->kept = bytes;
                kept += bytes;
            }
            _held->busy = false;
        }

        SGCL_INLINE_HOT T& operator*() const noexcept {
            return *_value;
        }

        SGCL_INLINE_HOT T* operator->() const noexcept {
            return _value;
        }

    private:
        struct Slot {
            T value {};
            size_t kept = 0;     // the bytes it holds while it is not lent
            bool busy = false;
        };

        static std::array<Slot, LentSlots>& _slots() noexcept {
            static thread_local std::array<Slot, LentSlots> slots;
            return slots;
        }

        Slot* _held = nullptr;
        T* _value = nullptr;
        optional<T> _own;
    };
}
