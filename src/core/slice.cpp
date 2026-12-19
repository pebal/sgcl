//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/core/slice.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/maker.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/unique_ptr.h>

#include <atomic>
#include <cstddef>
#include <stdexcept>
#include <typeinfo>
#include <utility>

namespace sgcl::inline v1 {
    namespace detail {
        slice<const byte> copy_into_slice(span<const byte> b) noexcept {
            const size_t n = b.size();
            if (n == 0) {
                return slice<const byte>();
            }
            unique_ptr<byte> buffer(Maker<byte[]>::make_tracked_data(n));
            copy_bytes(buffer.get(), b.data(), n);
            tracked_ptr<byte> owner(std::move(buffer));
            return slice<const byte>(owner, owner.get(), owner.get() + n);
        }

        void throw_slice_without_owner() {
            throw std::invalid_argument("sgcl::slice: elements without an owner");
        }

        constinit std::atomic<const std::type_info*> outside_owner_types[8] = {};

        bool is_outside_owner(const std::type_info& t) noexcept {
            for (auto& slot : outside_owner_types) {
                const std::type_info* seen = slot.load(std::memory_order_acquire);
                if (!seen) {
                    return false;
                }
                if (*seen == t) {
                    return true;
                }
            }
            return true;
        }
    }

    bool detail::note_outside_owner(const std::type_info& t) noexcept {
        for (auto& slot : outside_owner_types) {
            const std::type_info* seen = slot.load(std::memory_order_acquire);
            while (!seen) {
                if (slot.compare_exchange_weak(seen, &t, std::memory_order_acq_rel, std::memory_order_acquire)) {
                    return true;
                }
            }
            if (*seen == t) {
                return true;
            }
        }
        return true;   // the table full: the later checks of that type's slices are not made
    }
}
