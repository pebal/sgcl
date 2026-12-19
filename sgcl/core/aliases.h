//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <cstddef>
#include <new>
#include <optional>
#include <source_location>
#include <span>
#include <stdexcept>
#include <string_view>
#include <system_error>
#include <tuple>
#include <utility>

namespace sgcl::inline v1 {
    // The standard types that hold a tracked_ptr or a weak_ptr correctly
    // as they are, under the library's names so that the safe set is one
    // namespace: each keeps its value at a fixed offset of its own, one
    // value per place, so a pointer inside never shares its word with
    // data (README: Pointer maps). std::variant, std::any, std::function
    // and std::expected do not: variant.h, any.h, function.h and
    // expected.h are theirs. Nothing here for std::shared_ptr and
    // std::weak_ptr: a managed object is held by a tracked_ptr.
    using std::optional;
    using std::nullopt;
    using std::nullopt_t;
    using std::make_optional;
    using std::pair;
    using std::make_pair;
    using std::tuple;
    using std::make_tuple;
    using std::tie;
    using std::forward_as_tuple;
    using std::tuple_size;
    using std::tuple_size_v;
    using std::tuple_element;
    using std::tuple_element_t;

    // The error code of the standard library, under the library's name:
    // what an io::error carries (a value of errno in the system category,
    // or a code of a category of the library's own)
    using std::error_code;
    using std::error_category;
    using std::error_condition;

    // The text that is only read, under the library's name (RULES 4 "Text
    // in", DESIGN 671, 672): the parameter of a function that reads a
    // text and whose result points into nothing of it. A view without an
    // owner: no tracked word, so a call pays no barrier and registers
    // nothing, and the text it views lives for the call because the
    // caller holds it. Everything a text is converts to it: a string and
    // a text slice (mixin::text's operator view_type), a std::string, a
    // literal and a pointer (std's constructor: up to the NUL, so a null
    // pointer or an array with no NUL is not a text here, as for
    // std::string_view). It is never a field, a member of a kept value or
    // a capture of a deferred call: a view kept past the call dangles
    // when its text dies (rules-lint V1). basic_string_view for the other
    // character types.
    using std::string_view;
    using std::basic_string_view;

    // The byte of the standard library, under the library's name: the
    // element of every buffer, slice<byte> and slice<const byte>
    using std::byte;

    // The view of contiguous elements that is only read, under the
    // library's name (RULES 4 "Bytes and elements in", DESIGN 712, 744): the
    // parameter of a function that reads bytes or elements and keeps
    // nothing, and what as_span() of a member of family::bytes gives; never
    // a field or a capture of a deferred call
    using std::span;

    // The exceptions the library throws, under the library's names: a
    // broken contract (an index outside, a size past the maximum, an
    // argument outside the domain), and the allocation that failed
    using std::logic_error;
    using std::out_of_range;
    using std::length_error;
    using std::invalid_argument;
    using std::domain_error;
    using std::runtime_error;
    using std::bad_alloc;

    // The place of a call in the source, under the library's name: the
    // parameter whose default argument, source_location::current(), takes
    // the file, line and column of the call where the call is written
    // (buggify, buggify_value, slog::message) and what a log record gives
    // back as its source
    using std::source_location;
}
