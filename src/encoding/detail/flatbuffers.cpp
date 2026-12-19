//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// FlatBuffers' binary format: a root uoffset (uint32) to a table; a table
// begins with an soffset (int32) back to its vtable; a vtable is uint16s:
// its own size, the table's size, then each field's place in the table (0:
// absent); an offset field points forward from where it lies; a vector or
// a string is a uint32 count before its elements, a string's bytes
// followed by a NUL.
#include <src/encoding/detail/flatbuffers.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

namespace sgcl::inline v1::encoding::detail {
    FbTable FbTable::at_offset(FbBuffer& b, uint64_t ref) noexcept {
        FbTable t;
        if (!b.inside(ref, 4)) {
            b.failed = true;
            return t;
        }
        uint64_t table = ref + b.load<uint32_t>(ref);
        if (!b.inside(table, 4)) {
            b.failed = true;
            return t;
        }
        int64_t vtable = int64_t(table) - int64_t(b.load<int32_t>(table));
        if (vtable < 0 || !b.inside(uint64_t(vtable), 4)) {
            b.failed = true;
            return t;
        }
        uint16_t vsize = b.load<uint16_t>(uint64_t(vtable));
        uint16_t tsize = b.load<uint16_t>(uint64_t(vtable) + 2);
        if (vsize < 4 || (vsize & 1) || !b.inside(uint64_t(vtable), vsize) || tsize < 4 || !b.inside(table, tsize)) {
            b.failed = true;
            return t;
        }
        if (!b.spend()) {
            b.failed = true;
            return t;
        }
        t._b = &b;
        t._at = table;
        t._vtable = uint64_t(vtable);
        t._vtable_size = vsize;
        t._table_size = tsize;
        return t;
    }

    uint64_t FbTable::field(uint32_t id, uint32_t width) const noexcept {
        if (!_b) {
            return 0;
        }
        uint64_t slot = 4 + uint64_t(id) * 2;
        if (slot + 2 > _vtable_size) {
            return 0;
        }
        uint16_t at = _b->load<uint16_t>(_vtable + slot);
        if (!at) {
            return 0;
        }
        if (uint64_t(at) + width > _table_size) {
            _b->failed = true;
            return 0;
        }
        return _at + at;
    }

    FbTable FbTable::table(uint32_t id) const noexcept {
        uint64_t at = field(id, 4);
        return at ? at_offset(*_b, at) : FbTable();
    }

    FbVector FbTable::vector(uint32_t id, uint32_t width) const noexcept {
        uint64_t at = field(id, 4);
        if (!at) {
            return FbVector();
        }
        uint64_t vec = at + _b->load<uint32_t>(at);
        if (!_b->inside(vec, 4)) {
            _b->failed = true;
            return FbVector();
        }
        uint32_t count = _b->load<uint32_t>(vec);
        if (!_b->inside(vec + 4, uint64_t(count) * width)) {
            _b->failed = true;
            return FbVector();
        }
        return FbVector(_b, vec + 4, count, width);
    }

    namespace {
        bool string_at(FbBuffer& b, uint64_t ref, std::string_view& out) noexcept {
            uint64_t s = ref + b.load<uint32_t>(ref);
            if (!b.inside(s, 4)) {
                b.failed = true;
                return false;
            }
            uint32_t n = b.load<uint32_t>(s);
            if (!b.inside(s + 4, uint64_t(n) + 1) || b.data()[s + 4 + n] != 0) {
                b.failed = true;
                return false;
            }
            out = std::string_view(reinterpret_cast<const char*>(b.data()) + s + 4, n);
            return true;
        }
    }

    bool FbTable::string(uint32_t id, std::string_view& out) const noexcept {
        uint64_t at = field(id, 4);
        return at && string_at(*_b, at, out);
    }

    FbTable FbVector::table(uint32_t i) const noexcept {
        if (i >= _count || _width != 4) {
            return FbTable();
        }
        return FbTable::at_offset(*_b, _at + uint64_t(i) * 4);
    }

    bool FbVector::string(uint32_t i, std::string_view& out) const noexcept {
        if (i >= _count || _width != 4) {
            return false;
        }
        return string_at(*_b, _at + uint64_t(i) * 4, out);
    }

    // ---- building

    void FbBuilder::_push(const void* p, size_t n) noexcept {
        const uint8_t* b = static_cast<const uint8_t*>(p);
        for (size_t i = n; i-- > 0;) {
            _bytes.push_back(b[i]);
        }
    }

    void FbBuilder::_align(size_t n) noexcept {
        _max_align = std::max(_max_align, n);
        while ((_bytes.size() + n) % n) {
            _bytes.push_back(0);
        }
    }

    void FbBuilder::_field(uint32_t id) noexcept {
        _fields.push_back({id, _end()});
    }

    void FbBuilder::start_table() noexcept {
        _fields.clear();
        _table_end = _end();
    }

    void FbBuilder::add_offset(uint32_t id, Ref target) noexcept {
        if (!target) {
            return;
        }
        _align(4);
        uint32_t v = _end() + 4 - target;
        _push(&v, 4);
        _field(id);
    }

    void FbBuilder::add_struct(uint32_t id, const void* data, size_t size, size_t align) noexcept {
        _align(align);
        while ((_bytes.size() + size) % align) {
            _bytes.push_back(0);
        }
        _push(data, size);
        _field(id);
    }

    auto FbBuilder::end_table() noexcept -> Ref {
        _align(4);
        int32_t placeholder = 0;
        _push(&placeholder, 4);
        Ref table = _end();
        uint32_t ids = 0;
        for (auto& [id, at] : _fields) {
            ids = std::max(ids, id + 1);
        }
        std::vector<uint16_t> slots(ids, 0);
        for (auto& [id, at] : _fields) {
            slots[id] = uint16_t(table - at);
        }
        for (size_t i = slots.size(); i-- > 0;) {
            _push(&slots[i], 2);
        }
        uint16_t table_size = uint16_t(table - _table_end);
        uint16_t vtable_size = uint16_t(4 + 2 * slots.size());
        _push(&table_size, 2);
        _push(&vtable_size, 2);
        Ref vtable = _end();
        int32_t soffset = int32_t(vtable - table);
        // the placeholder's four bytes: reversed, at [table - 4, table)
        uint8_t le[4];
        std::memcpy(le, &soffset, 4);
        for (int k = 0; k < 4; ++k) {
            _bytes[table - 1 - k] = le[k];
        }
        _fields.clear();
        return table;
    }

    auto FbBuilder::create_string(std::string_view s) noexcept -> Ref {
        _max_align = std::max<size_t>(_max_align, 4);
        while ((_bytes.size() + s.size() + 1 + 4) % 4) {
            _bytes.push_back(0);
        }
        _bytes.push_back(0);
        _push(s.data(), s.size());
        uint32_t n = uint32_t(s.size());
        _push(&n, 4);
        return _end();
    }

    auto FbBuilder::create_vector(const void* data, size_t count, size_t width, size_t align) noexcept -> Ref {
        size_t a = std::max<size_t>(align, 4);
        _max_align = std::max(_max_align, a);
        while ((_bytes.size() + count * width) % a) {
            _bytes.push_back(0);
        }
        _push(data, count * width);   // the elements' bytes reversed whole: in order once read
        uint32_t n = uint32_t(count);
        _push(&n, 4);
        return _end();
    }

    auto FbBuilder::create_offsets(const std::vector<Ref>& refs) noexcept -> Ref {
        _align(4);
        for (size_t i = refs.size(); i-- > 0;) {
            uint32_t v = _end() + 4 - refs[i];
            _push(&v, 4);
        }
        uint32_t n = uint32_t(refs.size());
        _push(&n, 4);
        return _end();
    }

    std::string FbBuilder::finish(Ref root) noexcept {
        size_t a = std::max<size_t>(_max_align, 4);
        while ((_bytes.size() + 4) % a) {
            _bytes.push_back(0);
        }
        uint32_t v = _end() + 4 - root;
        _push(&v, 4);
        return std::string(_bytes.rbegin(), _bytes.rend());
    }
}
