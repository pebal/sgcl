//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The second image of shared/box.cpp: a library of the program's, built with
// hidden visibility (a plugin's Release flags) and linked with the shared
// library, as the program is. The BoxShape it makes carries its own vtable
// and typeinfo, and the BoxDerived it makes by make_tracked its own typeinfo
#include <tests/shared/box_shape.h>
#include <sgcl/core/make_tracked.h>

extern "C" __attribute__((visibility("default"))) const BoxShape* box_image_shape() {
    static const BoxShape shape;
    return &shape;
}

__attribute__((visibility("default"))) sgcl::tracked_ptr<BoxBase> box_image_derived() {
    return sgcl::make_tracked<BoxDerived>();
}
