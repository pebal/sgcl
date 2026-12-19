//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/core/detail/header_slab.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/detail/header_slab.h>
#include <sgcl/core/detail/os.h>

#include <mutex>
#include <new>

namespace sgcl::inline v1::detail {
    SGCL_NOINLINE void HeaderSlab::alloc(void** out, unsigned count) {
        std::lock_guard<std::mutex> lock(_mutex);
        for (unsigned i = 0; i < count; ++i) {
            out[i] = _alloc_locked();
        }
    }

    SGCL_NOINLINE void HeaderSlab::free(void* p) noexcept {
        std::lock_guard<std::mutex> lock(_mutex);
        auto node = (Node*)p;
        node->next = _free;
        _free = node;
        _poison(node);
    }

    SGCL_NOINLINE void HeaderSlab::free_chain(void* first, void* last) noexcept {
        std::lock_guard<std::mutex> lock(_mutex);
        ((Node*)last)->next = _free;
        _free = (Node*)first;
#if defined(SGCL_ASAN)
        for (auto node = (Node*)first; ; node = node->next) {
            _poison(node);
            if (node == (Node*)last) {
                break;
            }
        }
#endif
    }

    void* HeaderSlab::_alloc_locked() {
        if (_free) {
            auto node = _free;
            _free = node->next;
#if defined(SGCL_ASAN)
            SGCL_ASAN_UNPOISON(node, _size);
#endif
            return node;
        }
        if (_left < _size) {
            auto bytes = _size > BlockSize ? _size : BlockSize;
            _next = (char*)::operator new(bytes, std::align_val_t(Alignment));
            _left = bytes;
        }
        auto p = _next;
        _next += _size;
        _left -= _size;
        return p;
    }

    void* HeaderSlab::alloc() {
        std::lock_guard<std::mutex> lock(_mutex);
        return _alloc_locked();
    }
}
