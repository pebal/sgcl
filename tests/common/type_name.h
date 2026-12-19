//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// A type the collector reports (collector::type_statistics::type, a
// referrer's or a heap object's type) compared with a type the test names,
// by the type's name. Not by typeid's ==: in the shared build
// (SGCL_SHARED) a type of the library is hidden (-fvisibility=hidden), its
// typeinfo unique per image and compared by address (DESIGN 580: typeid of
// a hidden type, left to the owner), and an object carries the typeinfo of
// the image that made it: the library's for what the library makes (a
// relay's or a copy's block, a string a parser made), the program's for
// what the program's inline code makes. The statistics then hold one row
// of the type for each image, and == with the program's typeid sees only
// the program's: a count of what the library makes was 0 there, and a
// test that the library makes none passed without looking. A type of
// default visibility (the builtin types, std's) has a typeinfo flagged
// non-unique and compared by name already, where == holds across images.
#pragma once

#include <cstring>
#include <typeinfo>

// Whether `type` (null for none) is `want`
inline bool is_type(const std::type_info* type, const std::type_info& want) noexcept {
    return type && std::strcmp(type->name(), want.name()) == 0;
}
