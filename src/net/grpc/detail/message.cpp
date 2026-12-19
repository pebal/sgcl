//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/grpc/detail/message.h (DESIGN 570, 572: the raw bytes'
// message, an explicit specialization, is ordinary code)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/vector.h>
#include <sgcl/net/grpc/detail/message.h>
#include <sgcl/net/grpc/error.h>

namespace sgcl::inline v1::net::grpc::detail {
    auto Message<vector<byte>>::decode(const slice<const byte>& b) -> expected<vector<byte>, error> {
        vector<byte> v(b.size());
        if (!b.empty()) {
            sgcl::detail::copy_bytes(v.data(), b.data(), b.size());
        }
        return v;
    }
}
