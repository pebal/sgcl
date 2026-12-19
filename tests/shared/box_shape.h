//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The types of shared/box.cpp, the same types in the program and in its
// image (shared/box_image.cpp), whose vtables and typeinfos the image, built
// with hidden visibility, has of its own
#pragma once

#include <sgcl/core/tracked_ptr.h>

struct BoxShape {
    virtual ~BoxShape() = default;

    virtual int sides() const {
        return 4;
    }

    int side = 3;
};

// The image's: an object of BoxShape the image made, so that its vtable,
// and the typeinfo typeid reads through it, are the image's
extern "C" __attribute__((visibility("default"))) const BoxShape* box_image_shape();

// A non-polymorphic base and a type derived from it: the object the image
// makes by make_tracked is a BoxDerived, so the type the library recorded
// for it is the image's typeinfo of BoxDerived, whose base is the image's
// typeinfo of BoxBase
struct BoxBase {
    int side = 3;
};

struct BoxDerived : BoxBase {
    int extra = 5;
};

// The image's: a BoxDerived made by make_tracked in the image, held by the
// caller as a BoxBase
__attribute__((visibility("default"))) sgcl::tracked_ptr<BoxBase> box_image_derived();
