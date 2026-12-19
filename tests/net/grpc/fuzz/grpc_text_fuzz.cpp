//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The text of net::grpc's fields on any bytes: grpc-message's percent
// encoding (detail::encode_message, decode_message) and the base64 of -bin
// metadata (detail::decode_binary, metadata's add_binary and binary). What
// must hold: any text encoded is printable ASCII and decodes back to itself;
// decoding never lengthens a text; a -bin value of any bytes reads back as
// those bytes; a status read from a trailer of the input's fields is an
// error or OK, never anything else.
#include <sgcl/net/grpc.h>
#include <src/net/grpc/channel_state.h>

#include <cstdint>
#include <string>
#include <string_view>

namespace {
    using namespace sgcl;
    namespace gd = sgcl::net::grpc::detail;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    const std::string_view s(reinterpret_cast<const char*>(data), size);   // libFuzzer's bytes, read where they lie

    auto encoded = gd::encode_message(s);
    for (char c : encoded.as_string_view()) {
        check(uint8_t(c) >= 0x20 && uint8_t(c) <= 0x7e);
    }
    auto back = gd::decode_message(encoded.as_string_view());
    check(back.as_string_view() == s);
    auto decoded = gd::decode_message(s);
    check(decoded.size() <= s.size());

    if (auto b = gd::decode_binary(s)) {
        check(b->size() <= s.size());
    }
    net::grpc::metadata m;
    m.add_binary("x-bin", span<const byte>(reinterpret_cast<const byte*>(data), size));
    auto raw = m.binary("x-bin");
    check(raw && raw->size() == size);
    for (size_t i = 0; i < size; ++i) {
        check(uint8_t((*raw)[i]) == data[i]);
    }

    // a trailer of the input split at its first NUL: the status's value and the message's
    const size_t nul = s.find('\0');
    net::http::headers t;
    t.set("grpc-status", string(s.substr(0, nul)));
    if (nul != std::string_view::npos) {
        t.set("grpc-message", string(s.substr(nul + 1)));
    }
    auto st = gd::status_of(t);
    if (!st) {
        int c = int(st.error().code());
        check(c >= 1 && c <= 16);
    }
    return 0;
}
