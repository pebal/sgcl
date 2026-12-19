//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#if defined(_WIN32)

// The two system calls behind crypto::random on Windows (drbg.cpp, the
// bodies of sgcl/crypto/detail/drbg.h): BCryptGenRandom of bcrypt.dll, the
// system's preferred generator, which seeds and reseeds the generator, and
// GetTickCount64 of kernel32.dll, the clock of the reseed by time (it counts
// time asleep). Declared here rather than through windows.h and bcrypt.h,
// which no header of sgcl/ includes (RULES 5, "Platform headers"; DESIGN
// 306), written to the pattern of sgcl/io/detail/win_mapping.h: the SDK's
// declarations type for type (NTSTATUS is long, ULONG unsigned long, PUCHAR
// unsigned char*, BCRYPT_ALG_HANDLE void*, ULONGLONG unsigned long long), so
// that they name the same functions as the SDK's headers and a unit that
// includes those too sees no conflict; the constant is a copy. bcrypt.h
// declares its functions without dllimport, kernel32's headers with it
// (WINBASEAPI), and so do these. tests/crypto/random.cpp holds them against
// windows.h and bcrypt.h on Windows: the constant and the sizes by
// static_assert, the functions one entity with the SDK's (their types the
// same, their addresses equal). Written 2026-10-31 from the Windows
// documentation of BCryptGenRandom (bcrypt.h) and GetTickCount64
// (sysinfoapi.h); compile-checked only (clang -target x86_64-pc-windows-msvc
// -fsyntax-only), never compiled with the SDK nor run: UNTESTED until the
// Windows machine of the platform matrix names the SDK it was checked with.
namespace sgcl::inline v1::crypto::detail::win {
    using Ntstatus = long;
    using Ulong = unsigned long;
    using Ulonglong = unsigned long long;

    extern "C" {
        Ntstatus __stdcall BCryptGenRandom(void* algorithm, unsigned char* buffer, Ulong size, Ulong flags);
        __declspec(dllimport) Ulonglong __stdcall GetTickCount64();
    }

    inline constexpr Ulong BcryptUseSystemPreferredRng = 0x00000002;   // BCRYPT_USE_SYSTEM_PREFERRED_RNG

    // BCRYPT_SUCCESS: a status that is no error (the success and the
    // informational codes, both of them not negative)
    constexpr bool bcrypt_success(Ntstatus status) noexcept {
        return status >= 0;
    }
}

#pragma comment(lib, "bcrypt")

#endif
