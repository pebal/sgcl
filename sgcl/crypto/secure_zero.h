//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>

#include <atomic>
#include <cstddef>
#include <cstring>

namespace sgcl::inline v1::crypto {
    namespace detail {
        // Zeros written over n bytes at p that the compiler may not remove.
        // A memset of memory nobody reads afterwards is a dead store, and
        // compilers drop it (the object is about to die, the buffer to be
        // freed); here the memset is followed by an empty asm that takes
        // the pointer and clobbers memory, so the compiler must assume the
        // zeros are read, which is what BoringSSL's OPENSSL_cleanse and
        // glibc's explicit_bzero do. Elsewhere the bytes go out one by one
        // through a volatile pointer.
        inline void secure_zero(void* p, size_t n) noexcept {
            if (n == 0) {
                return;
            }
#if defined(__GNUC__) || defined(__clang__)
            std::memset(p, 0, n);
            __asm__ __volatile__("" : : "r"(p) : "memory");
#else
            volatile unsigned char* v = static_cast<volatile unsigned char*>(p);
            for (size_t i = 0; i < n; ++i) {
                v[i] = 0;
            }
#endif
        }

        // Bytes of the stack just below the caller's frame zeroed: where the
        // frames of the functions the caller has just called lay, and in them
        // what those functions kept in memory or spilled there and did not
        // wipe (a digest's message schedule, a key setup's scratch words).
        // Called once after the calls that leave a secret there (an HMAC's
        // key blocks, the bitsliced AES key setup), never per block: Bytes
        // must cover the deepest of their frames below the caller.
        template<size_t Bytes>
        SGCL_NOINLINE void secure_zero_stack() noexcept {
            unsigned char below[Bytes];
            secure_zero(below, sizeof below);
        }

        // An object's bytes zeroed, the object itself left to its
        // destructor (a trivially destructible state: lanes, a buffer)
        template<class T>
        SGCL_INLINE_HOT void secure_zero_object(T& object) noexcept {
            secure_zero(static_cast<void*>(&object), sizeof(T));
        }

        // The memory of a SmallVector that holds a secret
        // (core/detail/small_vector.h; secret_bytes): plain memory from
        // ::operator new, never managed; every block zeroed before it goes
        // back, the one a growth leaves too, and every byte the vector lets
        // go of without freeing (a truncation, a move's source, the inline
        // bytes a growth leaves, the destructor's) zeroed by wipe. `probe`,
        // when a test sets it, is shown every block as it goes, zeroed and
        // not yet freed, on the thread that lets it go (a sweep's too): an
        // atomic read and written relaxed, as the scheduler's test hooks are
        // (src/async/scheduler_hooks.h; DESIGN 1126), its relaxed load the
        // plain load it was before (one ldr on arm64, one mov on x86-64).
        struct WipingPolicy {
            SGCL_API static constinit std::atomic<void (*)(const void* block, size_t n) noexcept> probe;

            SGCL_INLINE_HOT static void* allocate(size_t bytes) noexcept {
                return ::operator new(bytes);
            }

            SGCL_INLINE_HOT static void deallocate(void* p, size_t bytes) noexcept {
                secure_zero(p, bytes);
                if (const auto shown = probe.load(std::memory_order_relaxed)) {
                    shown(p, bytes);
                }
                ::operator delete(p, bytes);
            }

            SGCL_INLINE_HOT static void wipe(void* p, size_t bytes) noexcept {
                secure_zero(p, bytes);
            }
        };
    }

    // Zeros over the bytes of a buffer that held a secret — a key, a
    // password, what a key derivation gave — that the compiler cannot drop
    // as a store nobody reads. The types of the module that hold a secret
    // do it themselves in their destructors; this is for the program's own
    // buffers: a stack array, a vector<byte>, a std::array.
    SGCL_INLINE_HOT void secure_zero(span<byte> bytes) noexcept {
        detail::secure_zero(bytes.data(), bytes.size());
    }
}
