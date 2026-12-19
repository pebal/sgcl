//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/crypto/hash_id.h (DESIGN 570: the compiled library)
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/hash_id.h>
#include <sgcl/io/error.h>

namespace sgcl::inline v1::crypto::detail {
    async::task<expected<vector<byte>, io::error>> co_digest_file(hash_id id, string path) noexcept {
        // inside the task: an unknown id throws out of its co_await, not out of a noexcept call
        co_return co_await visit_hash(id, [&](auto t) {
            return co_digest_file<typename decltype(t)::type>(path);
        });
    }
}

namespace sgcl::inline v1::crypto {
    async::task<expected<vector<byte>, io::error>> async_digest_file(hash_id id, const string& path) noexcept {
        return detail::co_digest_file(id, path);
    }
}

namespace sgcl::inline v1::crypto {
    vector<byte> digest(hash_id id, span<const byte> data) {
        return detail::visit_hash(id, [&](auto t) {
            typename decltype(t)::type h;
            h.update(data);
            auto d = h.value();
            return vector<byte>(d.begin(), d.end());
        });
    }

    expected<vector<byte>, io::error> digest_file(hash_id id, string_view path) {
        return detail::visit_hash(id, [&](auto t) -> expected<vector<byte>, io::error> {
            auto d = decltype(t)::type::of_file(path);
            if (!d) {
                return io::detail::fail(d);
            }
            return vector<byte>(d->begin(), d->end());
        });
    }
}
