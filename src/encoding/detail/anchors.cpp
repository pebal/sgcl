//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#include <sgcl/core/detail/value_ops.h>
#include <sgcl/encoding/detail/anchors.h>
#include <src/encoding/detail/kept_way.h>

#include <atomic>
#include <cstddef>
#include <cstdint>

namespace sgcl::inline v1::encoding::detail {
    namespace {
        // The answers of container_class shared by every walk of the
        // process: a slot holds a type's table address with the answer in
        // its low bit (a table is aligned past 2 bytes), written whole and
        // read whole, so a racing reader sees one type's pair or another's,
        // and a miss asks container_class again. A walk asks here only when
        // its own slots miss (a new call's first containers)
        constexpr size_t SharedSlots = 64;
        constinit std::atomic<uintptr_t> shared_classes[SharedSlots] = {};
    }

    bool Anchors::_program(const ValueOps* ops) noexcept {
        const uintptr_t key = reinterpret_cast<uintptr_t>(ops);
        std::atomic<uintptr_t>& slot = shared_classes[(key >> 4) & (SharedSlots - 1)];
        const uintptr_t held = slot.load(std::memory_order_relaxed);
        if ((held & ~uintptr_t(1)) == key) {
            return held & 1;
        }
        const bool program = sgcl::detail::container_class(ops) == sgcl::detail::ContainerClass::program;
        slot.store(key | uintptr_t(program), std::memory_order_relaxed);
        return program;
    }

    void Anchors::_find(size_t k) {
        // from the outermost one in: an anchor's parent is below it,
        // found before it
        for (size_t i = 0; i <= k; ++i) {
            Anchor& a = _anchors.at(i);
            if (a.found == code) {
                continue;
            }
            a.found = code;
            const void* from = a.from;
            if (a.up != None) {
                const Anchor& u = _anchors.at(a.up);
                from = u.place ? static_cast<const char*>(u.place) + a.off : nullptr;
            }
            if (!from) {
                a.place = nullptr;   // what it lies in ended
                continue;
            }
            const ValueOps* o = nullptr;
            switch (a.kind) {
                case Element:
                    a.place = a.index < a.ops->count(from) ? a.ops->element_of(from, a.index, &o) : nullptr;
                    break;
                case Optional:
                    a.place = a.ops->has_value(from) ? a.ops->value(from) : nullptr;
                    break;
                case Held:
                    // the element lies in its node, which the walk holds:
                    // where it stays linked, it is where it was
                    a.place = a.ops->held_in(from, reinterpret_cast<const void*>(a.index)) ? a.place : nullptr;
                    break;
                default:
                    a.place = a.ops->index(from) == a.index ? a.ops->alternative(from, &o) : nullptr;
                    break;
            }
        }
    }

    size_t held_push(Anchors& anchors, AnchorAt at, const void* from, const ValueOps* ops) {
        return anchors.push(at, from, Anchors::Held, ops, 0, nullptr);
    }

    const void* held_anchor(Anchors& anchors, size_t k, const void* node, const void* place) noexcept {
        anchors.truncate(k + 1);
        anchors.set(k, reinterpret_cast<uintptr_t>(node), place);
        return place;
    }
}
