//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The live-heap search itself (live_heap.h; DESIGN 1112), in every build: the
// positive and negative controls of the helper that eleven tests of the
// crypto programs rely on (net_secrets_freed.cpp, pkcs12.cpp), once and by
// name. A block of malloc holding a known pattern is found once; a vector's
// capacity past its size holding it is found (a sanitizer's container
// annotations poison those bytes, and a key left there is still held); after
// both are zeroed nothing is found, nor after they are freed. Under a
// sanitizer that replaces malloc the search reads a LiveHeapWindow's blocks,
// elsewhere it walks the malloc zones: the zone walk lists no block under the
// address sanitizer nor under the thread sanitizer, where this test failed
// by name before the window covered that build
#include <tests/crypto/live_heap.h>

#include <gtest/gtest.h>

#if defined(__APPLE__)

#include <sgcl/crypto/secure_zero.h>

#include <cstdlib>
#include <cstring>
#include <vector>

namespace {
    // the blocks' addresses kept where the compiler cannot drop the stores
    // into them (in Release it removed the copy into the vector's capacity,
    // which nothing of the program read before the block was freed)
    void* volatile kept_block = nullptr;
    void* volatile kept_vector = nullptr;
}

TEST(LiveHeap, SeesAKnownBlock) {
    crypto_test::LiveHeapWindow window;
    // a pattern no other block holds, on the stack (never in the heap)
    unsigned char pattern[32];
    for (size_t i = 0; i < sizeof pattern; ++i) {
        pattern[i] = static_cast<unsigned char>(0xC3 ^ (i * 53 + 17));
    }
    ASSERT_EQ(crypto_test::live_blocks_holding(pattern, sizeof pattern), 0u) << "the pattern in a block before the test made one";
    // a block of malloc, the pattern ending at its last byte
    auto* block = static_cast<unsigned char*>(std::malloc(64));
    ASSERT_NE(block, nullptr);
    kept_block = block;
    std::memset(block, 0x11, 64);
    std::memcpy(block + 64 - sizeof pattern, pattern, sizeof pattern);
    EXPECT_EQ(crypto_test::live_blocks_holding(pattern, sizeof pattern), 1u) << "a block in use holding the pattern not found";
    // a vector's capacity past its size: written while the size covered it,
    // then the size cut back (the capacity stays, one block throughout)
    std::vector<unsigned char> v;
    v.reserve(256);
    kept_vector = v.data();
    v.resize(200);
    std::memcpy(v.data() + 100, pattern, sizeof pattern);
    v.resize(8);
    ASSERT_EQ(v.capacity(), 256u);
    EXPECT_EQ(crypto_test::live_blocks_holding(pattern, sizeof pattern), 2u) << "a vector's capacity past its size holding the pattern not found";
    // zeroed: nothing found
    sgcl::crypto::detail::secure_zero(block, 64);
    v.resize(256);   // the new elements value-initialised: the capacity's bytes zeroed
    EXPECT_EQ(crypto_test::live_blocks_holding(pattern, sizeof pattern), 0u) << "zeroed blocks still found";
    // freed: nothing found
    kept_block = nullptr;
    kept_vector = nullptr;
    std::free(block);
    v = std::vector<unsigned char>();
    EXPECT_EQ(crypto_test::live_blocks_holding(pattern, sizeof pattern), 0u) << "freed blocks still found";
    sgcl::crypto::detail::secure_zero(pattern, sizeof pattern);
}

#endif
