//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/core/detail/pointer.h that are neither hot nor short
// (DESIGN 572: compile time)
#include <sgcl/core/detail/array_base.h>
#include <sgcl/core/detail/page.h>
#include <sgcl/core/detail/pointer.h>
#include <sgcl/core/detail/thread.h>

#include <atomic>
#include <cstddef>

namespace sgcl::inline v1::detail {

    size_t Pointer::object_size(const void* p) noexcept {
        if (p) {
            auto& metadata = detail::Page::metadata_of(p);
            if (metadata.is_array) {
                auto array = (detail::ArrayBase*)Page::base_address_of(p);
                auto metadata = array->metadata;
                return metadata->object_size;
            } else {
#if defined(SGCL_ASAN)
                return metadata.user_size;   // the type's size, not its slot with the redzone (page_info.h: SlotSize)
#else
                return metadata.object_size;
#endif
            }
        }
        return 0;
    }

    void Pointer::_construct_slow(const void* p) noexcept {
        ensure_thread_registered();
        _ptr.store(const_cast<void*>(p), std::memory_order_relaxed);
        _update(p);
    }
}
