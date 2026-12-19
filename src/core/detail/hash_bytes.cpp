//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/core/detail/hash_bytes.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/detail/hash_bytes.h>

#include <cstdint>
#include <cstdlib>
#include <random>

namespace sgcl::inline v1::detail {
    HashKey make_hash_key() noexcept {
        uint64_t seed = 0;
        if (const char* s = std::getenv("SGCL_HASH_SEED"); s && *s) {
            seed = std::strtoull(s, nullptr, 0);
        } else {
            try {
                std::random_device device;
                seed = (uint64_t(device()) << 32) ^ device();
            } catch (...) {   // no source of entropy: the address of the key at least differs between runs
                seed = uint64_t(reinterpret_cast<uintptr_t>(&make_hash_key)) ^ uint64_t(std::rand());
            }
        }
        HashKey key;
        for (auto& k : key.k) {
            k = hash_key_step(seed);
        }
        return key;
    }
}
