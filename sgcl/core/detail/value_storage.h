//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/array.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/page_info.h>
#include <sgcl/core/detail/pointer.h>
#include <sgcl/core/detail/type_info.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/detail/pointer_word.h>
#include <sgcl/core/detail/slot.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/weak_ptr.h>

#include <cstddef>
#include <cstring>
#include <functional>
#include <new>
#include <type_traits>
#include <typeinfo>
#include <utility>

namespace sgcl::inline v1::detail {
    template<class T>
    struct IsReferenceWrapper : std::false_type {};

    template<class T>
    struct IsReferenceWrapper<std::reference_wrapper<T>> : std::true_type {};

    // Where any (any.h) and function (function.h) keep a value of a type
    // they do not know: by what it is (pointer_word.h). A pointer word
    // (tracked_ptr, weak_ptr) is constructed in the word of the storage
    // itself; a small value that cannot hold a pointer in a buffer of 16
    // bytes; anything else, an object with tracked pointers among its
    // data first of all, in a managed node of its own (a ValueNode<T>, as the
    // containers keep their elements), held by a tracked_ptr<ValueNode<T>>
    // constructed in the same word. So the word holds null or an address
    // and nothing else, and what it holds is traced: a
    // value that points back at the object holding the storage is a
    // cycle, collected like any other (which a value owned the way a
    // unique_ptr owns, a root by the state of its slot, would not be).
    // The value is destroyed the moment the storage drops it, on that
    // thread, as a container destroys an erased element (slot.h); the
    // node is reclaimed by the collector later. std::any and
    // std::function keep the small value in a buffer inside themselves,
    // where a pointer would share its word with the data of other values
    // (README: Pointer maps), and the large one on the unmanaged heap,
    // where a tracked_ptr may not live. The word is a tracked_ptr, so the
    // storage lives where one may. Extra is what the manager carries
    // besides: the invoker of a function, nothing for an any.
    template<class Extra = std::nullptr_t>
    class ValueStorage {
    protected:
        static constexpr size_t BufferSize = 16;
        static constexpr size_t BufferAlign = 8;

        template<class T>
        static constexpr bool Word = IsPointerWord<T>;

        // A reference_wrapper is one raw pointer to an object elsewhere,
        // never a tracked pointer, so it goes in the buffer as std keeps
        // it (the trait would send it to a node: a word that is not
        // trivially constructible); function's assignment from one is
        // noexcept and allocates nothing. So does a trivially copyable
        // value (a closure of a double, an int64, a raw pointer), which
        // the trait sends to a node for a constructor that is not trivial:
        // a pointer word's copy is not trivial (the write barrier), so no
        // trivially copyable type holds one (the asserts below); vector.h
        // asks the same pair before it copies a buffer by its bytes
        template<class T>
        static constexpr bool PlainData = !TypeInfo<T>::MayContainTracked || std::is_trivially_copyable_v<T>;

        static_assert(!std::is_trivially_copyable_v<tracked_ptr<void>> && !std::is_trivially_copyable_v<weak_ptr<void>> && !std::is_trivially_copyable_v<Pointer>,
            "a pointer word is never trivially copyable: a trivially copyable value holds none");

        template<class T>
        static constexpr bool Inline = (IsReferenceWrapper<T>::value || PlainData<T>) && sizeof(T) <= BufferSize && alignof(T) <= BufferAlign && std::is_nothrow_move_constructible_v<T>;

        struct Manager {
            const std::type_info& type;
            void (*copy)(ValueStorage& to, const ValueStorage& from);   // null for a type that is not copied
            void (*move)(ValueStorage& to, ValueStorage& from) noexcept;
            void (*destroy)(ValueStorage& s) noexcept;
            void* (*get)(const ValueStorage& s) noexcept;
            Extra extra;
        };

        // The pointer word constructed in the storage's word
        template<class T, bool Copyable, Extra X>
        struct WordOps {
            SGCL_INLINE_HOT static void copy(ValueStorage& to, const ValueStorage& from) {
                if constexpr(Copyable) {
                    ::new(to._word) T(*static_cast<const T*>(get(from)));
                    to._manager = from._manager;
                }
            }
            SGCL_INLINE_HOT static void move(ValueStorage& to, ValueStorage& from) noexcept {
                ::new(to._word) T(std::move(*static_cast<T*>(get(from))));
                to._manager = from._manager;
                destroy(from);
            }
            SGCL_INLINE_HOT static void destroy(ValueStorage& s) noexcept {
                static_cast<T*>(get(s))->~T();   // leaves null in the word
                s._manager = nullptr;
            }
            SGCL_INLINE_HOT static void* get(const ValueStorage& s) noexcept {
                return const_cast<unsigned char*>(s._word);
            }
            static constexpr Manager manager = {typeid(T), Copyable ? copy : nullptr, move, destroy, get, X};
        };

        // The value in the buffer
        template<class T, bool Copyable, Extra X>
        struct InlineOps {
            SGCL_INLINE_HOT static void copy(ValueStorage& to, const ValueStorage& from) {
                if constexpr(Copyable) {
                    ::new(to._buffer) T(*static_cast<const T*>(get(from)));
                    to._manager = from._manager;
                }
            }
            SGCL_INLINE_HOT static void move(ValueStorage& to, ValueStorage& from) noexcept {
                ::new(to._buffer) T(std::move(*static_cast<T*>(get(from))));
                to._manager = from._manager;
                destroy(from);
            }
            SGCL_INLINE_HOT static void destroy(ValueStorage& s) noexcept {
                static_cast<T*>(get(s))->~T();
                s._manager = nullptr;
            }
            SGCL_INLINE_HOT static void* get(const ValueStorage& s) noexcept {
                return const_cast<unsigned char*>(s._buffer);
            }
            static constexpr Manager manager = {typeid(T), Copyable ? copy : nullptr, move, destroy, get, X};
        };

        // The value in a managed node of its own, the node's pointer in the
        // storage's word
        template<class T, bool Copyable, Extra X>
        struct NodeOps {
            using Node = ValueNode<T>;   // no destroy function: the storage destroys the value (slot.h)
            using NodePtr = tracked_ptr<Node>;

            SGCL_INLINE_HOT static NodePtr& node(const ValueStorage& s) noexcept {
                return *const_cast<NodePtr*>(reinterpret_cast<const NodePtr*>(s._word));
            }
            // The node made and the value constructed in it first, the
            // node placed in the word only then: a constructor that throws
            // leaves the word as it was (null, with no manager), the node
            // let go by its unique_ptr (it has no destroy function: nothing
            // runs on the value that was never made, slot.h)
            template<class... A>
            SGCL_INLINE_HOT static T& make(ValueStorage& s, A&&... a) noexcept(std::is_nothrow_constructible_v<T, A...>) {
                static_assert(sizeof(detail::Array<sizeof(Node)>) <= detail::PageDataSize, "a value larger than a page is not supported");
                static_assert(NoDestroyFunction<Node>, "a value's node has no destructor (slot.h)");
                auto node = make_tracked<Node>();
                T& v = node->construct(std::forward<A>(a)...);
                ::new(s._word) NodePtr(std::move(node));
                return v;
            }
            SGCL_INLINE_HOT static void copy(ValueStorage& to, const ValueStorage& from) {
                if constexpr(Copyable) {
                    make(to, *static_cast<const T*>(get(from)));
                    to._manager = from._manager;
                }
            }
            SGCL_INLINE_HOT static void move(ValueStorage& to, ValueStorage& from) noexcept {
                ::new(to._word) NodePtr(std::move(node(from)));
                to._manager = from._manager;
                node(from).~NodePtr();   // the moved-from pointer: null
                from._manager = nullptr;
            }
            SGCL_INLINE_HOT static void destroy(ValueStorage& s) noexcept {
                // The value now, by the storage, its owner; the node to the
                // collector, which runs nothing on it. Also in a sweep: the
                // storage dying inside a dying managed object has a node
                // that may be garbage of the same sweep, whose memory stays
                // until the sweep's end (slot.h, as the containers' nodes)
                // (through get(): a dereference of a dying target is the
                // Debug check of DESIGN 636, for the program's peers)
                acquire_dying(node(s).get());
                node(s).get()->destroy();
                node(s).~NodePtr();
                s._manager = nullptr;
            }
            SGCL_INLINE_HOT static void* get(const ValueStorage& s) noexcept {
                return &node(s).get()->value;   // the value's own node, never shared: unchecked, as in destroy
            }
            static constexpr Manager manager = {typeid(T), Copyable ? copy : nullptr, move, destroy, get, X};
        };

        template<class T, bool Copyable, Extra X>
        using Ops = std::conditional_t<Word<T>, WordOps<T, Copyable, X>, std::conditional_t<Inline<T>, InlineOps<T, Copyable, X>, NodeOps<T, Copyable, X>>>;

        ValueStorage() noexcept = default;

        SGCL_INLINE_HOT ValueStorage(const ValueStorage& o) {
            if (o._manager) {
                o._manager->copy(*this, o);
            }
        }

        SGCL_INLINE_HOT ValueStorage(ValueStorage&& o) noexcept {
            if (o._manager) {
                o._manager->move(*this, o);
            }
        }

        SGCL_INLINE_HOT ~ValueStorage() noexcept {
            _reset();
        }

        ValueStorage& operator=(const ValueStorage&) = delete;
        ValueStorage& operator=(ValueStorage&&) = delete;

        template<class T, bool Copyable, Extra X, class... A>
        T& _emplace(A&&... a) noexcept(std::is_nothrow_constructible_v<T, A...>) {
            if constexpr(Word<T>) {
                auto p = ::new(_word) T(std::forward<A>(a)...);
                _manager = &WordOps<T, Copyable, X>::manager;
                return *p;
            } else if constexpr(Inline<T>) {
                auto p = ::new(_buffer) T(std::forward<A>(a)...);
                _manager = &InlineOps<T, Copyable, X>::manager;
                return *p;
            } else {
                auto& v = NodeOps<T, Copyable, X>::make(*this, std::forward<A>(a)...);
                _manager = &NodeOps<T, Copyable, X>::manager;
                return v;
            }
        }

        // The value of type T held here, without the manager: for an
        // invoker that knows T
        template<class T>
        SGCL_INLINE_HOT static T* _value(const ValueStorage& s) noexcept {
            return static_cast<T*>(Ops<T, false, Extra{}>::get(s));
        }

        SGCL_INLINE_HOT void _reset() noexcept {
            if (_manager) {
                _manager->destroy(*this);
            }
        }

        SGCL_INLINE_HOT void _swap(ValueStorage& o) noexcept {
            if (this == &o) {
                return;
            }
            ValueStorage tmp(std::move(o));
            if (_manager) {
                _manager->move(o, *this);
            }
            if (tmp._manager) {
                tmp._manager->move(*this, tmp);
            }
        }

        SGCL_INLINE_HOT void* _get() const noexcept {
            return _manager->get(*this);
        }

        const Manager* _manager = nullptr;
        // null or an address, never data: a pointer word, or the pointer to
        // the node holding the value, constructed in place
        alignas(BufferAlign) unsigned char _word[sizeof(void*)] = {};
        alignas(BufferAlign) unsigned char _buffer[BufferSize];
    };
}
