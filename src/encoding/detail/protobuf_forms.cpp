//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#include <sgcl/core/detail/os.h>   // SGCL_INLINE_HOT
#include <sgcl/core/detail/value_ops.h>
#include <sgcl/core/mapper.h>
#include <sgcl/encoding/protobuf.h>
#include <src/encoding/detail/protobuf_forms.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>

namespace sgcl::inline v1::encoding::detail {
    constinit std::atomic<uintptr_t> pb_forms_known[PbFormsRoom] = {};
    static_assert(alignof(MapperTable) >= 2);   // the place's lowest bit

    namespace {
        // The views a look puts in force, taken back at its end
        class Pushed {
        public:
            explicit Pushed(ViewSet& views) noexcept
            : _views(views) {
            }

            Pushed(const Pushed&) = delete;
            Pushed& operator=(const Pushed&) = delete;

            ~Pushed() {
                for (; _n; --_n) {
                    _views.pop();
                }
            }

            void push(const ValueOps* of, const MapperTable* table) noexcept {
                _n += _views.push(of, table);
            }

        private:
            ViewSet& _views;
            size_t _n = 0;
        };

        // Whether an entry's field is seen to have a form without putting
        // its view in force: a number, an enum, a text or a message with no
        // view over it, alone or one level inside a container, an optional
        // or a pointer, or one of the first three under the entry's own value
        // form that gives such a value; called per field of a message under
        // views, whose tables are not noted (pb_look_at_fields)
        SGCL_INLINE_HOT bool plain_field(const ViewSet& views, const MapperTable& list, const MapperEntry& f) noexcept {
            const ValueOps* ops = f.flags & GetsThrough ? list.accessors[f.accessor - 1].value_ops : f.ops;
            switch (ops->kind) {
                case ValueKind::optional:
                case ValueKind::pointer:
                case ValueKind::sequence:
                case ValueKind::fixed:
                case ValueKind::set:
                case ValueKind::map:
                    ops = ops->inner();
                    break;
                default:
                    break;
            }
            const bool one = ops->kind <= ValueKind::enumeration;
            if (f.numbers_count || !(one || ops->kind == ValueKind::record)) {
                return false;
            }
            if (!(f.flags & Viewed)) {
                return !views.find(ops);
            }
            const MapperAccessor& a = list.accessors[f.accessor - 1];
            if (!one || a.view_of != ops || !a.view) {
                return false;
            }
            const MapperAccessor* form = a.view->value_form;
            return !form || !form->get || (form->value_ops->kind <= ValueKind::enumeration && !views.find(form->value_ops));
        }
    }

    static_assert(ValueKind::boolean < ValueKind::enumeration && ValueKind::text < ValueKind::enumeration && ValueKind::optional > ValueKind::enumeration);   // plain_field

    const char* pb_no_single(ViewSet& views, const ValueOps* ops) {
        Pushed pushed(views);
        // the levels of optionals, pointers and value forms of one value:
        // bounded by its C++ type and by the views in force, each form met
        // once (its type plainly over its own value)
        for (;;) {
            if (ops->kind == ValueKind::optional || ops->kind == ValueKind::pointer) {
                ops = ops->inner();
                continue;
            }
            if (!views.empty()) [[unlikely]] {
                if (const MapperAccessor* a = pb_value_form(views, ops, false)) {
                    pushed.push(ops, nullptr);
                    ops = a->value_ops;
                    continue;
                }
            }
            switch (ops->kind) {
                case ValueKind::sequence:
                case ValueKind::fixed:
                case ValueKind::set:
                    return ops->bytes ? nullptr : PbRepeatedInside;
                case ValueKind::map:
                    return PbMapInside;
                case ValueKind::tuple:
                    return "a pair or a tuple, which protobuf has no form for";
                case ValueKind::variant:
                    return "a variant that is no oneof()";
                case ValueKind::json:
                case ValueKind::custom_json:
                    return "a value of its own JSON, which protobuf has no form for";
                default:
                    return nullptr;   // a number, an enum, a text, a message (looked at when it is written)
            }
        }
    }

    const char* pb_no_field(ViewSet& views, const MapperTable& list, const MapperEntry& f) {
        Pushed pushed(views);
        if (f.flags & Viewed) {
            const MapperAccessor& a = list.accessors[f.accessor - 1];
            pushed.push(a.view_of, a.view);
        }
        const ValueOps* ops = f.flags & GetsThrough ? list.accessors[f.accessor - 1].value_ops : f.ops;
        const bool through = ops->kind == ValueKind::optional || ops->kind == ValueKind::pointer;
        if (through && ops->inner()->kind == ValueKind::variant) {
            return f.numbers_count ? nullptr : pb_no_single(views, ops);
        }
        if (f.numbers_count) {
            return "oneof() of a field that is no optional<variant>";
        }
        switch (ops->kind) {
            case ValueKind::sequence:
            case ValueKind::fixed:
            case ValueKind::set:
            case ValueKind::map:
                return pb_no_single(views, ops->bytes ? ops : ops->inner());   // bytes; else each element, each value
            default:
                return pb_no_single(views, ops);
        }
    }

    void pb_refuse_field(const char* call, const MapperTable& list, std::string_view name, const char* why) {
        std::string words(call);
        words += ": the field \"";
        words += name;
        words += "\" of ";
        words += list.record && *list.record->type ? list.record->type : "a message";
        words += ": ";
        words += why;
        throw std::invalid_argument(words);
    }

    bool pb_look_at_fields(const char* call, const MapperTable& t, const ValueOps* record, ViewSet& views) {
        // a default table of no view: its answer kept, and looked for past
        // the first place (pb_check_fields)
        const bool kept = views.empty() && !record->per_object && !t.view;
        const size_t at = pb_forms_place(&t);
        const uintptr_t mine = reinterpret_cast<uintptr_t>(&t);
        if (kept) {
            for (size_t i = 1; i < PbFormsProbes; ++i) {
                const uintptr_t known = pb_forms_known[(at + i) % PbFormsRoom].load(std::memory_order_relaxed);
                if ((known & ~uintptr_t(1)) == mine) {
                    return known & 1;
                }
            }
        }
        uint32_t last = 0;
        bool ordered = true;
        for (const MapperEntry& f : t) {
            if ((f.number || f.numbers_count) && !(f.flags & NoGet)) {
                ordered &= !f.numbers_count && f.number >= last;
                last = f.number;
                if (plain_field(views, t, f)) [[likely]] {
                    continue;
                }
                if (const char* why = pb_no_field(views, t, f)) [[unlikely]] {
                    pb_refuse_field(call, t, f.name, why);
                }
            }
        }
        if (kept) {
            for (size_t i = 0; i < PbFormsProbes; ++i) {
                uintptr_t none = 0;
                auto& place = pb_forms_known[(at + i) % PbFormsRoom];
                if (place.compare_exchange_strong(none, mine | uintptr_t(ordered), std::memory_order_relaxed) || (none & ~uintptr_t(1)) == mine) {
                    break;
                }
            }
        }
        return ordered;
    }
}
