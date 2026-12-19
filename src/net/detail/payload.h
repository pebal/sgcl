//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the payload of a message of
// nats, amqp and mqtt, a slice<const byte> with the object that keeps its
// bytes (DESIGN 1037, 1022)
#include <sgcl/core/aliases.h>
#include <sgcl/core/family.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>

#include <string_view>

namespace sgcl::inline v1::net::detail {
    // Bytes without an owner (a span), as a program gives them: copied
    // once, into a byte buffer of its size class (core's byte-array
    // classes: up to about 1.55 times the bytes below 32 752 bytes, twice from
    // 32 to 128 KiB, the bytes and one 64 KiB granule above; a string's
    // classes cost as much on average, 1.22 against 1.23 times the bytes
    // over 256 B to 1 MiB, DESIGN 1022); the empty slice for no bytes
    inline slice<const byte> payload_of(span<const byte> bytes) noexcept {
        return sgcl::detail::copy_into_slice(bytes);
    }

    // Text without an owner (a literal, a std::string, a view), as a
    // program gives it: its bytes, copied as a span's
    inline slice<const byte> payload_of(std::string_view text) noexcept {
        return sgcl::detail::copy_into_slice(span<const byte>(reinterpret_cast<const byte*>(text.data()), text.size()));
    }

    // A payload received (a PUBLISH's off the wire): a string of its own,
    // so that text() of the message gives that string back, no copy; the
    // empty slice for no bytes
    inline slice<const byte> payload_received(std::string_view text) noexcept {
        return text.empty() ? slice<const byte>() : slice<const byte>(string(text));
    }

    // The payload as text: the owner's own string when the payload is the
    // whole of one (a message received, a string published), a new string
    // of the bytes otherwise (a piece, a vector's bytes)
    inline string payload_text(const slice<const byte>& p) {
        return string(string_slice(p.owner(), reinterpret_cast<const char*>(p.data()), p.size()));
    }

    // A payload of the program kept past the call that brought it (the
    // broker's retained store and session queues): copied once into a
    // byte buffer of its size class (payload_of), so that what is kept
    // never holds a larger owner (a piece's object, a vector's room past
    // its bytes) nor changes with the program's object after the call
    inline slice<const byte> payload_kept(const slice<const byte>& p) noexcept {
        return sgcl::detail::copy_into_slice(p.as_span());
    }
}
