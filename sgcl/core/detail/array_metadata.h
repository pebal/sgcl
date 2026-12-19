//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/types.h>

#include <cstddef>
#include <typeinfo>

namespace sgcl::inline v1::detail {
    // What a buffer's header names about its elements (array_base.h): the
    // element type's pointer map, for the marking of the elements, its
    // type, for the statistics, its size, for the stride, and whether the
    // buffer holds a string's characters (a buffer of StringByte past the
    // size classes of the strings, string_data.h): what a slice's owner is
    // tested for before a string takes the buffer as its own (string.h:
    // _whole_string), as Metadata::is_string is for a string in a size
    // class. One per element type (page_info.h: array_metadata). The flag
    // is the last field, read by the strings alone: the allocation, the
    // marking and the sweep of every buffer read the fields before it, at
    // the offsets they had (DESIGN 679).
    struct ArrayMetadata {
        template<class T>
        SGCL_INLINE_HOT ArrayMetadata(T*) noexcept
        : child_pointers(TypeInfo<T>::child_pointers())
        , type_info(typeid(T[]))
        , object_size(TypeInfo<T>::ObjectSize)
        , is_string(TypeInfo<T>::IsString) {
        }

        ChildPointers& child_pointers;
        const std::type_info& type_info;
        const size_t object_size;
        const bool is_string;
    };
}
