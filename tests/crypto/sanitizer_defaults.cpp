//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The address sanitizer's default suppressions of tests_crypto and
// tests_crypto_portable (both compile every unit of tests/crypto/), so that
// every address sanitizer build of them carries it without an environment
// variable (DESIGN 1112). One report is hidden, nothing wider: Apple's
// Security framework writes past a 1-byte keychain block it allocated itself
// (SensitiveAllocator::free -> memset_s), reached from keyring_os::get
// (src/crypto/keyring_platform.cpp) when Crypto_Keyring.TheKeychain reads its
// empty item back. System code, not the library's: reported under the Homebrew
// clang sanitizer runtime (agent-asan), not under Apple clang's in the stage
// close's address sanitizer run. The pattern names that frame of the framework
// alone; every other report of the programs stays. No other default
// (detect_leaks and the rest are the runs' own)
#include <sgcl/core/detail/os.h>

#if defined(SGCL_ASAN)
extern "C" const char* __asan_default_suppressions() {
    return "interceptor_via_fun:*SensitiveAllocator*\n";
}
#endif
