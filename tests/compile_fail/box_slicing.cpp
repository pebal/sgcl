//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// box<T> refuses a type derived from T (owner 2026-10-17, DESIGN 600): each
// case, chosen by its definition (tests/CMakeLists.txt: box_slicing_*), must
// fail to compile, refused by box's constraints (no constructor or assignment
// matches); the ctest passes only on that diagnostic.
// BOX_SLICING_CONTROL compiles: the same file with T itself
#include <sgcl/core.h>

namespace {
    struct Base {
        int a = 1;
    };

    struct Derived : Base {
        int b = 2;
    };
}

int main() {
    Derived d;
    sgcl::box<Derived> boxed;
#if defined(BOX_SLICING_VALUE)
    sgcl::box<Base> b = d;
#elif defined(BOX_SLICING_ASSIGN)
    sgcl::box<Base> b;
    b = d;
#elif defined(BOX_SLICING_IN_PLACE)
    sgcl::box<Base> b(std::in_place, d);
#elif defined(BOX_SLICING_FROM_BOX)
    sgcl::box<Base> b(boxed);
#elif defined(BOX_SLICING_ASSIGN_BOX)
    sgcl::box<Base> b;
    b = boxed;
#else
    sgcl::box<Base> b = Base{};
#endif
    return b->a == 1 && d.b == 2 && boxed->b == 2 ? 0 : 1;
}
