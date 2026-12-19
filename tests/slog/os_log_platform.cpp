//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The rule for platform headers: sgcl/slog/os_log.h declares what
// slog::os_log_handler calls on macOS (os_log_create, os_log_type_enabled,
// and _os_log_impl, the one function the SDK's os_log_with_type macro
// expands to, with the image's __dso_handle) under names of its own, bound
// by asm labels to the system's symbols, rather than through <os/log.h>; and
// src/slog/os_log.cpp does what the macro does: the format string in the
// section __TEXT,__oslogstring, the buffer __builtin_os_log_format makes, the
// call. This file includes the SDK's header (a test may) and holds the
// declarations against it: each function the same symbol and the same type
// as the calling convention passes it (tests/common/platform_abi.h), the log
// types the SDK's values, the handle's size, __dso_handle the same object
// (the mach header of the image that names it). And it holds the macro
// against the library's call, as far as a test can: the macro, its function
// renamed to a capture of this file before <os/log.h> is included (a source
// compiled without the precompiled headers, tests/CMakeLists.txt), is seen
// calling a function of _os_log_impl's declaration with the image's
// __dso_handle, the log and the type it was given, a format string that lies
// in the image's __TEXT,__oslogstring, and the buffer and size
// __builtin_os_log_format makes for the format's one public string, the
// buffer the library builds for "%{public}s"; and the library's own
// "%{public}s" lies in __TEXT,__oslogstring of the image that holds its
// code. What no test here holds: the bytes the library's compiled call hands
// the system at run time (a call within the test's own image cannot be
// interposed); tests/slog/additions.cpp (SlogOsLog_Tests.IntoTheSystemsLog)
// reads the records back with `log show`, the text shown, not <private>.
// Checked against the macOS 26.5 SDK (Xcode's MacOSX.sdk).
#if defined(__APPLE__)

// the macro's call, to the capture below (the SDK's declaration of
// _os_log_impl declares the capture, with its type); defined to the end of
// the file, where os_log_with_type expands
#define _os_log_impl sgcl_test_os_log_capture
#include <os/log.h>

#include <gtest/gtest.h>

#include <sgcl/slog/os_log.h>
#include <tests/common/platform_abi.h>

#include <cstdint>
#include <cstring>
#include <dlfcn.h>
#include <mach-o/getsect.h>
#include <mach-o/loader.h>
#include <string_view>
#include <type_traits>
#include <vector>

namespace apple_log = sgcl::slog::detail::apple_log;
namespace shape = sgcl_test::abi;

namespace {
    // What the macro handed the function it calls
    struct Captured {
        int calls = 0;
        const void* dso = nullptr;
        const void* log = nullptr;
        uint8_t type = 0xff;
        const char* format = nullptr;
        uintptr_t buffer_address = 0;
        std::vector<uint8_t> buffer;
        uint32_t size = 0;
    };

    Captured captured;
}

extern "C" void sgcl_test_os_log_capture(void* dso, os_log_t log, os_log_type_t type, const char* format, uint8_t* buf, uint32_t size) {
    ++captured.calls;
    captured.dso = dso;
    captured.log = log;
    captured.type = uint8_t(type);
    captured.format = format;
    captured.buffer_address = reinterpret_cast<uintptr_t>(buf);
    captured.buffer.assign(buf, buf + size);
    captured.size = size;
}

// the types and the constants
static_assert(sizeof(apple_log::Log) == sizeof(os_log_t));
static_assert(std::is_same_v<std::underlying_type_t<os_log_type_t>, uint8_t>);
static_assert(apple_log::TypeDefault == OS_LOG_TYPE_DEFAULT);
static_assert(apple_log::TypeInfo == OS_LOG_TYPE_INFO);
static_assert(apple_log::TypeDebug == OS_LOG_TYPE_DEBUG);
static_assert(apple_log::TypeError == OS_LOG_TYPE_ERROR);
static_assert(apple_log::TypeFault == OS_LOG_TYPE_FAULT);

// the functions' types; _os_log_impl's is the SDK's declaration of the capture
static_assert(shape::same_function(&apple_log::sgcl_os_log_create, &::os_log_create));
static_assert(shape::same_function(&apple_log::sgcl_os_log_type_enabled, &::os_log_type_enabled));
static_assert(shape::same_function(&apple_log::sgcl_os_log_impl, &::sgcl_test_os_log_capture));

namespace {
    // The section of the image holding `address`: its bytes
    std::string_view section_of(const void* address, const char* segment, const char* section) {
        Dl_info info = {};
        if (!::dladdr(address, &info) || !info.dli_fbase) {
            return {};
        }
        unsigned long size = 0;
        const uint8_t* data = ::getsectiondata(static_cast<const mach_header_64*>(info.dli_fbase), segment, section, &size);
        return data ? std::string_view(reinterpret_cast<const char*>(data), size) : std::string_view();
    }

    // Whether the section's NUL-ended strings include `text` as a whole one
    bool holds_string(std::string_view section, std::string_view text) {
        size_t at = 0;
        while (at < section.size()) {
            const size_t end = section.find('\0', at);
            const std::string_view s = section.substr(at, end == std::string_view::npos ? std::string_view::npos : end - at);
            if (s == text) {
                return true;
            }
            if (end == std::string_view::npos) {
                break;
            }
            at = end + 1;
        }
        return false;
    }
}

// Every declaration the system's symbol; __dso_handle the image's header
TEST(SlogOsLogPlatform_Tests, TheDeclarationsAreTheSdks) {
    EXPECT_TRUE(shape::same_symbol(&apple_log::sgcl_os_log_create, &::os_log_create, "os_log_create"));
    EXPECT_TRUE(shape::same_symbol(&apple_log::sgcl_os_log_type_enabled, &::os_log_type_enabled, "os_log_type_enabled"));
    // _os_log_impl, named here only by the library (the SDK's name is the capture's in this file)
    const void* volatile ours = reinterpret_cast<const void*>(&apple_log::sgcl_os_log_impl);
    const void* system = ::dlsym(RTLD_DEFAULT, "_os_log_impl");
    ASSERT_NE(system, nullptr);
    EXPECT_EQ(ours, system);
    // ___dso_handle, which the linker gives each image (no symbol dlsym finds): the
    // SDK's object, the mach header of the image that names it
    const void* volatile mine = &apple_log::sgcl_dso_handle;
    const void* volatile sdk = &__dso_handle;
    EXPECT_EQ(mine, sdk);
    Dl_info info = {};
    ASSERT_NE(::dladdr(reinterpret_cast<const void*>(&section_of), &info), 0);
    EXPECT_EQ(mine, info.dli_fbase);
    EXPECT_EQ(static_cast<const mach_header_64*>(info.dli_fbase)->magic, MH_MAGIC_64);
}

// The macro's call against the library's: the function, the image's
// __dso_handle, the log and the type, the format in __TEXT,__oslogstring,
// the buffer and its size
TEST(SlogOsLogPlatform_Tests, TheMacrosCallIsTheLibrarys) {
    os_log_t log = ::os_log_create("com.sgcl.tests", "os_log_platform");
    ASSERT_NE(log, nullptr);
    EXPECT_EQ(static_cast<void*>(log), apple_log::sgcl_os_log_create("com.sgcl.tests", "os_log_platform"));   // one log a pair
    ASSERT_TRUE(apple_log::sgcl_os_log_type_enabled(log, apple_log::TypeError));
    const char* text = "a text of the program's";
    captured = {};
    // a format of this file's own (the library's "%{public}s" is looked for
    // in the section below): the same one public string, so the same buffer
    os_log_with_type(log, OS_LOG_TYPE_ERROR, "os_log_platform: %{public}s", text);
    ASSERT_EQ(captured.calls, 1);

    EXPECT_EQ(captured.dso, static_cast<const void*>(&__dso_handle));
    EXPECT_EQ(captured.dso, static_cast<const void*>(&apple_log::sgcl_dso_handle));
    EXPECT_EQ(captured.log, static_cast<const void*>(log));
    EXPECT_EQ(captured.type, apple_log::TypeError);
    EXPECT_STREQ(captured.format, "os_log_platform: %{public}s");
    const std::string_view here = section_of(reinterpret_cast<const void*>(&section_of), "__TEXT", "__oslogstring");
    ASSERT_FALSE(here.empty());
    EXPECT_GE(captured.format, here.data());
    EXPECT_LT(captured.format, here.data() + here.size());
    EXPECT_EQ(captured.buffer_address % 16, 0u);   // _Alignas(16), as the library's alignas(16)

    // the library's buffer: __builtin_os_log_format over "%{public}s" and the text
    alignas(16) uint8_t library[__builtin_os_log_format_buffer_size("%{public}s", text)];
    __builtin_os_log_format(library, "%{public}s", text);
    EXPECT_EQ(captured.size, uint32_t(sizeof library));
    ASSERT_EQ(captured.buffer.size(), sizeof library);
    EXPECT_EQ(std::memcmp(captured.buffer.data(), library, sizeof library), 0);
    // what the buffer says (os_log's format of arguments, as clang writes
    // it): no private item, one argument, a public string of a pointer's size
    // holding the text's address
    ASSERT_GE(sizeof library, 2u + 2u + sizeof(void*));
    EXPECT_EQ(library[1], 1);                    // one argument
    EXPECT_EQ(library[3], sizeof(void*));        // its size
    const void* pointer = nullptr;
    std::memcpy(&pointer, library + 4, sizeof pointer);
    EXPECT_EQ(pointer, static_cast<const void*>(text));

    // the library's own format: a whole string of __TEXT,__oslogstring in the
    // image that holds its code (this program's, or the shared library's)
    const std::string_view library_section = section_of(reinterpret_cast<const void*>(&apple_log::write), "__TEXT", "__oslogstring");
    ASSERT_FALSE(library_section.empty());
    EXPECT_TRUE(holds_string(library_section, "%{public}s"));
}

#endif
