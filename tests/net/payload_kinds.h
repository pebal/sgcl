//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// Every kind of payload a program gives the sending functions of amqp, nats
// and mqtt (DESIGN 1037): the members of family::bytes (a string, a piece of
// one, a vector<byte>, a dynamic_array<byte>, a slice<const byte>, a class of
// the program), a span, the texts without an owner (a literal, a std::string,
// a std::string_view with an embedded NUL), and the boundaries (empty, one
// byte). each_payload calls f(label, payload, bytes) with each, `bytes` the
// payload's bytes as a std::string, from which the test's expectations come.
//
//     sgcl_test::each_payload([&](const char* what, const auto& p, const std::string& want) {
//         ASSERT_TRUE(nc.publish("s", p)) << what;
//         EXPECT_EQ(received_bytes(), want) << what;
//     });
#pragma once

#include <sgcl/core/dynamic_array.h>
#include <sgcl/core/family.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <tests/common/memory_meter.h>

#include <array>
#include <cstring>
#include <string>
#include <string_view>

namespace sgcl_test {
    // a class of the program that declares family::bytes, an as_slice() of its own
    struct PayloadBlob {
        using families = sgcl::families<sgcl::family::bytes>;
        sgcl::vector<sgcl::byte> bytes;
        sgcl::span<const sgcl::byte> as_span() const noexcept { return bytes.as_span(); }
        sgcl::slice<const sgcl::byte> as_slice() const noexcept { return bytes.as_slice(); }
    };

    // a class of the program that declares family::bytes with as_span()
    // alone, its bytes inline (no owner): slice<const byte> of it is a copy
    template<size_t N>
    struct PayloadSpanOnly {
        using families = sgcl::families<sgcl::family::bytes>;
        std::array<sgcl::byte, N> bytes{};
        sgcl::span<const sgcl::byte> as_span() const noexcept { return sgcl::span<const sgcl::byte>(bytes.data(), N); }
    };

    // The managed bytes a synchronous call allocates on this thread (Debug
    // builds count them; 0 elsewhere): a member without a slice of its own
    // lent to the frame adds none of its size
    template<class F>
    size_t managed_bytes_of(F&& f) {
        memory_meter m;
        f();
        m.stop();
        return m.managed().allocated_bytes;
    }

    inline sgcl::vector<sgcl::byte> payload_bytes(std::string_view s) {
        sgcl::vector<sgcl::byte> v;
        v.resize(s.size());
        if (!s.empty()) {
            std::memcpy(v.data(), s.data(), s.size());
        }
        return v;
    }

    inline std::string payload_chars(const sgcl::slice<const sgcl::byte>& b) {
        return std::string(reinterpret_cast<const char*>(b.data()), b.size());
    }

    template<class F>
    void each_payload(F&& f) {
        const sgcl::string s("a string payload");
        f("string", s, std::string("a string payload"));
        const sgcl::string whole("[a piece of a string]");
        f("string_slice", whole.as_slice(3, 5), std::string("piece"));
        const sgcl::vector<sgcl::byte> v = payload_bytes(std::string_view("\x00\x01\xFE\xFF vector", 11));
        f("vector<byte>", v, std::string("\x00\x01\xFE\xFF vector", 11));
        sgcl::dynamic_array<sgcl::byte> d(3);
        d[0] = sgcl::byte('d');
        d[1] = sgcl::byte(0);
        d[2] = sgcl::byte('a');
        f("dynamic_array<byte>", d, std::string("d\0a", 3));
        f("slice<const byte>", sgcl::slice<const sgcl::byte>(v.as_slice()).subslice(4, 7), std::string(" vector"));
        const PayloadBlob blob{payload_bytes("blob")};
        f("class of family::bytes", blob, std::string("blob"));
        const char raw[] = {'s', 'p', '\0', 'n'};
        f("span<const byte>", sgcl::span<const sgcl::byte>(reinterpret_cast<const sgcl::byte*>(raw), 4), std::string(raw, 4));
        f("literal", "a literal", std::string("a literal"));
        f("std::string", std::string("a std::string"), std::string("a std::string"));
        f("std::string_view with a NUL", std::string_view("nul\0inside", 10), std::string("nul\0inside", 10));
        f("empty", "", std::string());
        f("empty string", sgcl::string(), std::string());
        f("one byte", payload_bytes("1"), std::string("1"));
    }
}
