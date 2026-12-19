//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/core/detail/placement.h (box, box_ptr, frame_ptr: DESIGN 600)
#include <sgcl/core/detail/heap.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/placement.h>
#include <sgcl/core/detail/page.h>
#include <sgcl/core/detail/thread.h>

#include <cstring>
#include <typeinfo>

namespace sgcl::inline v1::detail {
    bool traced_place_slow(const void* p) noexcept {
        return sweeping && on_this_stack(p);
    }

    namespace {
#if defined(__GNUC__) && !defined(_MSC_VER)
        // The class type_info kinds of the Itanium C++ ABI (2.9.5), told
        // apart by their vtables, taken from type_infos of a known kind:
        // __si_class_type_info (one public non-virtual base at offset 0),
        // the base's type_info after std::type_info's two words;
        // __vmi_class_type_info, after them a flags and a count word
        // (unsigned int each) and the bases, two words each, the base's
        // type_info first
        struct ProbeBase {};
        struct ProbeOther {};
        struct ProbeSingle : ProbeBase {};
        struct ProbeMultiple
        : ProbeBase
        , ProbeOther {};

        const void* vtable_of(const std::type_info& t) noexcept {
            const void* v;
            std::memcpy(&v, static_cast<const void*>(&t), sizeof(v));   // the vtable word is what is read
            return v;
        }

        const std::type_info* word_at(const std::type_info& t, size_t offset) noexcept {
            const std::type_info* w;
            std::memcpy(&w, (const char*)&t + offset, sizeof(w));
            return w;
        }

        // Each step compared by same_type, never ==: in a shared build the
        // object's typeinfo, and the bases' it names, are those of the image
        // that made it, another object than the caller's typeinfo of the
        // same type (DESIGN 904, 908)
        bool derives_from(const std::type_info& d, const std::type_info& b, int depth = 0) noexcept {
            if (same_type(d, b)) {
                return true;
            }
            if (depth > 64) {
                return false;
            }
            static const void* single = vtable_of(typeid(ProbeSingle));
            static const void* multiple = vtable_of(typeid(ProbeMultiple));
            auto v = vtable_of(d);
            constexpr size_t head = 2 * sizeof(void*);   // std::type_info: the vtable, the name
            if (v == single) {
                return derives_from(*word_at(d, head), b, depth + 1);
            }
            if (v == multiple) {
                unsigned count;
                std::memcpy(&count, (const char*)&d + head + sizeof(unsigned), sizeof(count));
                for (unsigned i = 0; i < count; ++i) {
                    if (derives_from(*word_at(d, head + 2 * sizeof(unsigned) + i * 2 * sizeof(void*)), b, depth + 1)) {
                        return true;
                    }
                }
            }
            return false;
        }
#else
        bool derives_from(const std::type_info&, const std::type_info&) noexcept {
            return false;
        }
#endif
    }

    bool sliced_in_heap(const void* p, const std::type_info& t) noexcept {
        if (!p || !Heap::contains(p)) {
            return false;
        }
        auto page = Page::page_of(p);
        if (page->metadata->is_array) {
            return false;
        }
        if (page->pointer_of(page->index_of(p)) != p) {
            return false;   // inside an object: a member at an offset
        }
        const std::type_info& object = page->metadata->type_info;
        return !same_type(object, t) && derives_from(object, t);
    }
}
