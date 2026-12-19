//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): FlatBuffers' binary format
// (the format's description, "FlatBuffers internals"), read and written.
// Reading is checked at every step: a table's vtable, a field's place, an
// offset's target, a vector's or string's length are each held to the
// buffer before anything is read through them, so a buffer of any bytes
// reads as absent fields or a refusal, never past its end; a walk counts
// the tables it opens against a budget the caller sizes by the buffer (a
// DAG of shared tables would otherwise be walked exponentially). Writing
// builds back to front, as the format's offsets point forward.
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::encoding::detail {
    class FbBuffer {
    public:
        FbBuffer() noexcept = default;

        FbBuffer(const uint8_t* data, size_t size, uint64_t budget) noexcept
        : _p(data), _n(size), _budget(budget) {
        }

        const uint8_t* data() const noexcept {
            return _p;
        }

        size_t size() const noexcept {
            return _n;
        }

        // Whether [at, at + n) lies inside
        bool inside(uint64_t at, uint64_t n) const noexcept {
            return at <= _n && n <= _n - at;
        }

        template<class T>
        T load(uint64_t at) const noexcept {
            T v;
            std::memcpy(&v, _p + at, sizeof(T));   // a fixed size: the format's little-endian scalars
            return v;
        }

        // A table opened: false when the budget of tables is spent
        bool spend() noexcept {
            if (_budget == 0) {
                return false;
            }
            --_budget;
            return true;
        }

        bool failed = false;   // a step that left the buffer or broke the format

    private:
        const uint8_t* _p = nullptr;
        size_t _n = 0;
        uint64_t _budget = 0;
    };

    class FbTable;

    // A vector: its elements at `at`, each `width` bytes (an offset's 4 for
    // vectors of tables and strings)
    class FbVector {
    public:
        FbVector() noexcept = default;

        FbVector(FbBuffer* b, uint64_t at, uint32_t count, uint32_t width) noexcept
        : _b(b), _at(at), _count(count), _width(width) {
        }

        uint32_t size() const noexcept {
            return _count;
        }

        template<class T>
        T scalar(uint32_t i) const noexcept {
            return _b->load<T>(_at + uint64_t(i) * _width);
        }

        // Element i of a vector of structs: its place
        uint64_t place(uint32_t i) const noexcept {
            return _at + uint64_t(i) * _width;
        }

        // A struct's member: the scalar at a byte of element i (inside the element's width)
        template<class T>
        T member(uint32_t i, uint32_t byte) const noexcept {
            return _b->load<T>(place(i) + byte);
        }

        FbTable table(uint32_t i) const noexcept;

        bool string(uint32_t i, std::string_view& out) const noexcept;

        explicit operator bool() const noexcept {
            return _b != nullptr;
        }

    private:
        FbBuffer* _b = nullptr;
        uint64_t _at = 0;
        uint32_t _count = 0;
        uint32_t _width = 0;
    };

    class FbTable {
    public:
        FbTable() noexcept = default;

        // The table an offset at `ref` points to; an absent table (and the
        // buffer marked failed) when anything of it lies outside
        static FbTable at_offset(FbBuffer& b, uint64_t ref) noexcept;

        // The root table of a buffer
        static FbTable root(FbBuffer& b) noexcept {
            return at_offset(b, 0);
        }

        explicit operator bool() const noexcept {
            return _b != nullptr;
        }

        // A field's place in the table, 0 when it is absent (or outside: failed)
        uint64_t field(uint32_t id, uint32_t width) const noexcept;

        template<class T>
        T scalar(uint32_t id, T fallback) const noexcept {
            uint64_t at = field(id, sizeof(T));
            return at ? _b->load<T>(at) : fallback;
        }

        FbTable table(uint32_t id) const noexcept;

        // A vector of elements of `width` bytes
        FbVector vector(uint32_t id, uint32_t width) const noexcept;

        bool string(uint32_t id, std::string_view& out) const noexcept;

        // A struct field: its place (0: absent)
        uint64_t structure(uint32_t id, uint32_t size) const noexcept {
            return field(id, size);
        }

        FbBuffer* buffer() const noexcept {
            return _b;
        }

    private:
        FbBuffer* _b = nullptr;
        uint64_t _at = 0;
        uint64_t _vtable = 0;
        uint16_t _vtable_size = 0;
        uint16_t _table_size = 0;
    };

    // A buffer built back to front: values pushed are placed before what
    // was pushed earlier; an object's reference is its distance from the end
    class FbBuilder {
    public:
        using Ref = uint32_t;   // the offset from the buffer's end (0: none)

        // A table begun; its fields added; ended: its reference
        void start_table() noexcept;

        template<class T>
        void add_scalar(uint32_t id, T v) noexcept {
            _align(sizeof(T));
            _push(&v, sizeof(T));
            _field(id);
        }

        void add_offset(uint32_t id, Ref target) noexcept;

        void add_struct(uint32_t id, const void* data, size_t size, size_t align) noexcept;

        Ref end_table() noexcept;

        Ref create_string(std::string_view s) noexcept;

        // A vector of scalars or structs (each `width` bytes, aligned `align`)
        Ref create_vector(const void* data, size_t count, size_t width, size_t align) noexcept;

        Ref create_offsets(const std::vector<Ref>& refs) noexcept;

        // The finished buffer, its root the table given
        std::string finish(Ref root) noexcept;

    private:
        void _push(const void* p, size_t n) noexcept;
        void _align(size_t n) noexcept;
        void _field(uint32_t id) noexcept;
        uint32_t _end() const noexcept {
            return uint32_t(_bytes.size());
        }

        std::vector<uint8_t> _bytes;     // reversed: _bytes[0] is the buffer's last byte
        size_t _max_align = 1;
        uint32_t _table_end = 0;
        std::vector<std::pair<uint32_t, uint32_t>> _fields;   // a field's id and its place from the end
    };
}
