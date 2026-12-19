//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/net/http/detail/h2/hpack.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <src/net/http/detail/h2/hpack.h>

#include <cstdint>

namespace sgcl::inline v1::net::http::detail::h2 {
    const char* hpack_fault_text(HpackFault f) noexcept {
        switch (f) {
            case HpackFault::none: return "no fault";
            case HpackFault::truncated: return "HPACK: a representation cut off at the end of the block";
            case HpackFault::integer_overflow: return "HPACK: an integer past 2^32 - 1";
            case HpackFault::string_past_block: return "HPACK: a string past the end of the block";
            case HpackFault::huffman_padding: return "HPACK: Huffman padding longer than 7 bits or not all ones";
            case HpackFault::huffman_eos: return "HPACK: the EOS symbol inside a Huffman string";
            case HpackFault::index_zero: return "HPACK: index 0";
            case HpackFault::index_past_table: return "HPACK: an index past the tables";
            case HpackFault::table_size_past_limit: return "HPACK: a table size update past SETTINGS_HEADER_TABLE_SIZE";
            case HpackFault::table_size_misplaced: return "HPACK: a table size update after a field or a third one";
            case HpackFault::table_size_missing: return "HPACK: no table size update after SETTINGS lowered the table";
        }
        return "HPACK: a fault";
    }

    void Encoder::set_peer_max_table_size(uint32_t n) noexcept {
        const uint32_t size = n < _want ? n : _want;
        if (size > _table.capacity()) {
            _table.reset_capacity(size);
        }
        _pending_min = _pending ? (size < _pending_min ? size : _pending_min) : size;
        _pending = true;
        _pending_final = size;
        _table.set_limit(size);
    }
}
