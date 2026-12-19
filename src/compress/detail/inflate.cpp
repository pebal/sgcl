//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/compress/detail/inflate.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/compress/detail/inflate.h>
#include <sgcl/compress/error.h>
#include <sgcl/core/detail/bytes.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace sgcl::inline v1::compress::detail {
    bool build_table(uint32_t* table, unsigned capacity, unsigned root, const uint8_t* lengths, unsigned count, CodeKind kind, bool wide) noexcept {
        unsigned bl_count[16] = {};
        for (unsigned i = 0; i < count; ++i) {
            ++bl_count[lengths[i]];
        }
        bl_count[0] = 0;
        int left = 1;
        unsigned used = 0;
        unsigned max_length = 0;
        for (unsigned len = 1; len <= 15; ++len) {
            left <<= 1;
            left -= int(bl_count[len]);
            if (left < 0) {
                return false;
            }
            used += bl_count[len];
            if (bl_count[len]) {
                max_length = len;
            }
        }
        unsigned root_size = 1u << root;
        if (used == 0) {
            std::fill(table, table + root_size, make_entry(1, EntryInvalid, 0, 0));
            return true;
        }
        if (left > 0 && !(used == 1 && max_length == 1)) {
            return false;
        }
        uint32_t next_code[16] = {};
        uint32_t code = 0;
        for (unsigned len = 1; len <= 15; ++len) {
            code = (code + bl_count[len - 1]) << 1;
            next_code[len] = code;
        }
        // an incomplete code of one symbol: the other half of the table is invalid
        std::fill(table, table + root_size, make_entry(1, EntryInvalid, 0, 0));
        // the longest code under each root prefix, which sizes its subtable
        uint8_t prefix_max[1u << MaxRootBits] = {};
        if (max_length > root) {
            uint32_t probe[16];
            std::memcpy(probe, next_code, sizeof(probe));
            for (unsigned s = 0; s < count; ++s) {
                unsigned len = lengths[s];
                if (len > root) {
                    uint32_t c = probe[len]++;
                    uint32_t prefix = reverse_bits(c >> (len - root), root);
                    prefix_max[prefix] = std::max<uint8_t>(prefix_max[prefix], uint8_t(len));
                }
            }
        }
        unsigned next_sub = root_size;
        uint16_t sub_start[1u << MaxRootBits];
        if (max_length > root) {
            for (unsigned p = 0; p < root_size; ++p) {
                if (prefix_max[p]) {
                    unsigned sub_bits = prefix_max[p] - root;
                    if (next_sub + (1u << sub_bits) > capacity) {
                        return false;
                    }
                    sub_start[p] = uint16_t(next_sub);
                    table[p] = make_entry(root, EntryLink, sub_bits, next_sub);
                    std::fill(table + next_sub, table + next_sub + (1u << sub_bits), make_entry(1, EntryInvalid, 0, 0));
                    next_sub += 1u << sub_bits;
                }
            }
        }
        for (unsigned s = 0; s < count; ++s) {
            unsigned len = lengths[s];
            if (!len) {
                continue;
            }
            uint32_t c = next_code[len]++;
            if (len <= root) {
                uint32_t r = reverse_bits(c, len);
                uint32_t e = symbol_entry(kind, s, len, wide);
                for (uint32_t i = r; i < root_size; i += 1u << len) {
                    table[i] = e;
                }
            } else {
                uint32_t prefix = reverse_bits(c >> (len - root), root);
                unsigned sub_bits = prefix_max[prefix] - root;
                unsigned rest = len - root;
                uint32_t r = reverse_bits(c & ((1u << rest) - 1), rest);
                uint32_t e = symbol_entry(kind, s, rest, wide);
                uint32_t* sub = table + sub_start[prefix];
                for (uint32_t i = r; i < (1u << sub_bits); i += 1u << rest) {
                    sub[i] = e;
                }
            }
        }
        return true;
    }

    FixedTables::FixedTables(bool wide) noexcept {
        uint8_t lengths[288];
        for (unsigned i = 0; i < 144; ++i) lengths[i] = 8;
        for (unsigned i = 144; i < 256; ++i) lengths[i] = 9;
        for (unsigned i = 256; i < 280; ++i) lengths[i] = 7;
        for (unsigned i = 280; i < 288; ++i) lengths[i] = 8;
        build_table(litlen, LitLenTableSize, LitLenRootBits, lengths, 288, CodeKind::litlen, wide);
        // 32 codes of five bits, 30 and 31 valid in Deflate64's data only
        uint8_t d[32];
        std::fill(d, d + 32, uint8_t(5));
        build_table(dist, DistTableSize, DistRootBits, d, 32, CodeKind::distance, wide);
    }
}

namespace sgcl::inline v1::compress::detail {
    void grow_window(std::vector<uint8_t>& w, size_t pos, size_t need, size_t most) noexcept {
        const size_t room = w.size() - WindowSlack;
        std::vector<uint8_t> g(std::min(most, std::max(2 * room, need)) + WindowSlack);
        sgcl::detail::copy_bytes(g.data(), w.data(), pos);
        w.swap(g);
    }

    void InflateState::reset() noexcept {
        bits = 0;
        count = 0;
        stage = InflateStage::header;
        final_block = false;
        fixed = false;
        stored_left = 0;
        copy_length = 0;
        copy_distance = 0;
        error = errc::corrupt;
        error_text = nullptr;
    }
}
