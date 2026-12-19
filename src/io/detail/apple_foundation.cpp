//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/io/detail/apple_foundation.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <src/io/detail/apple_foundation.h>

#include <cstddef>

namespace sgcl::inline v1::io::detail::objc {
#if (defined(__APPLE__))
    Object string_of(const char* text, size_t size) noexcept {
        Object cls = objc_class("NSString");
        if (!cls) {
            return nullptr;
        }
        Object s = send<Object>(cls, "alloc");
        constexpr unsigned long Utf8 = 4;   // NSUTF8StringEncoding
        s = send<Object, const void*, unsigned long, unsigned long>(s, "initWithBytes:length:encoding:", text, size, Utf8);
        return s ? send<Object>(s, "autorelease") : nullptr;
    }
#endif
}
