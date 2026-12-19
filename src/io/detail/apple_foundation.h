//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#if defined(__APPLE__)

#include <cstddef>

// The Objective-C runtime and the few messages of Foundation that io sends
// (desktop.h: move_to_trash, NSFileManager's trashItemAtURL; system.h:
// NSProcessInfo's operatingSystemVersion), declared here under names of
// their own and bound to the runtime's symbols by asm labels, rather than
// through <objc/runtime.h> and <objc/message.h>, which bring BOOL, YES, NO,
// nil, Nil, Class, SEL and id into every program that includes sgcl/io.h,
// and without Objective-C: a message is objc_msgSend cast to the function
// type of the method, as the runtime's documentation says it must be
// called. Foundation is linked with the library on Apple's systems (CMake);
// a class is looked up by name, so a program linked without it gets a
// failure (ENOTSUP), not an unresolved symbol. tests/io/desktop.cpp holds
// the symbols against the runtime's own (checked against the macOS 26.5
// SDK).
namespace sgcl::inline v1::io::detail::objc {
    using Object = void*;     // id
    using Selector = void*;   // SEL
#if defined(__x86_64__)
    using Bool = signed char; // BOOL: a signed char on x86-64
#else
    using Bool = bool;        // BOOL: bool on arm64
#endif

    extern "C" {
        Object objc_class(const char* name) noexcept __asm__("_objc_getClass");
        Selector objc_selector(const char* name) noexcept __asm__("_sel_registerName");
        void objc_send() noexcept __asm__("_objc_msgSend");
        void* objc_pool_push() noexcept __asm__("_objc_autoreleasePoolPush");
        void objc_pool_pop(void* pool) noexcept __asm__("_objc_autoreleasePoolPop");
#if defined(__x86_64__)
        // lint-rules-grep: ok I12: x86-64 only, held against <objc/message.h> on the x86 machine (untested here)
        void objc_send_struct() noexcept __asm__("_objc_msgSend_stret");   // a structure returned in memory, x86-64 only
#endif
    }

    // A message with the method's type R(Args...): objc_msgSend cast to
    // R(*)(Object, Selector, Args...)
    template<class R, class... Args>
    R send(Object receiver, const char* selector, Args... args) noexcept {
        using Fn = R (*)(Object, Selector, Args...);
        return reinterpret_cast<Fn>(&objc_send)(receiver, objc_selector(selector), args...);
    }

#if defined(__x86_64__)
    template<class R>
    R send_struct(Object receiver, const char* selector) noexcept {
        using Fn = R (*)(Object, Selector);
        return reinterpret_cast<Fn>(&objc_send_struct)(receiver, objc_selector(selector));
    }
#endif

    // An autorelease pool for the scope: the objects Foundation hands back
    // autoreleased are freed at its end
    class Pool {
    public:
        Pool() noexcept
        : _pool(objc_pool_push()) {
        }

        ~Pool() {
            objc_pool_pop(_pool);
        }

        Pool(const Pool&) = delete;
        Pool& operator=(const Pool&) = delete;

    private:
        void* _pool;
    };

    // An NSString of UTF-8 bytes (autoreleased), null when Foundation is
    // not there or the bytes are no UTF-8
    SGCL_API Object string_of(const char* text, size_t size) noexcept;

    // The UTF-8 text of an NSString, valid while the pool lives
    inline const char* chars_of(Object s) noexcept {
        return s ? send<const char*>(s, "UTF8String") : nullptr;
    }
}

#endif
