//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>

#include <cstddef>

namespace sgcl::inline v1::net::nats {
    // A message: its subject, the subject a reply goes to, its data, and
    // the headers of NATS/1.0 (HPUB, HMSG) with a status when the server
    // sets one ("503" no responders)
    struct message {
        string subject;
        string reply;                           // empty: no reply asked for
        slice<const byte> data;                 // the payload: bytes, with the object that keeps them
        vector<pair<string, string>> headers;   // in their order, a name given more than once kept so
        int status = 0;                         // the status of the header block; 0 for none
        string description;                     // the status's text ("No Responders")

        message() = default;

        // The payload of an object that gives its bytes (family::bytes: a
        // string, a string_slice, a vector<byte>, a slice<const byte>, a
        // class of the program): kept with its owner, no copy, where the
        // object has an as_slice() of its own; copied once where it has
        // none (an array<byte, N>). A piece keeps its whole owner alive as
        // long as the message lives; a vector<byte> is shared, not a
        // snapshot. (The constraint starts with the cheap test of a
        // `families` line, as string's and slice's constructors do:
        // expected<message, E> probes this constructor with itself, and
        // req::declares alone derives a class from the probed type in the
        // middle of its own constraint check, a cycle; core/family.h)
        template<class B>
        requires sgcl::detail::ListsFamilies<B> && req::declares<B, sgcl::family::bytes>
        message(const string& subject, const B& data) noexcept(noexcept(slice<const byte>(data)))
        : subject(subject), data(slice<const byte>(data)) {
        }

        // An expected of such an object, passed whole (message(s,
        // io::read_file(p))), is taken as its value: kept as the object is;
        // without a value, bad_expected_access<E> with the error's message, as
        // message(s, *e) throws (DESIGN 1079)
        template<class B, class E>
        requires sgcl::detail::ListsFamilies<B> && req::declares<B, sgcl::family::bytes>
        message(const string& subject, const expected<B, E>& data)
        : message(subject, data.value()) {
        }

        // Bytes from anywhere else (a std::vector, a std::array, a buffer
        // on the stack): copied once, into a byte buffer of its size class
        // (up to about 1.55 times the bytes below 32 752 bytes, twice from there to
        // 128 KiB, the bytes and a 64 KiB granule above)
        SGCL_API message(const string& subject, span<const byte> data) noexcept;

        // Text from anywhere else (a literal, a std::string, a view): its
        // bytes copied once, into a byte buffer as a span's
        SGCL_API message(const string& subject, string_view data) noexcept;

        message(const string& subject, std::nullptr_t) = delete;   // no payload: not a null C string

        // The payload as text: the string itself when the payload is the
        // whole of one (a message received, a string published), a copy
        // otherwise
        SGCL_API string text() const;

        // The first value of a header, its name compared without case; ""
        // for none
        SGCL_API string header(string_view name) const;

        friend bool operator==(const message&, const message&) noexcept = default;
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::nats::message) == 80);
    static_assert(alignof(sgcl::net::nats::message) == 8);
}
#endif
// ABI layout end
