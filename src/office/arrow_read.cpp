//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// Arrow IPC read (Apache Arrow's columnar format and IPC: the encapsulated
// message — 0xFFFFFFFF, the metadata's length, a FlatBuffer Message, the
// body —; Schema.fbs, Message.fbs and File.fbs as format descriptions).
// Every FlatBuffer is read through the checked reader (src/encoding/detail/
// flatbuffers.h), its tables counted against a budget of its size; then
// every buffer of a batch is held to the body and to what its column's
// length needs, and offsets are checked monotonic and inside their data
// before any value is read through them.
#include <sgcl/compress/error.h>
#include <sgcl/compress/limits.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/generator.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/sorted_map.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/detail/tables.h>
#include <sgcl/io/mapping.h>
#include <sgcl/io/reader.h>
#include <sgcl/office/arrow.h>
#include <sgcl/office/error.h>
#include <src/office/arrow_state.h>
#include <sgcl/compress/lz4.h>
#include <sgcl/compress/zstd.h>
#include <src/office/detail/arrow_simd.h>
#include <src/office/detail/package.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::office::detail {
    namespace {
        const char* const Units[] = {"s", "ms", "us", "ns"};
        const char* const IntervalUnits[] = {"year_month", "day_time", "month_day_nano"};

        // A refusal thrown up to the entry: plain words (an exception
        // object lies outside the managed heap, so no handle in it), the
        // error made where it is caught
        struct Fail {
            error::reason why;
            std::string where;
            std::string words;

            error made() const {
                return arrow_error(why, where, words);
            }
        };

        [[noreturn]] void fail(error::reason why, std::string_view where, std::string_view words) {
            throw Fail{why, std::string(where), std::string(words)};
        }

        bool checked_mul(uint64_t a, uint64_t b, uint64_t& out) noexcept {
            if (a && b > UINT64_MAX / a) {
                return false;
            }
            out = a * b;
            return true;
        }

        // A Field's type: its union's kind and its table's parameters
        void field_type(FbTable f, arrow_field& out) {
            uint8_t kind = f.scalar<uint8_t>(2, 0);
            FbTable t = f.table(3);
            switch (kind) {
                case 1: out.type = arrow_type::null; break;
                case 2: {
                    int32_t bits = t.scalar<int32_t>(0, 0);
                    bool is_signed = t.scalar<uint8_t>(1, 0) != 0;
                    switch (bits) {
                        case 8: out.type = is_signed ? arrow_type::int8 : arrow_type::uint8; break;
                        case 16: out.type = is_signed ? arrow_type::int16 : arrow_type::uint16; break;
                        case 32: out.type = is_signed ? arrow_type::int32 : arrow_type::uint32; break;
                        case 64: out.type = is_signed ? arrow_type::int64 : arrow_type::uint64; break;
                        default: fail(error::reason::corrupt, "schema", "an int of " + std::to_string(bits) + " bits");
                    }
                    break;
                }
                case 3: {
                    int16_t p = t.scalar<int16_t>(0, 0);
                    out.type = p == 0 ? arrow_type::float16 : p == 1 ? arrow_type::float32 : p == 2 ? arrow_type::float64 : arrow_type::null;
                    if (p < 0 || p > 2) fail(error::reason::corrupt, "schema", "a floating point of no precision");
                    break;
                }
                case 4: out.type = arrow_type::binary; break;
                case 5: out.type = arrow_type::utf8; break;
                case 6: out.type = arrow_type::boolean; break;
                case 7: {
                    out.precision = t.scalar<int32_t>(0, 0);
                    out.scale = t.scalar<int32_t>(1, 0);
                    int32_t bits = t.scalar<int32_t>(2, 128);
                    if (bits == 128) out.type = arrow_type::decimal128;
                    else if (bits == 256) out.type = arrow_type::decimal256;
                    else fail(error::reason::unsupported, "schema", "a decimal of " + std::to_string(bits) + " bits");
                    break;
                }
                case 8: {
                    int16_t unit = t.scalar<int16_t>(0, 1);
                    out.type = unit == 0 ? arrow_type::date32 : arrow_type::date64;
                    out.unit = string(unit == 0 ? "d" : "ms");
                    break;
                }
                case 9: {
                    int16_t unit = t.scalar<int16_t>(0, 1);
                    int32_t bits = t.scalar<int32_t>(1, 32);
                    if (unit < 0 || unit > 3 || (bits != 32 && bits != 64)) fail(error::reason::corrupt, "schema", "a time of no unit or width");
                    out.type = bits == 32 ? arrow_type::time32 : arrow_type::time64;
                    out.unit = string(Units[unit]);
                    break;
                }
                case 10: {
                    int16_t unit = t.scalar<int16_t>(0, 0);
                    if (unit < 0 || unit > 3) fail(error::reason::corrupt, "schema", "a timestamp of no unit");
                    out.type = arrow_type::timestamp;
                    out.unit = string(Units[unit]);
                    std::string_view tz;
                    if (t.string(1, tz)) out.timezone = string(tz);
                    break;
                }
                case 11: {
                    int16_t unit = t.scalar<int16_t>(0, 0);
                    if (unit < 0 || unit > 2) fail(error::reason::corrupt, "schema", "an interval of no unit");
                    out.type = arrow_type::interval;
                    out.unit = string(IntervalUnits[unit]);
                    break;
                }
                case 12: out.type = arrow_type::list; break;
                case 13: out.type = arrow_type::struct_; break;
                case 14: {
                    out.type = t.scalar<int16_t>(0, 0) == 1 ? arrow_type::dense_union : arrow_type::sparse_union;
                    FbVector ids = t.vector(1, 4);
                    for (uint32_t i = 0; ids && i < ids.size(); ++i) {
                        out.type_ids.push_back(ids.scalar<int32_t>(i));
                    }
                    break;
                }
                case 15: {
                    out.type = arrow_type::fixed_size_binary;
                    out.byte_width = t.scalar<int32_t>(0, 0);
                    if (out.byte_width < 0) fail(error::reason::corrupt, "schema", "a negative byte width");
                    break;
                }
                case 16: {
                    out.type = arrow_type::fixed_size_list;
                    out.list_size = t.scalar<int32_t>(0, 0);
                    if (out.list_size < 0) fail(error::reason::corrupt, "schema", "a negative list size");
                    break;
                }
                case 17: {
                    out.type = arrow_type::map;
                    out.keys_sorted = t.scalar<uint8_t>(0, 0) != 0;
                    break;
                }
                case 18: {
                    int16_t unit = t.scalar<int16_t>(0, 1);
                    if (unit < 0 || unit > 3) fail(error::reason::corrupt, "schema", "a duration of no unit");
                    out.type = arrow_type::duration;
                    out.unit = string(Units[unit]);
                    break;
                }
                case 19: out.type = arrow_type::large_binary; break;
                case 20: out.type = arrow_type::large_utf8; break;
                case 21: out.type = arrow_type::large_list; break;
                case 22: out.type = arrow_type::run_end_encoded; break;
                case 23: out.type = arrow_type::binary_view; break;
                case 24: out.type = arrow_type::utf8_view; break;
                case 25: out.type = arrow_type::list_view; break;
                case 26: out.type = arrow_type::large_list_view; break;
                default: fail(error::reason::unsupported, "schema", "a type the format does not have (" + std::to_string(kind) + ")");
            }
        }

        void key_values(FbVector kv, sorted_map<string, string>& out) {
            for (uint32_t i = 0; kv && i < kv.size(); ++i) {
                FbTable e = kv.table(i);
                std::string_view k, v;
                if (e && e.string(0, k)) {
                    e.string(1, v);
                    out.insert_or_assign(string(k), string(v));
                }
            }
        }

        // How many children a type has in the schema, and must have
        bool children_ok(const arrow_field& f) noexcept {
            size_t n = f.children.size();
            switch (f.type) {
                case arrow_type::list: case arrow_type::large_list: case arrow_type::fixed_size_list: case arrow_type::list_view:
                case arrow_type::large_list_view: return n == 1;
                case arrow_type::map: return n == 1 && f.children[0].type == arrow_type::struct_ && f.children[0].children.size() == 2;
                case arrow_type::run_end_encoded: return n == 2;
                case arrow_type::struct_: case arrow_type::dense_union: case arrow_type::sparse_union: return f.type == arrow_type::struct_ || n <= 127;
                default: return n == 0 || f.dictionary;
            }
        }

        bool is_union(const arrow_field& f) noexcept {
            return !f.dictionary && (f.type == arrow_type::sparse_union || f.type == arrow_type::dense_union);
        }

        // Every union field's map of ids to branches (ArrowUnionMap) past
        // UnionScanBranches branches, the fields of record batches and of
        // dictionaries alike (a dictionary-encoded field's children are its
        // dictionary_values copy's): a union of ids 0, 1, ... its limit
        // alone, another its ids' pairs sorted. Called only for a schema
        // that has such a union
        void union_maps(SchemaData& out) {
            // Pre-order, siblings first to last, as a batch's walk meets the
            // fields (arrow_load_batch, its place hint): the fields of one
            // vector come by address, so a schema's unions are mostly made in
            // order and their sort below is a check of the order. The maps
            // and pairs are gathered in plain memory freed on return, the
            // schema's vectors made once at their size (package 1313, fix
            // round 1: a schema of thousands of small unions read as fast as
            // before the maps)
            std::vector<const arrow_field*> walk;
            std::vector<ArrowUnionMap> unions;
            std::vector<ArrowUnionId> union_ids;
            walk.reserve(out.fields.size() + out.dictionary_values.size());
            for (size_t i = out.dictionary_values.size(); i-- > 0;) walk.push_back(&out.dictionary_values[i]);
            for (size_t i = out.fields.size(); i-- > 0;) walk.push_back(&out.fields[i]);
            while (!walk.empty()) {
                const arrow_field& f = *walk.back();
                walk.pop_back();
                if (f.dictionary) {
                    continue;
                }
                for (size_t i = f.children.size(); i-- > 0;) {
                    const arrow_field& c = f.children[i];
                    if (!c.children.empty()) {
                        walk.push_back(&c);   // a leaf leads nowhere; a union of no children, left unmapped, names no branch either
                    }
                }
                if (!is_union(f) || arrow_union_limit(f) <= UnionScanBranches) {
                    continue;   // a narrow union's rows scan its ids
                }
                ArrowUnionMap m;
                m.field = &f;
                const size_t ids = f.type_ids.size();
                const size_t children = f.children.size();   // 127 at most (children_ok)
                if (children > 127) {
                    fail(error::reason::corrupt, "schema", "a union of more than 127 children");   // children_ok refused it
                }
                m.limit = uint8_t(ids == 0 ? children : std::min(ids, children));
                const int32_t* given = f.type_ids.data();   // read once, a block of the field's own
                m.identity = true;
                for (uint32_t j = 0; ids && j < m.limit && m.identity; ++j) {
                    m.identity = given[j] == int32_t(j);
                }
                if (!m.identity) {
                    // the union's (id, place) pairs sorted, the last place
                    // of an id kept, as a scan of the ids from the first
                    // took it: O(k log k), k the ids below the limit
                    uint64_t got[127];   // (id + 128) << 32 | place: by id, then place; trivial, never filled
                    size_t k = 0;
                    for (uint32_t j = 0; j < m.limit; ++j) {
                        const int32_t id = given[j];
                        if (id >= -128 && id <= 127) {
                            got[k++] = uint64_t(id + 128) << 32 | j;
                        }
                    }
                    if (k <= 16) {
                        for (size_t i = 1; i < k; ++i) {   // a few: insertion, inline
                            const uint64_t x = got[i];
                            size_t j = i;
                            for (; j > 0 && got[j - 1] > x; --j) got[j] = got[j - 1];
                            got[j] = x;
                        }
                    } else {
                        std::sort(got, got + k);
                    }
                    m.from = uint32_t(union_ids.size());
                    for (size_t i = 0; i < k; ++i) {
                        if (i + 1 == k || got[i + 1] >> 32 != got[i] >> 32) {
                            union_ids.push_back({int8_t(int32_t(got[i] >> 32) - 128), uint8_t(got[i])});
                        }
                    }
                    m.count = uint8_t(union_ids.size() - m.from);
                }
                unions.push_back(m);
            }
            auto by_address = [](const ArrowUnionMap& x, const ArrowUnionMap& y) { return std::less<const arrow_field*>()(x.field, y.field); };
            if (!std::is_sorted(unions.begin(), unions.end(), by_address)) {
                std::sort(unions.begin(), unions.end(), by_address);
            }
            out.unions.assign(unions.begin(), unions.end());
            out.union_ids.assign(union_ids.begin(), union_ids.end());
        }
    }

    error arrow_error(error::reason why, std::string_view where, std::string_view words) {
        return make_error(why, where, {}, words);
    }

    uint32_t arrow_width(const arrow_field& f) noexcept {
        // a dictionary's column holds its indices: the index type's width, a
        // type with neither a byte width nor a unit of its own
        const bool indices = f.dictionary;
        switch (indices ? f.index_type : f.type) {
            case arrow_type::int8: case arrow_type::uint8: return 1;
            case arrow_type::int16: case arrow_type::uint16: case arrow_type::float16: return 2;
            case arrow_type::int32: case arrow_type::uint32: case arrow_type::float32: case arrow_type::date32: case arrow_type::time32: return 4;
            case arrow_type::int64: case arrow_type::uint64: case arrow_type::float64: case arrow_type::date64: case arrow_type::time64:
            case arrow_type::timestamp: case arrow_type::duration: return 8;
            case arrow_type::decimal128: return 16;
            case arrow_type::decimal256: return 32;
            case arrow_type::fixed_size_binary: return indices ? 0 : uint32_t(f.byte_width);
            case arrow_type::interval: return indices ? 16 : f.unit == "year_month" ? 4 : f.unit == "day_time" ? 8 : 16;
            default: return 0;
        }
    }

    expected<void, error> arrow_schema(FbTable schema, uint32_t max_depth, SchemaData& out) {
        try {
            if (!schema) {
                fail(error::reason::corrupt, "schema", "no schema table");
            }
            if (schema.scalar<int16_t>(0, 0) != 0) {
                fail(error::reason::unsupported, "schema", "a big-endian schema");
            }
            key_values(schema.vector(2, 4), out.metadata);
            struct Item {
                FbTable table;
                arrow_field* field;
                uint32_t depth;
            };
            std::vector<Item> stack;
            FbVector fields = schema.vector(1, 4);
            out.fields = vector<arrow_field>(fields ? fields.size() : 0);
            for (uint32_t i = fields ? fields.size() : 0; i-- > 0;) {
                stack.push_back({fields.table(i), &out.fields[i], 1});
            }
            while (!stack.empty()) {
                Item it = stack.back();
                stack.pop_back();
                if (!it.table) {
                    fail(error::reason::corrupt, "schema", "a field that is no table");
                }
                if (it.depth > max_depth) {
                    fail(error::reason::limit_exceeded, "schema", "fields nested past arrow_read_options::max_depth");
                }
                arrow_field& f = *it.field;
                std::string_view name;
                if (it.table.string(0, name)) {
                    f.name = string(name);
                }
                f.nullable = it.table.scalar<uint8_t>(1, 0) != 0;
                field_type(it.table, f);
                FbTable dict = it.table.table(4);
                if (dict) {
                    f.dictionary = true;
                    FbTable index = dict.table(1);
                    int32_t bits = index ? index.scalar<int32_t>(0, 32) : 32;
                    bool is_signed = index ? index.scalar<uint8_t>(1, 1) != 0 : true;
                    switch (bits) {
                        case 8: f.index_type = is_signed ? arrow_type::int8 : arrow_type::uint8; break;
                        case 16: f.index_type = is_signed ? arrow_type::int16 : arrow_type::uint16; break;
                        case 32: f.index_type = is_signed ? arrow_type::int32 : arrow_type::uint32; break;
                        case 64: f.index_type = is_signed ? arrow_type::int64 : arrow_type::uint64; break;
                        default: fail(error::reason::corrupt, "schema", "a dictionary index of " + std::to_string(bits) + " bits");
                    }
                    out.dictionary_ids.push_back(dict.scalar<int64_t>(0, 0));
                    out.dictionary_fields.push_back(&f);
                }
                key_values(it.table.vector(6, 4), f.metadata);
                FbVector children = it.table.vector(5, 4);
                f.children = vector<arrow_field>(children ? children.size() : 0);
                for (uint32_t i = children ? children.size() : 0; i-- > 0;) {
                    stack.push_back({children.table(i), &f.children[i], it.depth + 1});
                }
            }
            if (schema.buffer()->failed) {
                fail(error::reason::corrupt, "schema", "a FlatBuffer that leaves its bytes");
            }
            // the fields' children as their types need them, and the dictionaries' value fields
            std::vector<const arrow_field*> check;
            for (const auto& f : out.fields) check.push_back(&f);
            bool wide_union = false;   // a union with a map (union_maps), its dictionary's value field's included
            while (!check.empty()) {
                const arrow_field* f = check.back();
                check.pop_back();
                if (!children_ok(*f)) {
                    fail(error::reason::corrupt, "schema", "a field of type " + std::to_string(int(f->type)) + " with " + std::to_string(f->children.size()) + " children");
                }
                wide_union = wide_union || ((f->type == arrow_type::sparse_union || f->type == arrow_type::dense_union) &&
                                            arrow_union_limit(*f) > UnionScanBranches);
                for (const auto& c : f->children) check.push_back(&c);
            }
            std::vector<int64_t> sorted(out.dictionary_ids.begin(), out.dictionary_ids.end());
            std::sort(sorted.begin(), sorted.end());
            if (std::adjacent_find(sorted.begin(), sorted.end()) != sorted.end()) {
                fail(error::reason::corrupt, "schema", "a dictionary id given twice");
            }
            out.dictionary_values = vector<arrow_field>(out.dictionary_fields.size());
            for (size_t i = 0; i < out.dictionary_fields.size(); ++i) {
                arrow_field v = *out.dictionary_fields[i];
                v.dictionary = false;
                out.dictionary_values[i] = v;
                out.id_index.emplace_back(out.dictionary_ids[i], uint32_t(i));
                out.field_index.emplace_back(out.dictionary_fields[i], uint32_t(i));
            }
            // looked up by binary search: an id of a message (input: no hash, pitfall 23), a node's field
            std::sort(out.id_index.begin(), out.id_index.end());
            std::sort(out.field_index.begin(), out.field_index.end(), [](const auto& x, const auto& y) { return std::less<const arrow_field*>()(x.first, y.first); });
            if (wide_union) {
                union_maps(out);
            }
        } catch (const Fail& f) {
            return unexpected<error>(f.made());
        }
        return {};
    }

    namespace {
    }

    // A node's buffers by its type: how many of the batch's buffers it takes
    uint32_t arrow_buffer_count(const arrow_field& f) noexcept {
            if (f.dictionary) {
                return 2;
            }
            switch (f.type) {
                case arrow_type::null: return 0;
                case arrow_type::utf8: case arrow_type::large_utf8: case arrow_type::binary: case arrow_type::large_binary:
                case arrow_type::list_view: case arrow_type::large_list_view: return 3;
                case arrow_type::list: case arrow_type::large_list: case arrow_type::map: case arrow_type::dense_union:
                case arrow_type::utf8_view: case arrow_type::binary_view: return 2;
                case arrow_type::fixed_size_list: case arrow_type::struct_: case arrow_type::sparse_union: return 1;
                case arrow_type::run_end_encoded: return 0;
                default: return 2;
            }
        }

    namespace {
        bool takes_children(const arrow_field& f) noexcept {
            return !f.dictionary;
        }

        // A buffer of the body: viewed, or decompressed into the batch's own
        // (body compression: the uncompressed length, int64, before the
        // codec's frame; -1 for bytes left as they are), its length taken
        // from what the message's decompressed buffers may still make (left)
        ArrowBuf take_buffer(FbVector buffers, uint32_t index, const uint8_t* body, uint64_t body_size, int8_t codec, const arrow_read_options& o, uint64_t& left,
                             uint64_t& stored, BatchData& out) {
            if (index >= buffers.size()) {
                fail(error::reason::corrupt, "batch", "fewer buffers than the columns take");
            }
            int64_t offset = buffers.member<int64_t>(index, 0);
            int64_t length = buffers.member<int64_t>(index, 8);
            if (offset < 0 || length < 0 || uint64_t(offset) > body_size || uint64_t(length) > body_size - uint64_t(offset)) {
                fail(error::reason::corrupt, "batch", "a buffer outside the body");
            }
            ArrowBuf b{body + offset, uint64_t(length)};
            if (codec < 0 || b.n == 0) {
                return b;
            }
            if (b.n < 8) {
                fail(error::reason::corrupt, "batch", "a compressed buffer shorter than its length");
            }
            int64_t full;
            std::memcpy(&full, b.p, 8);
            span<const byte> packed(reinterpret_cast<const byte*>(b.p + 8), b.n - 8);
            if (full == -1) {
                return ArrowBuf{b.p + 8, b.n - 8};
            }
            uint64_t ratio = codec == 0 ? 255 : 65536;   // what a frame of the codec can make of a byte, at most
            if (full < 0 || uint64_t(full) > o.max_body || uint64_t(full) / ratio > packed.size()) {
                fail(error::reason::limit_exceeded, "batch", "a buffer's declared length past max_body or what its bytes can make");
            }
            if (uint64_t(full) > left) {
                fail(error::reason::limit_exceeded, "batch", "a message's buffers decompressed past max_body or max_ratio times its bytes");
            }
            left -= uint64_t(full);
            compress::limits l;
            l.max_size = uint64_t(full);
            auto r = codec == 0 ? compress::lz4::decompress(packed, l) : codec == 1 ? compress::zstd::decompress(packed, l)
                                                                                   : expected<vector<byte>, compress::error>(unexpected<compress::error>(compress::error()));
            if (codec > 1) {
                fail(error::reason::unsupported, "batch", "a body compression the format does not have");
            }
            if (!r || r->size() != uint64_t(full)) {
                fail(error::reason::corrupt, "batch", r ? std::string("a buffer decompressed to another length than declared") : "a buffer's frame: " + std::string(r.error().message().as_string_view()));
            }
            stored += b.n;   // the stored bytes it replaces (its length field and frame)
            return detail::arrow_keep(out, std::move(*r));
        }

        template<class T>
        T at(const ArrowBuf& b, uint64_t i) noexcept {
            T v;
            std::memcpy(&v, b.p + i * sizeof(T), sizeof(T));
            return v;
        }

        uint64_t bits_bytes(uint64_t n) noexcept {
            return n / 8 + (n % 8 != 0);
        }

        bool bit(const ArrowBuf& b, uint64_t i) noexcept {
            return (b.p[i / 8] >> (i % 8)) & 1;
        }

        // Offsets of n + 1 entries of width w: inside their buffer, the
        // first 0 or more, the last within `limit` and not before the first
        // (when the batch is read); never decreasing (check_order, when the
        // column is first taken)
        template<class T>
        void check_offset_bounds(const ArrowBuf& b, uint64_t n, uint64_t limit, const char* what) {
            if (n == 0) {
                return;
            }
            uint64_t need;
            if (!checked_mul(n + 1, sizeof(T), need) || b.n < need) {
                fail(error::reason::corrupt, "batch", std::string(what) + ": offsets shorter than the column");
            }
            T first = at<T>(b, 0);
            if (first < 0) {
                fail(error::reason::corrupt, "batch", std::string(what) + ": a negative offset");
            }
            T last = at<T>(b, n);
            if (last < first || uint64_t(last) > limit) {
                fail(error::reason::corrupt, "batch", std::string(what) + ": an offset past its data");
            }
        }

        template<class T>
        void check_order(const ArrowBuf& b, uint64_t n, const char* what) {
            if (n && arrow_simd::first_descent<T>(b.p, n) < n) {
                fail(error::reason::corrupt, "batch", std::string(what) + ": offsets that decrease");
            }
        }

        void need_bytes(const ArrowBuf& b, uint64_t n, uint64_t width, const char* what) {
            uint64_t need;
            if (!checked_mul(n, width, need) || b.n < need) {
                fail(error::reason::corrupt, "batch", std::string(what) + " shorter than the column's length needs");
            }
        }

        int64_t index_value(const ArrowBuf& b, arrow_type t, uint64_t i) noexcept {
            switch (t) {
                case arrow_type::int8: return at<int8_t>(b, i);
                case arrow_type::uint8: return at<uint8_t>(b, i);
                case arrow_type::int16: return at<int16_t>(b, i);
                case arrow_type::uint16: return at<uint16_t>(b, i);
                case arrow_type::int32: return at<int32_t>(b, i);
                case arrow_type::uint32: return at<uint32_t>(b, i);
                case arrow_type::int64: return at<int64_t>(b, i);
                default: {
                    uint64_t v = at<uint64_t>(b, i);
                    return v > uint64_t(INT64_MAX) ? -1 : int64_t(v);
                }
            }
        }

        bool is_valid(const ArrowNode& n, uint64_t i) noexcept {
            return !n.validity.n || bit(n.validity, i);
        }

        // A node held to its type's layout, the sizes alone: its buffers as
        // long as its length needs, its children as long, its first and last
        // offsets inside their data, its dictionary there. O(1) a node:
        // every node when the batch is read
        void check_sizes(const BatchData& d, const ArrowNode& n) {
            const arrow_field& f = *n.field;
            if (n.nulls > n.length) {
                fail(error::reason::corrupt, "batch", "a null count past the column's length");
            }
            if (n.validity.n) {
                need_bytes(n.validity, bits_bytes(n.length), 1, "a validity bitmap");
            } else if (n.nulls && f.type != arrow_type::null && f.type != arrow_type::sparse_union && f.type != arrow_type::dense_union &&
                       f.type != arrow_type::run_end_encoded) {
                fail(error::reason::corrupt, "batch", "nulls counted and no validity bitmap");
            }
            auto child = [&](size_t k) -> const ArrowNode& { return d.nodes[n.children[k]]; };
            if (f.dictionary) {
                need_bytes(n.b1, n.length, arrow_width(f), "dictionary indices");
                if (!d.dictionary(n.dictionary)) {
                    fail(error::reason::corrupt, "batch", "a dictionary-encoded column before its dictionary");
                }
                return;
            }
            switch (f.type) {
                case arrow_type::boolean: need_bytes(n.b1, bits_bytes(n.length), 1, "a boolean column's bits"); break;
                case arrow_type::utf8: case arrow_type::binary: check_offset_bounds<int32_t>(n.b1, n.length, n.b2.n, "a string column"); break;
                case arrow_type::large_utf8: case arrow_type::large_binary: check_offset_bounds<int64_t>(n.b1, n.length, n.b2.n, "a string column"); break;
                case arrow_type::list: case arrow_type::map: check_offset_bounds<int32_t>(n.b1, n.length, child(0).length, "a list column"); break;
                case arrow_type::large_list: check_offset_bounds<int64_t>(n.b1, n.length, child(0).length, "a list column"); break;
                case arrow_type::list_view: case arrow_type::large_list_view: {
                    uint64_t w = f.type == arrow_type::list_view ? 4 : 8;
                    need_bytes(n.b1, n.length, w, "list view offsets");
                    need_bytes(n.b2, n.length, w, "list view sizes");
                    break;
                }
                case arrow_type::fixed_size_list: {
                    uint64_t need;
                    if (!checked_mul(n.length, uint64_t(f.list_size), need) || child(0).length < need) {
                        fail(error::reason::corrupt, "batch", "a fixed-size list's child shorter than its rows");
                    }
                    break;
                }
                case arrow_type::struct_:
                    for (size_t k = 0; k < n.children.size(); ++k) {
                        if (child(k).length < n.length) fail(error::reason::corrupt, "batch", "a struct's field shorter than the struct");
                    }
                    break;
                case arrow_type::sparse_union:
                case arrow_type::dense_union:
                    need_bytes(n.b1, n.length, 1, "a union's type ids");
                    if (f.type == arrow_type::dense_union) need_bytes(n.b2, n.length, 4, "a dense union's offsets");
                    break;
                case arrow_type::run_end_encoded: {
                    const ArrowNode& ends = child(0);
                    arrow_type t = ends.field->type;
                    if (t != arrow_type::int16 && t != arrow_type::int32 && t != arrow_type::int64) {
                        fail(error::reason::corrupt, "batch", "run ends that are no int16, int32 or int64");
                    }
                    if (child(1).length < ends.length) fail(error::reason::corrupt, "batch", "fewer run values than run ends");
                    break;
                }
                case arrow_type::utf8_view:
                case arrow_type::binary_view: need_bytes(n.b1, n.length, 16, "views"); break;
                case arrow_type::null: break;
                default: need_bytes(n.b1, n.length, arrow_width(f), "a column's values"); break;
            }
        }

        // A node's values held to its layout: offsets never decreasing (all
        // of them: arrow_read_options::validate_offsets; else each value's
        // are checked where it is read), dictionary indices inside the
        // dictionary, list views inside the child, a union's type ids and
        // offsets, run ends increasing and covering the column, views inside
        // their data. O(length): when the node's column is first taken
        void check_values(const BatchData& d, const ArrowNode& n) {
            const arrow_field& f = *n.field;
            auto child = [&](size_t k) -> const ArrowNode& { return d.nodes[n.children[k]]; };
            if (f.dictionary) {
                const BatchData& dict = *d.dictionary(n.dictionary);
                uint64_t size = dict.nodes.empty() ? 0 : dict.nodes[dict.roots[0]].length;
                if (f.index_type == arrow_type::int32 || f.index_type == arrow_type::int64) {
                    // four (two) at a time; a value outside looked at alone: a null slot's means nothing
                    bool wide = f.index_type == arrow_type::int64;
                    for (uint64_t i = 0; i < n.length; ++i) {
                        i = wide ? arrow_simd::first_outside<int64_t>(n.b1.p, i, n.length, size) : arrow_simd::first_outside<int32_t>(n.b1.p, i, n.length, size);
                        if (i < n.length && is_valid(n, i)) {
                            fail(error::reason::corrupt, "batch", "a dictionary index past the dictionary");
                        }
                    }
                } else {
                    for (uint64_t i = 0; i < n.length; ++i) {
                        if (is_valid(n, i)) {
                            int64_t v = index_value(n.b1, f.index_type, i);
                            if (v < 0 || uint64_t(v) >= size) {
                                fail(error::reason::corrupt, "batch", "a dictionary index past the dictionary");
                            }
                        }
                    }
                }
                return;
            }
            switch (f.type) {
                case arrow_type::utf8: case arrow_type::binary: case arrow_type::list: case arrow_type::map:
                    if (d.full_offsets) check_order<int32_t>(n.b1, n.length, f.type == arrow_type::list || f.type == arrow_type::map ? "a list column" : "a string column");
                    break;
                case arrow_type::large_utf8: case arrow_type::large_binary: case arrow_type::large_list:
                    if (d.full_offsets) check_order<int64_t>(n.b1, n.length, f.type == arrow_type::large_list ? "a list column" : "a string column");
                    break;
                case arrow_type::list_view: case arrow_type::large_list_view: {
                    uint64_t w = f.type == arrow_type::list_view ? 4 : 8;
                    uint64_t limit = child(0).length;
                    for (uint64_t i = 0; i < n.length; ++i) {
                        int64_t off = w == 4 ? at<int32_t>(n.b1, i) : at<int64_t>(n.b1, i);
                        int64_t size = w == 4 ? at<int32_t>(n.b2, i) : at<int64_t>(n.b2, i);
                        if (is_valid(n, i) && (off < 0 || size < 0 || uint64_t(off) > limit || uint64_t(size) > limit - uint64_t(off))) {
                            fail(error::reason::corrupt, "batch", "a list view past its child");
                        }
                    }
                    break;
                }
                case arrow_type::sparse_union:
                case arrow_type::dense_union: {
                    // a row's branch at once (K1: a scan of all the ids a row
                    // was rows x branches): a narrow union's by a scan of its 8
                    // ids at most; a wider one's ids 0, 1, ... are their
                    // branches, other ids by a table of 256 bytes over many
                    // rows, by a binary search of the pairs over a few (the
                    // table's fill a union of 4 rows would not pay)
                    const uint32_t limit = arrow_union_limit(f);
                    const ArrowUnionMap* m = limit > UnionScanBranches && d.schema ? d.schema->union_at(n.branches) : nullptr;
                    auto rows = [&](auto branch) {
                        for (uint64_t i = 0; i < n.length; ++i) {
                            const int64_t k = branch(int8_t(n.b1.p[i]));
                            if (k < 0) fail(error::reason::corrupt, "batch", "a union's type id of no branch");
                            uint64_t row = f.type == arrow_type::dense_union ? uint64_t(at<int32_t>(n.b2, i)) : i;
                            if ((f.type == arrow_type::dense_union && at<int32_t>(n.b2, i) < 0) || row >= child(size_t(k)).length) {
                                fail(error::reason::corrupt, "batch", "a union's value past its branch");
                            }
                        }
                    };
                    if (limit <= UnionScanBranches) {
                        rows([&f, limit](int8_t id) { return arrow_union_scan(f, limit, id); });
                    } else if (!m) {
                        rows([](int8_t) { return int64_t(-1); });
                    } else if (m->identity) {
                        rows([limit](int8_t id) { return uint8_t(id) < limit ? int64_t(id) : int64_t(-1); });
                    } else if (n.length > UnionTableRows) {
                        ArrowUnionTable t;
                        d.schema->branch_table(*m, t);
                        rows([&t](int8_t id) { return int64_t(t.branch[uint8_t(id) ^ 0x80]); });
                    } else {
                        const SchemaData& s = *d.schema;
                        rows([&s, m](int8_t id) { return s.branch_of(*m, id); });
                    }
                    break;
                }
                case arrow_type::run_end_encoded: {
                    const ArrowNode& ends = child(0);
                    arrow_type t = ends.field->type;
                    int64_t prev = 0;
                    for (uint64_t i = 0; i < ends.length; ++i) {
                        int64_t v = index_value(ends.b1, t, i);
                        if (v <= prev) fail(error::reason::corrupt, "batch", "run ends that do not increase");
                        prev = v;
                    }
                    if (n.length && uint64_t(prev) < n.length) fail(error::reason::corrupt, "batch", "runs shorter than the column");
                    break;
                }
                case arrow_type::utf8_view:
                case arrow_type::binary_view: {
                    for (uint64_t i = 0; i < n.length; ++i) {
                        int32_t len = at<int32_t>(n.b1, i * 4);
                        if (len < 0) fail(error::reason::corrupt, "batch", "a view of negative length");
                        if (len > 12) {
                            int32_t buf = at<int32_t>(n.b1, i * 4 + 2);
                            int32_t off = at<int32_t>(n.b1, i * 4 + 3);
                            if (buf < 0 || size_t(buf) >= n.variadic.size() || off < 0 || uint64_t(off) + uint64_t(len) > n.variadic[size_t(buf)].n) {
                                fail(error::reason::corrupt, "batch", "a view past its data buffer");
                            }
                        }
                    }
                    break;
                }
                default: break;
            }
        }

        // The nodes of a column: its root and the subtree after it (pre-order)
        std::pair<size_t, size_t> nodes_of(const BatchData& d, size_t column) noexcept {
            return {d.roots[column], column + 1 < d.roots.size() ? d.roots[column + 1] : d.nodes.size()};
        }
    }

    int64_t SchemaData::place_of_id(int64_t id) const noexcept {
        auto it = std::lower_bound(id_index.begin(), id_index.end(), std::pair<int64_t, uint32_t>(id, 0));
        return it != id_index.end() && it->first == id ? int64_t(it->second) : -1;
    }

    int32_t SchemaData::place_of_field(const arrow_field* f) const noexcept {
        auto it = std::lower_bound(field_index.begin(), field_index.end(), f, [](const std::pair<const arrow_field*, uint32_t>& x, const arrow_field* y) {
            return std::less<const arrow_field*>()(x.first, y);
        });
        return it != field_index.end() && it->first == f ? int32_t(it->second) : -1;
    }

    int32_t SchemaData::place_of_union(const arrow_field* f, int32_t hint) const noexcept {
        if (hint >= 0 && size_t(hint) < unions.size() && unions[size_t(hint)].field == f) {
            return hint;
        }
        auto it = std::lower_bound(unions.begin(), unions.end(), f, [](const ArrowUnionMap& x, const arrow_field* y) {
            return std::less<const arrow_field*>()(x.field, y);
        });
        return it != unions.end() && it->field == f ? int32_t(it - unions.begin()) : -1;
    }

    const ArrowUnionMap* SchemaData::union_at(int32_t place) const noexcept {
        return place < 0 || size_t(place) >= unions.size() ? nullptr : &unions[size_t(place)];
    }

    int64_t SchemaData::branch_of(const ArrowUnionMap& m, int8_t id) const noexcept {
        if (m.identity) {
            return uint8_t(id) < m.limit ? int64_t(id) : -1;
        }
        auto first = union_ids.begin() + m.from;
        auto last = first + m.count;
        auto it = std::lower_bound(first, last, id, [](const ArrowUnionId& x, int8_t y) { return x.id < y; });
        return it != last && it->id == id ? int64_t(it->branch) : -1;
    }

    int64_t SchemaData::branch_of(int32_t place, int8_t id) const noexcept {
        const ArrowUnionMap* m = union_at(place);
        return m ? branch_of(*m, id) : -1;
    }

    void SchemaData::branch_table(const ArrowUnionMap& m, ArrowUnionTable& t) const noexcept {
        std::memset(t.branch, -1, sizeof t.branch);
        for (uint32_t i = m.from; i < m.from + m.count; ++i) {
            t.branch[uint8_t(union_ids[i].id) ^ 0x80] = int8_t(union_ids[i].branch);
        }
    }

    optional<error> arrow_check_column(const BatchData& d, size_t column) {
        if (!d.checked || column >= d.roots.size() || d.checked[column].load(std::memory_order_acquire)) {
            return nullopt;   // a batch made here (no check owed), or checked
        }
        try {
            auto [from, to] = nodes_of(d, column);
            for (size_t k = from; k < to; ++k) {
                check_values(d, d.nodes[k]);
            }
        } catch (const Fail& f) {
            return f.made();
        }
        d.checked[column].store(1, std::memory_order_release);
        return nullopt;
    }

    bool arrow_offsets_ordered(const ArrowNode& n) noexcept {
        bool large = n.field->type == arrow_type::large_utf8 || n.field->type == arrow_type::large_binary;
        return !n.length || (large ? arrow_simd::first_descent<int64_t>(n.b1.p, n.length) : arrow_simd::first_descent<int32_t>(n.b1.p, n.length)) >= n.length;
    }

    optional<error> arrow_check_all(const BatchData& d) {
        for (size_t c = 0; c < d.roots.size(); ++c) {
            if (auto e = arrow_check_column(d, c)) {
                return e;
            }
        }
        return nullopt;
    }

    expected<void, error> arrow_load_batch(FbTable batch, const uint8_t* body, uint64_t body_size, const arrow_read_options& o, const SchemaData& schema,
                                           span<const arrow_field> columns, const tracked_ptr<const DictionarySet>& dictionaries, BatchData& out) {
        try {
            if (!batch) {
                fail(error::reason::corrupt, "batch", "no record batch table");
            }
            int64_t rows = batch.scalar<int64_t>(0, 0);
            if (rows < 0) {
                fail(error::reason::corrupt, "batch", "a negative row count");
            }
            out.rows = uint64_t(rows);
            FbVector nodes = batch.vector(1, 16);
            FbVector buffers = batch.vector(2, 16);
            FbTable compression = batch.table(3);
            FbVector variadic = batch.vector(4, 8);
            int8_t codec = compression ? compression.scalar<int8_t>(0, 0) : -1;
            if (compression && compression.scalar<int8_t>(1, 0) != 0) {
                fail(error::reason::unsupported, "batch", "a body compression of another method than its buffers'");
            }
            if (batch.buffer()->failed || (!nodes && !columns.empty()) || (!buffers && !columns.empty())) {
                fail(error::reason::corrupt, "batch", "a record batch's FlatBuffer that leaves its bytes");
            }
            out.dictionaries = dictionaries;
            // what the message's buffers may decompress to, all together: max_ratio times the message's
            // bytes (its metadata and body), 64 KiB at least, and max_body whatever the ratio (R5: a 1.5 KB
            // message made 32 MB); the lengths the buffers declare are added up first, so a message past
            // it is refused before anything is decompressed (office fix 3: max_ratio 2^15, a message's
            // first buffers were made before a later one was refused)
            uint64_t message = uint64_t(batch.buffer()->size()) + body_size;
            uint64_t left = message > (UINT64_MAX >> 1) / std::max<uint64_t>(o.max_ratio, 1) ? UINT64_MAX : std::max<uint64_t>(uint64_t(64) << 10, message * o.max_ratio);
            left = std::min(left, o.max_body);
            const uint64_t room = left;
            uint64_t decompressed_from = 0;   // the stored bytes of the buffers decompressed
            if (codec >= 0 && buffers) {
                uint64_t declared = 0;
                for (uint32_t i = 0; i < buffers.size(); ++i) {
                    int64_t offset = buffers.member<int64_t>(i, 0);
                    int64_t length = buffers.member<int64_t>(i, 8);
                    if (offset < 0 || length < 8 || uint64_t(offset) > body_size || uint64_t(length) > body_size - uint64_t(offset)) {
                        continue;   // empty, or refused as corrupt when its column takes it
                    }
                    int64_t full;
                    std::memcpy(&full, body + offset, 8);
                    if (full > 0) {
                        if (uint64_t(full) > left - declared) {   // declared <= left: no overflow
                            fail(error::reason::limit_exceeded, "batch", "a message's buffers decompressed past max_body or max_ratio times its bytes");
                        }
                        declared += uint64_t(full);
                    }
                }
            }
            struct Item {
                const arrow_field* field;
                int64_t parent;   // the node whose children it is (-1: a column)
            };
            std::vector<Item> stack;
            for (size_t i = columns.size(); i-- > 0;) {
                stack.push_back({&columns[i], -1});
            }
            uint32_t node = 0, buffer = 0, view = 0;
            int32_t next_union = 0;   // the unions come in this walk's order, as SchemaData made them (union_maps)
            while (!stack.empty()) {
                Item it = stack.back();
                stack.pop_back();
                if (node >= nodes.size()) {
                    fail(error::reason::corrupt, "batch", "fewer field nodes than the schema's fields");
                }
                ArrowNode n;
                n.field = it.field;
                int64_t length = nodes.member<int64_t>(node, 0);
                int64_t nulls = nodes.member<int64_t>(node, 8);
                ++node;
                if (length < 0 || nulls < 0) {
                    fail(error::reason::corrupt, "batch", "a negative length or null count");
                }
                n.length = uint64_t(length);
                n.nulls = uint64_t(nulls);
                const arrow_field& f = *it.field;
                uint32_t count = arrow_buffer_count(f);
                ArrowBuf* slots[3] = {&n.validity, &n.b1, &n.b2};
                uint32_t first = 0;
                // the layouts with no validity bitmap: unions, run-end, null
                if (!f.dictionary && (f.type == arrow_type::sparse_union || f.type == arrow_type::dense_union)) {
                    first = 1;
                }
                for (uint32_t k = 0; k < count; ++k) {
                    *slots[first + k] = take_buffer(buffers, buffer++, body, body_size, codec, o, left, decompressed_from, out);
                }
                if (!f.dictionary && (f.type == arrow_type::utf8_view || f.type == arrow_type::binary_view)) {
                    if (!variadic || view >= variadic.size()) {
                        fail(error::reason::corrupt, "batch", "a view column without its count of data buffers");
                    }
                    int64_t extra = variadic.scalar<int64_t>(view++);
                    if (extra < 0 || uint64_t(extra) > buffers.size()) {
                        fail(error::reason::corrupt, "batch", "a count of data buffers past the buffers");
                    }
                    for (int64_t k = 0; k < extra; ++k) {
                        n.variadic.push_back(take_buffer(buffers, buffer++, body, body_size, codec, o, left, decompressed_from, out));
                    }
                }
                if (f.dictionary) {
                    n.dictionary = schema.place_of_field(&f);   // a binary search (C8: a scan of every dictionary field a node)
                } else if (is_union(f) && arrow_union_limit(f) > UnionScanBranches) {
                    n.branches = schema.place_of_union(&f, next_union);   // the next place, else a binary search
                    if (n.branches >= 0) {
                        next_union = n.branches + 1;
                    }
                }
                uint32_t index = uint32_t(out.nodes.size());
                if (out.nodes.size() >= nodes.size()) {
                    fail(error::reason::corrupt, "batch", "more columns than field nodes");
                }
                out.nodes.push_back(std::move(n));
                if (it.parent < 0) {
                    out.roots.push_back(index);
                } else {
                    out.nodes[size_t(it.parent)].children.push_back(index);
                }
                if (takes_children(f)) {
                    for (size_t k = f.children.size(); k-- > 0;) {
                        stack.push_back({&f.children[k], int64_t(index)});
                    }
                }
            }
            // what the message takes in the file, and what decompression added, at most 16 times that
            const uint64_t made = room - left;
            out.held_bytes = detail::arrow_held(message, made > decompressed_from ? made - decompressed_from : 0);
            for (auto r : out.roots) {
                if (out.nodes[r].length != out.rows) {
                    fail(error::reason::corrupt, "batch", "a column of another length than the batch's rows");
                }
            }
            // the sizes now (O(1) a node); the values when a column is first taken (arrow_check_column)
            for (const auto& n : out.nodes) {
                check_sizes(out, n);
            }
            out.full_offsets = o.validate_offsets;
            out.checked = std::make_unique<std::atomic<uint8_t>[]>(out.roots.size());
        } catch (const Fail& f) {
            return unexpected<error>(f.made());
        }
        return {};
    }
}

// ---- messages and the reader
namespace sgcl::inline v1::office {
    namespace {
        using detail::ArrowBuf;
        using detail::BatchData;
        using detail::SchemaData;

        constexpr char Magic[6] = {'A', 'R', 'R', 'O', 'W', '1'};

        error fail_at(error::reason why, std::string_view where, std::string_view words) {
            return detail::arrow_error(why, where, words);
        }

        int32_t le32(const uint8_t* p) noexcept {
            int32_t v;
            std::memcpy(&v, p, 4);
            return v;
        }

        // A message whose bytes are all in memory: its FlatBuffer (with the
        // buffer it is read through) and its body
        struct Message {
            detail::FbBuffer fb;
            uint8_t header = 0;
            detail::FbTable table;
            const uint8_t* body = nullptr;
            uint64_t body_size = 0;
            uint64_t end = 0;   // the byte after it
            bool eos = false;
        };

        // The encapsulated message at pos (0xFFFFFFFF, the length, the
        // FlatBuffer, the body; the older form without 0xFFFFFFFF too)
        expected<void, error> message_at(const uint8_t* data, uint64_t size, uint64_t pos, const arrow_read_options& o, Message& m) {
            if (pos > size || size - pos < 4) {
                return unexpected<error>(fail_at(error::reason::corrupt, "message", "the data ends before a message"));
            }
            int32_t len = le32(data + pos);
            pos += 4;
            if (len == -1) {
                if (size - pos < 4) {
                    return unexpected<error>(fail_at(error::reason::corrupt, "message", "the data ends inside a message's prefix"));
                }
                len = le32(data + pos);
                pos += 4;
            }
            if (len == 0) {
                m.eos = true;
                m.end = pos;
                return {};
            }
            if (len < 0 || uint64_t(len) > o.max_metadata) {
                return unexpected<error>(fail_at(error::reason::limit_exceeded, "message", "a message's metadata past max_metadata (or negative)"));
            }
            if (uint64_t(len) > size - pos) {
                return unexpected<error>(fail_at(error::reason::corrupt, "message", "a message's metadata past the data's end"));
            }
            m.fb = detail::FbBuffer(data + pos, uint64_t(len), uint64_t(len) / 4 + 16);
            detail::FbTable root = detail::FbTable::root(m.fb);
            int16_t version = root.scalar<int16_t>(0, 0);
            m.header = root.scalar<uint8_t>(1, 0);
            m.table = root.table(2);
            int64_t body = root.scalar<int64_t>(3, 0);
            if (!root || m.fb.failed || !m.table) {
                return unexpected<error>(fail_at(error::reason::corrupt, "message", "a message's FlatBuffer that leaves its bytes"));
            }
            if (version < 3) {
                return unexpected<error>(fail_at(error::reason::unsupported, "message", "a metadata version before V4"));
            }
            pos += uint64_t(len);
            if (body < 0 || uint64_t(body) > o.max_body) {
                return unexpected<error>(fail_at(error::reason::limit_exceeded, "message", "a body past max_body (or negative)"));
            }
            if (uint64_t(body) > size - pos) {
                return unexpected<error>(fail_at(error::reason::corrupt, "message", "a body past the data's end"));
            }
            m.body = data + pos;
            m.body_size = uint64_t(body);
            m.end = pos + uint64_t(body);
            return {};
        }
    }

    namespace detail {
        // A dictionary grown by deltas (M1): its buffers with room, a delta
        // appended in place, the room doubled (a store of twice the bytes,
        // the old one's copied) when it runs out, so that n deltas cost the
        // dictionary's bytes, not n times them. A batch read before a delta
        // views a prefix of the same bytes (its own length), which an append
        // never moves (no reallocation within the capacity) and never writes
        // (R2): a bitmap's bits past the values are kept as a delta's most
        // often are (validity set, booleans clear), so a delta that starts
        // inside a byte an earlier dictionary views leaves it as it is; one
        // that would change that byte, while such a dictionary may be read
        // (a batch holds it), takes a copy of the bitmap (the old one kept
        // for those dictionaries), the copies held to 8 times the bytes read;
        // a store left behind lives while such a batch does
        struct DeltaStore {
            // (managed, as the store: a store let go of is counted by the
            // collector's trigger, DESIGN 886)
            vector<uint8_t> validity;        // bits, one a value (every value's: made whole), set past the values
            vector<uint8_t> values;          // fixed-width values, booleans' bits (clear past the values), or offsets
            vector<uint8_t> data;            // a string's or binary's bytes
            vector<vector<uint8_t>> retired; // bitmaps earlier dictionaries view, replaced by a copy
            uint64_t length = 0;
            uint64_t nulls = 0;
            const BatchData* backs = nullptr;   // the dictionary its bytes are now
            bool validity_read = false;         // validity: a dictionary viewing it is held by a batch (maybe read)
            bool values_read = false;           // values (booleans' bits): the same
        };

        struct ArrowReaderData {
        arrow_read_options options;
        tracked_ptr<SchemaData> schema;
        // a source in memory (a file mapped, bytes given) or a stream
        optional<io::mapping> mapping;
        tracked_ptr<const void> owner;
        const uint8_t* data = nullptr;
        uint64_t size = 0;
        bool memory = false;
        bool file = false;
        uint64_t pos = 0;                                // the next message of a stream in memory
        vector<std::array<int64_t, 3>> blocks;           // a file's batches: offset, metadata length, body length (managed, DESIGN 886)
        io::reader in;                                    // a stream
        vector<tracked_ptr<const BatchData>> dictionaries;   // the current one of each place (SchemaData::dictionary_fields)
        tracked_ptr<const DictionarySet> shared;             // them as the batches read since the last change share them; null: made again
        vector<tracked_ptr<DeltaStore>> stores;              // a place's dictionary grown by deltas: its buffers with room
        uint64_t consumed = 0;                               // the messages' bytes read (metadata and body)
        uint64_t bits_copied = 0;                            // the delta stores' bitmaps copied (R2), held to 8 x consumed + 1 MiB
        bool done = false;
        };
    }

    struct arrow_reader::State : detail::ArrowReaderData {
    };

    namespace {
        // A dictionary batch applied: a new dictionary, or one replaced, or a delta appended
        expected<void, error> apply_dictionary(detail::ArrowReaderData& s, detail::FbTable t, const uint8_t* body, uint64_t body_size, vector<byte>* owned,
                                              const tracked_ptr<const void>& owner, bool file);

        expected<record_batch, error> load_batch(detail::ArrowReaderData& s, detail::FbTable t, const uint8_t* body, uint64_t body_size, vector<byte>* owned,
                                                const tracked_ptr<const void>& owner) {
            tracked_ptr<BatchData> b = detail::ArrowAccess::new_batch();
            b->schema = static_pointer_cast<const SchemaData>(s.schema);
            b->owner = owner;
            b->mapping = s.mapping;
            if (owned) {
                body = detail::arrow_keep(*b, std::move(*owned)).p;
            }
            s.consumed += uint64_t(t.buffer() ? t.buffer()->size() : 0) + body_size;
            if (!s.shared && !s.schema->dictionary_ids.empty()) {
                // the current dictionaries, one set for the batches until one changes (C8: a copy a batch)
                tracked_ptr<detail::DictionarySet> set = make_tracked<detail::DictionarySet>();
                set->items = s.dictionaries;
                s.shared = set;
                // a dictionary of a delta store now held by a batch: its bitmaps' bytes may be read
                for (size_t k = 0; k < s.stores.size() && k < s.dictionaries.size(); ++k) {
                    const auto& st = s.stores[k];
                    if (st && s.dictionaries[k] && st->backs == s.dictionaries[k].get()) {
                        st->validity_read = true;
                        st->values_read = true;
                    }
                }
            }
            auto r = detail::arrow_load_batch(t, body, body_size, s.options, *s.schema, span<const arrow_field>(s.schema->fields.data(), s.schema->fields.size()),
                                              s.shared, *b);
            if (!r) {
                return unexpected<error>(r.error());
            }
            return detail::ArrowAccess::batch(b);
        }

        // The delta's bits of src (n from bit 0; none: every bit set) as a
        // byte: the i-th, the bits past n `fill`
        uint8_t src_byte(const uint8_t* src, uint64_t n, uint64_t i, bool fill) noexcept {
            uint8_t v = src ? src[i] : uint8_t(0xFF);
            if (i + 1 == (n + 7) / 8 && n % 8) {
                uint8_t mask = uint8_t((1u << (n % 8)) - 1);
                v = fill ? uint8_t(v | ~mask) : uint8_t(v & mask);
            }
            return v;
        }

        // Whether n bits of src placed at bit `at` of dst (its bits from `at`
        // on all `fill`) change the byte holding bit `at` (one an earlier
        // dictionary views when `at` is inside it)
        bool changes_shared_byte(const vector<uint8_t>& dst, uint64_t at, const uint8_t* src, uint64_t n, bool fill) noexcept {
            unsigned shift = unsigned(at % 8);
            if (!shift || !n) {
                return false;   // the delta starts on a byte of its own
            }
            uint8_t old = dst[size_t(at / 8)];
            uint8_t low = uint8_t((1u << shift) - 1);
            uint8_t now = uint8_t((old & low) | uint8_t(src_byte(src, n, 0, fill) << shift));
            return now != old;
        }

        // n bits of src placed at bit `at` of dst, whose bits from `at` on are
        // `fill` and stay so past the n (set for a validity bitmap, clear for
        // booleans' values); within the capacity (nothing moves). The byte
        // holding bit `at` is written only when it changes (the caller has
        // made it its own then: changes_shared_byte)
        void put_bits(vector<uint8_t>& dst, uint64_t at, const uint8_t* src, uint64_t n, bool fill) {
            if (!n) {
                return;
            }
            uint64_t bytes = (n + 7) / 8;
            unsigned shift = unsigned(at % 8);
            size_t base = size_t(at / 8);
            dst.resize(size_t((at + n + 7) / 8), fill ? uint8_t(0xFF) : uint8_t(0));   // bytes past the old ones: no dictionary views them
            if (!shift) {
                for (uint64_t i = 0; i < bytes; ++i) {
                    dst[base + i] = src_byte(src, n, i, fill);
                }
                return;
            }
            uint8_t low = uint8_t((1u << shift) - 1);
            for (uint64_t i = 0; i < bytes; ++i) {
                uint8_t v = src_byte(src, n, i, fill);
                uint8_t now = uint8_t((dst[base + i] & low) | uint8_t(v << shift));
                if (dst[base + i] != now) {
                    dst[base + i] = now;
                }
                if (base + i + 1 < dst.size()) {
                    dst[base + i + 1] = uint8_t((dst[base + i + 1] & ~low) | (v >> (8 - shift)));
                }
            }
        }

        bool string_like(arrow_type t) noexcept {
            return t == arrow_type::utf8 || t == arrow_type::binary || t == arrow_type::large_utf8 || t == arrow_type::large_binary;
        }

        int64_t offset_at(const detail::ArrowNode& m, uint64_t i, bool large) noexcept {
            if (!m.length) return 0;
            if (large) { int64_t v; std::memcpy(&v, m.b1.p + i * 8, 8); return v; }
            int32_t v; std::memcpy(&v, m.b1.p + i * 4, 4); return v;
        }

        // A delta's values after the dictionary's (fixed-width values, booleans,
        // strings and binaries, their offsets moved on; other types refused):
        // appended to the place's store, a new dictionary viewing it
        expected<tracked_ptr<const BatchData>, error> append_delta(detail::ArrowReaderData& s, size_t k, const BatchData& a, const BatchData& b) {
            const detail::ArrowNode& x = a.nodes[a.roots[0]];
            const detail::ArrowNode& y = b.nodes[b.roots[0]];
            const arrow_field& f = *x.field;
            uint32_t w = detail::arrow_width(f);
            bool large = f.type == arrow_type::large_utf8 || f.type == arrow_type::large_binary;
            bool strings = string_like(f.type);
            if (f.type != arrow_type::boolean && !w && !strings && f.type != arrow_type::fixed_size_binary) {   // binary(0): 0 bytes a value
                return unexpected<error>(fail_at(error::reason::unsupported, "dictionary", "a delta of a dictionary of nested values"));
            }
            uint64_t ow = large ? 8 : 4;
            uint64_t length = x.length + y.length;
            int64_t xend = strings ? offset_at(x, x.length, large) : 0, ystart = strings ? offset_at(y, 0, large) : 0, yend = strings ? offset_at(y, y.length, large) : 0;
            uint64_t data_bytes = uint64_t(xend) + uint64_t(yend - ystart);
            if (strings && !large && data_bytes > uint64_t(INT32_MAX)) {
                return unexpected<error>(fail_at(error::reason::limit_exceeded, "dictionary", "a dictionary's text past 2 GB"));
            }
            uint64_t value_bytes = f.type == arrow_type::boolean ? (length + 7) / 8 : strings ? (length + 1) * ow : length * w;
            uint64_t bits_bytes = (length + 7) / 8;
            if (s.stores.size() < s.dictionaries.size()) {
                s.stores.resize(s.dictionaries.size());
            }
            tracked_ptr<detail::DeltaStore> st = s.stores[k];
            bool fits = st && st->backs == &a && st->validity.capacity() >= bits_bytes && st->values.capacity() >= value_bytes && st->data.capacity() >= data_bytes;
            if (!fits) {
                // a store of twice the bytes, the dictionary's copied in: the room for the deltas after
                tracked_ptr<detail::DeltaStore> grown = make_tracked<detail::DeltaStore>();
                grown->validity.reserve(size_t(bits_bytes * 2));
                grown->values.reserve(size_t(value_bytes * 2 + 8));
                grown->data.reserve(size_t(data_bytes * 2));
                put_bits(grown->validity, 0, x.validity.n ? x.validity.p : nullptr, x.length, true);
                if (f.type == arrow_type::boolean) {
                    put_bits(grown->values, 0, x.b1.p, x.length, false);
                } else if (strings) {
                    if (x.length) {
                        grown->values.insert(grown->values.end(), x.b1.p, x.b1.p + (x.length + 1) * ow);
                    } else {
                        grown->values.resize(size_t(ow), 0);   // the first offset, 0
                    }
                    grown->data.insert(grown->data.end(), x.b2.p, x.b2.p + xend);
                } else {
                    grown->values.insert(grown->values.end(), x.b1.p, x.b1.p + x.length * w);
                }
                grown->length = x.length;
                grown->nulls = x.nulls;
                st = grown;
                s.stores[k] = st;
            }
            // the delta appended: no reallocation (the room is there), so the earlier dictionaries' views stay;
            // a bitmap whose byte they view would change is copied first, the old one kept for them (R2)
            auto own_bitmap = [&](vector<uint8_t>& bits, bool& read, bool viewed, const uint8_t* src, bool fill) -> optional<error> {
                if (!viewed || !read || !changes_shared_byte(bits, st->length, src, y.length, fill)) {
                    return nullopt;
                }
                s.bits_copied += bits.size();
                if (s.bits_copied > 8 * s.consumed + (uint64_t(1) << 20)) {
                    return fail_at(error::reason::limit_exceeded, "dictionary", "deltas whose bitmaps were copied past 8 times the bytes read");
                }
                vector<uint8_t> copy;
                copy.reserve(bits.capacity());
                copy.assign(bits.begin(), bits.end());
                st->retired.push_back(std::move(bits));
                bits = std::move(copy);
                read = false;   // the copy: no dictionary views it yet
                return nullopt;
            };
            if (auto e = own_bitmap(st->validity, st->validity_read, x.nulls != 0, y.validity.n ? y.validity.p : nullptr, true)) {
                return unexpected<error>(*e);
            }
            if (f.type == arrow_type::boolean) {
                if (auto e = own_bitmap(st->values, st->values_read, true, y.b1.p, false)) {
                    return unexpected<error>(*e);
                }
            }
            put_bits(st->validity, st->length, y.validity.n ? y.validity.p : nullptr, y.length, true);
            if (f.type == arrow_type::boolean) {
                put_bits(st->values, st->length, y.b1.p, y.length, false);
            } else if (strings) {
                int64_t shift = xend - ystart;
                for (uint64_t i = 1; i <= y.length; ++i) {
                    // added modulo 2^64: a delta read without validate_offsets holds any middle offset
                    // (only its first and last were checked), so the sum may not fit; the dictionary
                    // made has full_offsets false, and raw() reads such an offset's values as empty
                    int64_t v = int64_t(uint64_t(offset_at(y, i, large)) + uint64_t(shift));
                    uint8_t raw[8];
                    if (large) {
                        std::memcpy(raw, &v, 8);
                    } else {
                        int32_t v32 = int32_t(v);
                        std::memcpy(raw, &v32, 4);
                    }
                    st->values.insert(st->values.end(), raw, raw + ow);
                }
                st->data.insert(st->data.end(), y.b2.p + ystart, y.b2.p + yend);
            } else {
                st->values.insert(st->values.end(), y.b1.p, y.b1.p + y.length * w);
            }
            st->length = length;
            st->nulls = x.nulls + y.nulls;
            tracked_ptr<BatchData> d = make_tracked<BatchData>();
            d->schema = a.schema;
            d->owner = st;
            d->rows = length;
            d->held_bytes = a.held_bytes + b.held_bytes;   // the dictionary's message and its delta's, each once
            d->full_offsets = a.full_offsets && b.full_offsets;   // its offsets ordered only where both parts' were checked
            detail::ArrowNode n;
            n.field = x.field;
            n.length = length;
            n.nulls = st->nulls;
            if (n.nulls) {
                n.validity = detail::ArrowBuf{st->validity.data(), bits_bytes};   // none when every value is there
            }
            n.b1 = detail::ArrowBuf{st->values.data(), value_bytes};
            if (strings) {
                n.b2 = detail::ArrowBuf{st->data.data(), data_bytes};
            }
            d->nodes.push_back(std::move(n));
            d->roots.push_back(0);
            st->backs = d.get();
            return static_pointer_cast<const BatchData>(d);
        }

        expected<void, error> apply_dictionary(detail::ArrowReaderData& s, detail::FbTable t, const uint8_t* body, uint64_t body_size, vector<byte>* owned,
                                              const tracked_ptr<const void>& owner, bool file) {
            int64_t id = t.scalar<int64_t>(0, 0);
            bool delta = t.scalar<uint8_t>(2, 0) != 0;
            s.consumed += uint64_t(t.buffer() ? t.buffer()->size() : 0) + body_size;
            int64_t place = s.schema->place_of_id(id);   // a binary search (C8: a scan of the ids a message)
            if (place < 0) {
                return unexpected<error>(fail_at(error::reason::corrupt, "dictionary", "a dictionary of an id the schema has not"));
            }
            size_t k = size_t(place);
            tracked_ptr<BatchData> d = make_tracked<BatchData>();
            d->schema = static_pointer_cast<const SchemaData>(s.schema);
            d->owner = owner;
            d->mapping = s.mapping;
            if (owned) {
                body = detail::arrow_keep(*d, std::move(*owned)).p;
            }
            // a dictionary batch reads through no dictionary (its values' field is not dictionary-encoded)
            auto r = detail::arrow_load_batch(t.table(1), body, body_size, s.options, *s.schema, span<const arrow_field>(&s.schema->dictionary_values[k], 1),
                                              tracked_ptr<const detail::DictionarySet>(), *d);
            if (!r) {
                return r;
            }
            if (d->roots.size() != 1) {
                return unexpected<error>(fail_at(error::reason::corrupt, "dictionary", "a dictionary batch of other than one column"));
            }
            if (auto e = detail::arrow_check_all(*d)) {   // its values now: every batch after it reads through them
                return unexpected<error>(*e);
            }
            if (s.dictionaries.size() < s.schema->dictionary_ids.size()) {
                s.dictionaries.resize(s.schema->dictionary_ids.size());
            }
            if (delta && s.dictionaries[k]) {
                auto c = append_delta(s, k, *s.dictionaries[k], *d);
                if (!c) {
                    return unexpected<error>(c.error());
                }
                s.dictionaries[k] = *c;
            } else {
                if (file && s.dictionaries[k]) {
                    // the file format has no replacement: one dictionary an id, deltas after it
                    return unexpected<error>(fail_at(error::reason::corrupt, "dictionary", "a dictionary replaced in the file format"));
                }
                s.dictionaries[k] = static_pointer_cast<const BatchData>(d);
                if (k < s.stores.size()) {
                    s.stores[k] = nullptr;
                }
            }
            s.shared = nullptr;   // the batches after this read through a new set
            return {};
        }

        // The schema message first of a stream (or of a file's stream)
        expected<void, error> take_schema(detail::ArrowReaderData& s, const Message& m) {
            if (m.eos || m.header != 1) {
                return unexpected<error>(fail_at(error::reason::not_recognized, "message", "an Arrow stream that does not begin with its schema"));
            }
            s.schema = make_tracked<SchemaData>();
            auto r = detail::arrow_schema(m.table, s.options.max_depth, *s.schema);
            if (!r) {
                return r;
            }
            s.dictionaries = vector<tracked_ptr<const BatchData>>(s.schema->dictionary_ids.size());
            return {};
        }

        // A message of a stream: its prefix, metadata and body read into memory of their own
        struct Read {
            std::vector<uint8_t> meta;   // the prefix and the FlatBuffer
            vector<byte> body;           // managed: kept by the batch it carries
        };

        template<class Bytes>
        expected<bool, error> read_exact(const io::reader& in, Bytes& out, uint64_t n) {
            // grown as the bytes come: a length declared is no reserve; at
            // most 1 MB a read, 32 KB over a stream whose read is io's
            // bounce (async_read alone, io/reader.h: SourceBounce), a block
            // of the request's size for every piece it gives: so the blocks
            // grow with the stream, not with the body times its pieces
            uint64_t most = uint64_t(1) << 20;
            if (n > config::io_copy_buffer_size && io::detail::reads_through_async(in, size_t(std::min<uint64_t>(n, most)))) [[unlikely]] {
                most = config::io_copy_buffer_size;
            }
            size_t start = out.size();
            while (out.size() - start < n) {
                size_t want = size_t(std::min<uint64_t>(n - (out.size() - start), most));
                size_t at = out.size();
                out.resize(at + want);
                auto got = in.read(span<byte>(reinterpret_cast<byte*>(out.data() + at), want));
                if (!got) {
                    out.resize(at);
                    return unexpected<error>(detail::make_error(error::reason::io, "stream", {}, got.error().message().as_string_view()));
                }
                out.resize(at + *got);
                if (*got == 0) {
                    return false;
                }
            }
            return true;
        }

        expected<bool, error> read_message(detail::ArrowReaderData& s, Read& r, Message& m) {
            r.meta.clear();
            r.body.clear();
            auto ok = read_exact(s.in, r.meta, 4);
            if (!ok) return unexpected<error>(ok.error());
            if (!*ok) {
                return false;   // a stream ended without its end marker: taken as its end
            }
            int32_t first = le32(r.meta.data());
            uint64_t prefix = 4;
            int32_t len = first;
            if (first == -1) {
                ok = read_exact(s.in, r.meta, 4);
                if (!ok) return unexpected<error>(ok.error());
                if (!*ok) return unexpected<error>(fail_at(error::reason::corrupt, "message", "the stream ends inside a message's prefix"));
                len = le32(r.meta.data() + 4);
                prefix = 8;
            }
            if (len < 0 || uint64_t(len) > s.options.max_metadata) {
                return unexpected<error>(fail_at(error::reason::limit_exceeded, "message", "a message's metadata past max_metadata (or negative)"));
            }
            ok = read_exact(s.in, r.meta, uint64_t(len));
            if (!ok) return unexpected<error>(ok.error());
            if (!*ok) return unexpected<error>(fail_at(error::reason::corrupt, "message", "the stream ends inside a message"));
            auto parsed = message_at(r.meta.data(), r.meta.size(), 0, s.options, m);
            if (!parsed && len) {
                // the body is not here yet: parse the FlatBuffer alone
                m = Message();
                m.fb = detail::FbBuffer(r.meta.data() + prefix, uint64_t(len), uint64_t(len) / 4 + 16);
                detail::FbTable root = detail::FbTable::root(m.fb);
                m.header = root.scalar<uint8_t>(1, 0);
                m.table = root.table(2);
                int64_t body = root.scalar<int64_t>(3, 0);
                if (!root || m.fb.failed || !m.table) {
                    return unexpected<error>(fail_at(error::reason::corrupt, "message", "a message's FlatBuffer that leaves its bytes"));
                }
                if (root.scalar<int16_t>(0, 0) < 3) {
                    return unexpected<error>(fail_at(error::reason::unsupported, "message", "a metadata version before V4"));
                }
                if (body < 0 || uint64_t(body) > s.options.max_body) {
                    return unexpected<error>(fail_at(error::reason::limit_exceeded, "message", "a body past max_body (or negative)"));
                }
                ok = read_exact(s.in, r.body, uint64_t(body));
                if (!ok) return unexpected<error>(ok.error());
                if (!*ok) return unexpected<error>(fail_at(error::reason::corrupt, "message", "the stream ends inside a body"));
                m.body = reinterpret_cast<const uint8_t*>(r.body.data());
                m.body_size = r.body.size();
                return true;
            }
            if (!parsed) {
                return unexpected<error>(parsed.error());
            }
            return !m.eos;
        }
    }

    // ---- the reader's API

    expected<arrow_reader, error> arrow_reader::from_bytes(const slice<const byte>& data, const arrow_read_options& o) {
        tracked_ptr<State> s = make_tracked<State>();
        s->options = o;
        s->owner = data.owner();
        s->data = reinterpret_cast<const uint8_t*>(data.data());
        s->size = data.size();
        s->memory = true;
        State& st = *s;
        if (st.size >= 8 && std::memcmp(st.data, Magic, 6) == 0) {
            // the file format: the footer at the end
            if (st.size < 18 || std::memcmp(st.data + st.size - 6, Magic, 6) != 0) {
                return unexpected<error>(fail_at(error::reason::corrupt, "footer", "an Arrow file without its closing magic"));
            }
            int32_t flen = le32(st.data + st.size - 10);
            if (flen <= 0 || uint64_t(flen) > st.size - 18 || uint64_t(flen) > o.max_metadata) {
                return unexpected<error>(fail_at(error::reason::corrupt, "footer", "a footer's length outside the file"));
            }
            const uint8_t* footer = st.data + st.size - 10 - flen;
            detail::FbBuffer fb(footer, uint64_t(flen), uint64_t(flen) / 4 + 16);
            detail::FbTable root = detail::FbTable::root(fb);
            st.schema = make_tracked<SchemaData>();
            auto r = detail::arrow_schema(root.table(1), o.max_depth, *st.schema);
            if (!r) {
                return unexpected<error>(r.error());
            }
            st.dictionaries = vector<tracked_ptr<const BatchData>>(st.schema->dictionary_ids.size());
            detail::FbVector dicts = root.vector(2, 24);
            detail::FbVector batches = root.vector(3, 24);
            if (fb.failed) {
                return unexpected<error>(fail_at(error::reason::corrupt, "footer", "a footer's FlatBuffer that leaves its bytes"));
            }
            // every block, the dictionaries' and the batches': its bytes by its lengths
            // (the message's prefix, metadata and body), inside the file before the
            // footer, and no block listed twice or inside another, so that the
            // messages read hold at most the file's bytes and each is read once a
            // pass (C7: a delta listed n times was applied n times; R5: a batch
            // listed 2000 times, 64 GB decompressed from 49 KB)
            struct Extent {
                uint64_t from, to;
                bool dictionary;
            };
            std::vector<Extent> extents;
            uint64_t before_footer = st.size - 10 - uint64_t(flen);
            auto take_block = [&](detail::FbVector v, uint32_t i, bool dictionary) -> optional<error> {
                int64_t offset = v.member<int64_t>(i, 0);
                int32_t meta = v.member<int32_t>(i, 8);
                int64_t body = v.member<int64_t>(i, 16);
                if (offset < 0 || meta <= 0 || body < 0 || uint64_t(offset) > before_footer || uint64_t(meta) > before_footer - uint64_t(offset) ||
                    uint64_t(body) > before_footer - uint64_t(offset) - uint64_t(meta)) {
                    return fail_at(error::reason::corrupt, "footer", "a block outside the file");
                }
                extents.push_back({uint64_t(offset), uint64_t(offset) + uint64_t(meta) + uint64_t(body), dictionary});
                if (!dictionary) {
                    st.blocks.push_back({offset, int64_t(meta), body});
                }
                return nullopt;
            };
            for (uint32_t i = 0; batches && i < batches.size(); ++i) {
                if (auto e = take_block(batches, i, false)) {
                    return unexpected<error>(*e);
                }
            }
            for (uint32_t i = 0; dicts && i < dicts.size(); ++i) {
                if (auto e = take_block(dicts, i, true)) {
                    return unexpected<error>(*e);
                }
            }
            std::sort(extents.begin(), extents.end(), [](const Extent& a, const Extent& b) { return a.from < b.from; });
            for (size_t i = 1; i < extents.size(); ++i) {
                if (extents[i].from < extents[i - 1].to) {
                    return unexpected<error>(fail_at(error::reason::corrupt, "footer", "a block listed twice (or inside another)"));
                }
            }
            // the dictionaries in the file's order, each message inside its block
            for (const Extent& x : extents) {
                if (!x.dictionary) {
                    continue;
                }
                Message m;
                auto mr = message_at(st.data, st.size, x.from, o, m);
                if (!mr) {
                    return unexpected<error>(mr.error());
                }
                if (m.eos || m.header != 2) {
                    return unexpected<error>(fail_at(error::reason::corrupt, "footer", "a dictionary block that holds no dictionary batch"));
                }
                if (m.end > x.to) {
                    return unexpected<error>(fail_at(error::reason::corrupt, "footer", "a message past its block"));
                }
                auto d = apply_dictionary(st, m.table, m.body, m.body_size, nullptr, st.owner, true);
                if (!d) {
                    return unexpected<error>(d.error());
                }
            }
            st.file = true;
            arrow_reader out;
            out._s = s;
            return out;
        }
        Message m;
        auto r = message_at(st.data, st.size, 0, o, m);
        if (!r) {
            return unexpected<error>(fail_at(error::reason::not_recognized, "message", "neither an Arrow file nor an Arrow stream: " + std::string(r.error().message().as_string_view())));
        }
        if (auto t = take_schema(st, m); !t) {
            return unexpected<error>(t.error());
        }
        st.pos = m.end;
        arrow_reader out;
        out._s = s;
        return out;
    }

    expected<arrow_reader, error> arrow_reader::open(const string& path, const arrow_read_options& o) {
        auto m = io::map(path);
        if (!m) {
            return unexpected<error>(detail::make_error(error::reason::io, {}, {}, m.error().message().as_string_view()));
        }
        auto r = from_bytes(m->data(), o);
        if (!r) {
            return r;
        }
        r->_s->mapping = *m;
        return r;
    }

    expected<arrow_reader, error> arrow_reader::stream(const io::reader& in, const arrow_read_options& o) {
        (void)io::detail::kept(in, "office::arrow_reader", "reader");   // an empty reader refused at the call, before anything is made (DESIGN 782)
        tracked_ptr<State> s = make_tracked<State>();
        s->options = o;
        s->in = in;
        Read r;
        Message m;
        auto got = read_message(*s, r, m);
        if (!got) {
            return unexpected<error>(got.error());
        }
        if (!*got) {
            return unexpected<error>(fail_at(error::reason::not_recognized, "message", "an empty Arrow stream"));
        }
        if (auto t = take_schema(*s, m); !t) {
            return unexpected<error>(t.error());
        }
        arrow_reader out;
        out._s = s;
        return out;
    }

    namespace {
        // An empty handle's operation: the logic_error at the call (DESIGN 782)
        constexpr const char* ReaderName = "office::arrow_reader";
    }

    const vector<arrow_field>& arrow_reader::schema() const {
        return io::detail::held(_s, ReaderName)->schema->fields;
    }

    sorted_map<string, string> arrow_reader::metadata() const {
        return io::detail::held(_s, ReaderName)->schema->metadata;
    }

    size_t arrow_reader::batch_count() const {
        return io::detail::held(_s, ReaderName)->blocks.size();
    }

    expected<record_batch, error> arrow_reader::batch(size_t i) const {
        State& s = *io::detail::held(_s, ReaderName);
        if (!s.file || i >= s.blocks.size()) {
            return unexpected<error>(detail::make_error(error::reason::invalid_argument, {}, {}, "no batch " + std::to_string(i) + " (a file of " + std::to_string(s.blocks.size()) + ")"));
        }
        // the blocks were held inside the file and apart from one another when it was opened
        Message m;
        auto r = message_at(s.data, s.size, uint64_t(s.blocks[i][0]), s.options, m);
        if (!r) {
            return unexpected<error>(r.error());
        }
        if (m.eos || m.header != 3) {
            return unexpected<error>(fail_at(error::reason::corrupt, "footer", "a batch block that holds no record batch"));
        }
        if (m.end > uint64_t(s.blocks[i][0] + s.blocks[i][1] + s.blocks[i][2])) {
            return unexpected<error>(fail_at(error::reason::corrupt, "footer", "a message past its block"));
        }
        return load_batch(s, m.table, m.body, m.body_size, nullptr, s.owner);
    }

    generator<expected<record_batch, error>> arrow_reader::batches() const {
        return _batches(io::detail::held(_s, ReaderName));
    }

    generator<expected<record_batch, error>> arrow_reader::_batches(tracked_ptr<State> sp) {
        State& s = *sp;
        if (s.file) {
            for (size_t i = 0; i < s.blocks.size(); ++i) {
                arrow_reader r;
                r._s = sp;
                auto b = r.batch(i);
                if (!b) {
                    co_yield unexpected<error>(b.error());
                    co_return;
                }
                co_yield *b;
            }
            co_return;
        }
        while (!s.done) {
            Message m;
            Read held;
            bool memory = s.memory;
            if (memory) {
                if (s.pos >= s.size) {
                    s.done = true;   // a stream in memory ended without its end marker
                    co_return;
                }
                auto r = message_at(s.data, s.size, s.pos, s.options, m);
                if (!r) {
                    s.done = true;
                    co_yield unexpected<error>(r.error());
                    co_return;
                }
                s.pos = m.end;
                if (m.eos) {
                    s.done = true;
                    co_return;
                }
            } else {
                auto r = read_message(s, held, m);
                if (!r) {
                    s.done = true;
                    co_yield unexpected<error>(r.error());
                    co_return;
                }
                if (!*r) {
                    s.done = true;
                    co_return;
                }
            }
            vector<byte>* owned = memory ? nullptr : &held.body;
            if (m.header == 2) {
                auto d = apply_dictionary(s, m.table, m.body, m.body_size, owned, s.owner, false);
                if (!d) {
                    s.done = true;
                    co_yield unexpected<error>(d.error());
                    co_return;
                }
                continue;
            }
            if (m.header != 3) {
                s.done = true;
                co_yield unexpected<error>(fail_at(error::reason::corrupt, "message", "a message of another kind than a batch or a dictionary"));
                co_return;
            }
            auto b = load_batch(s, m.table, m.body, m.body_size, owned, s.owner);
            if (!b) {
                s.done = true;
                co_yield unexpected<error>(b.error());
                co_return;
            }
            co_yield *b;
        }
    }
}
