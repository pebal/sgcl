// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py): G7 (information, package 1506; RULES 5 "The group
// rules", DESIGN 1267's class "integer wrap"): a sum or a product of sizes with an operand from input, compared after
// the arithmetic, where it may wrap; none where the operand was compared alone before, where the sum is wider than
// its operands, where the sizes come from no input, and inside the overflow helpers. Each line with an "expect:"
// comment says what the lint must find on it; a line without one must give nothing.
#include <cstddef>
#include <cstdint>

namespace sgcl::encoding::fixture_wrap {
    uint64_t read_u64(const unsigned char* p) noexcept;
    uint32_t read_be32(const unsigned char* p) noexcept;
    bool fits(uint64_t a, uint64_t b, uint64_t limit) noexcept;

    bool fits_sum(const unsigned char* p, uint64_t offset, uint64_t size) {
        uint64_t length = read_u64(p);
        return offset + length <= size;  // expect: G7: a 64-bit length from input in a sum compared after it
    }
    bool fits_checked(const unsigned char* p, uint64_t offset, uint64_t size) {
        uint64_t length = read_u64(p);
        if (length > size) return false;
        return offset + length <= size;  // expect: none: the length compared alone before
    }
    bool fits_wide(const unsigned char* p, uint64_t offset, uint64_t size) {
        uint32_t length = read_be32(p);
        return uint64_t(length) + uint32_t(offset) <= size;  // expect: none: a 64-bit sum of 32-bit operands
    }
    bool fits_product(const unsigned char* p, uint64_t limit) {
        uint64_t count = read_u64(p);
        uint64_t total = count * 16;
        return total < limit;  // expect: G7: a product from input through a local
    }
    bool fits_bytes(const unsigned char* p, size_t size) {
        size_t n = size_t(p[0]) << 56 | size_t(p[1]);
        return n + 4 > size;  // expect: G7: a value built from the buffer's bytes
    }
    bool fits_plain(uint64_t a, uint64_t b, uint64_t size) {
        return a + b <= size;  // expect: none: neither operand comes from input
    }
    bool fits_helper(const unsigned char* p, uint64_t offset, uint64_t size) {
        uint64_t length = read_u64(p);
        return fits(offset, length, size);
    }
    bool fits_grown(const unsigned char* p, uint64_t size) {
        uint64_t total = 0;
        total += read_u64(p);
        total += read_u64(p + 8);
        return total <= size;  // expect: G7: a sum grown by += from input
    }
}
