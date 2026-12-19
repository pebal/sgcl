//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/core/field_list.h and sgcl/core/detail/value_ops.h (DESIGN 570: the compiled library;
// tools/move_bodies.py)
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/json_number.h>
#include <sgcl/core/detail/value_ops.h>
#include <sgcl/core/field_list.h>

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <memory>
#include <string_view>

namespace sgcl::inline v1 {
    namespace detail {
        auto FieldFrames::at(uint32_t depth) -> field_list& {
            while (_frames.size() <= depth) {
                _frames.push_back(std::make_unique<field_list>());
            }
            return *_frames[depth];
        }

        std::unique_ptr<uint32_t[]> make_name_index(MapperTable& t) {
            if (t.count < 8) {
                return nullptr;
            }
            uint32_t n = 16;
            while (n < t.count * 2) {
                n *= 2;
            }
            auto slots = std::make_unique<uint32_t[]>(n);
            for (uint32_t e = 0; e < t.count; ++e) {
                for (uint64_t i = NameIndex::hash(t.entries[e].name);; ++i) {
                    uint32_t& s = slots[i & (n - 1)];
                    if (!s) {
                        s = e + 1;
                        break;
                    }
                }
            }
            t.index.slots = slots.get();
            t.index.mask = n - 1;
            return slots;
        }

        namespace {
            [[noreturn]] void field_outside(const char* type, std::string_view field) noexcept {
                std::fprintf(stderr, "sgcl: describe() of %s adds \"%.*s\", which is not a member of the object; a type's fields are its own members\n",
                             type, int(field.size()), field.data());
                std::fflush(stderr);
                std::terminate();
            }

            // The bytes of n values of T at the end of a block being laid out
            template<class T>
            size_t place(size_t& at, size_t n) noexcept {
                at = (at + alignof(T) - 1) & ~(alignof(T) - 1);
                const size_t r = at;
                at += n * sizeof(T);
                return r;
            }
        }

        void DefaultTable::_finish(field_list& list, const ValueOps* record, size_t size) {
            const MapperTable& t = FieldAccess::table(list, record);
            for (const MapperEntry& e : t) {
                if (e.offset < 0 || size_t(e.offset) >= size) {
                    field_outside(record->type, e.name);
                }
            }
            if (t.unknown != NoUnknown && (t.unknown < 0 || size_t(t.unknown) >= size)) {
                field_outside(record->type, "keep_unknown");
            }
            // one block of the exact size: the entries, the names, the
            // numbers, the constraints (the list itself is about 2 KB)
            size_t at = 0;
            const size_t entries = place<MapperEntry>(at, t.count);
            const size_t names = place<const char*>(at, list._names.size());
            const size_t numbers = place<uint32_t>(at, list._numbers.size());
            const size_t constraints = place<FieldConstraint>(at, list._constraints.size());
            _block = std::make_unique<std::byte[]>(at ? at : 1);
            std::byte* b = _block.get();
            copy_bytes(b + entries, t.entries, t.count * sizeof(MapperEntry));
            copy_bytes(b + names, t.names, list._names.size() * sizeof(const char*));
            copy_bytes(b + numbers, t.numbers, list._numbers.size() * sizeof(uint32_t));
            copy_bytes(b + constraints, t.constraints, list._constraints.size() * sizeof(FieldConstraint));
            _table = t;
            _table.entries = reinterpret_cast<const MapperEntry*>(b + entries);
            _table.names = reinterpret_cast<const char* const*>(b + names);
            _table.numbers = reinterpret_cast<const uint32_t*>(b + numbers);
            _table.constraints = reinterpret_cast<const FieldConstraint*>(b + constraints);
            _index = make_name_index(_table);
        }

        bool table_plain(const MapperTable& t) noexcept {
            if ((t.record && t.record->per_object) || t.value_form) {
                return false;
            }
            for (const MapperEntry& e : t) {
                // an entry read or written through a function is the
                // program's getter or setter (the library's own reader of
                // another offset counted with them); one in place, a view
                // of its own included, answers by its type
                if (!e.ops || e.ops->calls_program || (e.flags & (GetsThrough | SetsThrough))) {
                    return false;
                }
            }
            return true;
        }

        bool literal_is_integral(std::string_view lit) noexcept {
            Decimal d = decimal_of(lit);
            std::string_view b = d.fraction;
            while (!b.empty() && b.back() == '0') {
                b.remove_suffix(1);
            }
            int64_t shift = d.exponent - int64_t(b.size());
            if (shift >= 0) {
                return true;
            }
            // the digits a b must end with -shift zeros
            std::string_view a = d.integer;
            size_t zeros = 0;
            if (b.empty()) {
                for (size_t i = a.size(); i > 0 && a[i - 1] == '0'; --i) {
                    ++zeros;
                }
                bool all_zero = zeros == a.size();
                return all_zero || int64_t(zeros) >= -shift;
            }
            return false;
        }
    }
}
