//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/small_vector.h>
#include <sgcl/core/detail/value_ops.h>
#include <sgcl/core/mapper.h>
#include <sgcl/encoding/detail/graph.h>

#include <cstddef>
#include <cstdint>

namespace sgcl::inline v1::encoding::detail {
    // The size of an object, by which diff_fields weighs what it reads again
    // (GraphDiff::_pass, DESIGN 1657): one for itself, one for each field,
    // each element and each key in it, and one for each character of its texts
    // and its keys, of the values it holds by value whole, but not of the
    // objects its pointers lead to. What a walk of the object reads, and what
    // a text of it writes but for the names of the fields, is within a few
    // times that.
    //
    // A walk of its own: an object's size is asked for before the object is
    // gone through, and only of those met again, or once the bound is near.
    // Like the count of the marks (GraphCount) on a stack of its own, a list's, a set's and a
    // map's elements by calls while the thread's stack lasts; the getters
    // and the value forms are run where what they give has a size that is
    // not known from its type
    class GraphSize {
    public:
        // The views, the open values and the holds of the walk it serves
        explicit GraphSize(GraphViews& views) noexcept
            : _views(views) {}

        GraphSize(const GraphSize&) = delete;
        GraphSize& operator=(const GraphSize&) = delete;

        // object: held, of the type ops
        size_t of(const void* object, const ValueOps* ops);

    private:
        // A value to be looked into (index Whole), a part not counted yet
        // (Part), an indexed container's next element, or open values to
        // be closed (Close, p their number)
        struct Todo {
            const void* p;
            const ValueOps* ops;
            const ViewLink* views;
            size_t index;
        };

        static constexpr size_t Whole = SIZE_MAX;
        static constexpr size_t Part = SIZE_MAX - 1;
        static constexpr size_t Close = SIZE_MAX - 2;

        // A field, an element: counted, and what it holds
        void _part(const void* p, const ValueOps* ops, const ViewLink* chain);

        // What a value holds: counted where it is a number, a text or a
        // container of numbers or pointers, put on the stack else
        void _value(const void* p, const ValueOps* ops, const ViewLink* chain);

        void _text(const void* p, const ValueOps* ops);
        void _run(size_t bottom);
        void _visit(const void* p, const ValueOps* ops, const ViewLink* chain);
        void _opened(const void* v, const ValueOps* in, const ViewLink* chain);
        SGCL_NOINLINE void _record(const void* p, const ValueOps* ops, const ViewLink* chain);
        SGCL_NOINLINE void _inside(const void* p, const ValueOps* ops, const ViewLink* chain);

        GraphViews& _views;
        SmallVector<Todo, 16> _todo;
        size_t _n = 0;
        bool _by_places = false;
    };
}
