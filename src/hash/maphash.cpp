//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/hash/maphash.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/hash/detail/wide.h>
#include <sgcl/hash/detail/xxh3.h>
#include <sgcl/hash/maphash.h>
#include <sgcl/core/detail/hash_bytes.h>   // hash_key: the process key the seed is drawn from

#include <atomic>

namespace sgcl::inline v1::hash {
    namespace detail {
        constinit std::atomic<const MaphashSeed*> maphash_process_seed{nullptr};

        const MaphashSeed& maphash_seed_slow() noexcept {
            static const MaphashSeed process = [] {
                const auto& key = sgcl::detail::hash_key();
                MaphashSeed s;
                s.seed = fold_product(key.k[1] ^ 0x243F6A8885A308D3ull, key.k[3] ^ 0x13198A2E03707344ull);
                xxh3_derive_secret(s.secret, s.seed);
                return s;
            }();
            maphash_process_seed.store(&process, std::memory_order_release);
            return process;
        }
    }
}
