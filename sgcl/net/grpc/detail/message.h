//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/net/grpc/error.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/protobuf.h>

namespace sgcl::inline v1::net::grpc::detail {
    // A message of a call: a type described for protobuf (describe with the
    // numbers of its fields, as tools/sgcl_protoc.py writes them), or the
    // bytes of one as they are (vector<byte>: a proxy, a call made by name)
    template<class T>
    struct Message {
        static vector<byte> encode(const T& m) {
            return encoding::protobuf::encode(m);
        }

        static expected<T, error> decode(const slice<const byte>& b) {
            auto r = encoding::protobuf::decode<T>(b);
            if (!r) {
                return unexpected(error(code::internal, string::concat("a message that does not decode: ", r.error().message().as_string_view())));
            }
            return std::move(*r);
        }
    };

    template<>
    struct Message<vector<byte>> {
        static vector<byte> encode(const vector<byte>& m) {
            return m;
        }

        SGCL_API static expected<vector<byte>, error> decode(const slice<const byte>& b);
    };
}
