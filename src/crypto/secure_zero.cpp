//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/crypto/secure_zero.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/crypto/secure_zero.h>
#include <src/crypto/detail/owned_bytes.h>

#include <atomic>
#include <cstddef>

namespace sgcl::inline v1::crypto {
    namespace detail {
        constinit std::atomic<void (*)(const void* block, size_t n) noexcept> WipingPolicy::probe = {nullptr};
        constinit std::atomic<void (*)(const void* block, size_t n) noexcept> ZeroedBytes::probe = {nullptr};   // detail/owned_bytes.h
    }
}
