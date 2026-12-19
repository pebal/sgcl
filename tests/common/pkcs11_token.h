//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The PKCS #11 test token (tests/crypto/pkcs11_token/token.cpp: OpenSSL's
// cryptography behind the Cryptoki ABI) for the tests of the protocols that
// take a token's key (DESIGN 663): its fault switches and a session of it.
// Only where the program was built with SGCL_TEST_PKCS11_TOKEN, the path of
// the module (tests/CMakeLists.txt).
#if defined(SGCL_TEST_PKCS11_TOKEN)
#include <sgcl/crypto/pkcs11.h>
#include <tests/helper_path.h>

#include <gtest/gtest.h>

#include <dlfcn.h>

namespace pkcs11_test {
    // sgcl_test_token_control: 0 reset (no objects, logged out, present),
    // 1 the token removed, 2 back, 3 a device error at the next call;
    // through the loader's plain handle of the module the library loads (an
    // io::library is a handle of a tracked word: never in a static)
    inline void control(int what, unsigned long arg = 0) {
        static void* lib = ::dlopen(helper_path(SGCL_TEST_PKCS11_TOKEN), RTLD_NOW);
        auto f = lib ? reinterpret_cast<void (*)(int, unsigned long)>(::dlsym(lib, "sgcl_test_token_control")) : nullptr;
        ASSERT_NE(f, nullptr);
        f(what, arg);
    }

    // A read-write session of the token "signing", logged in (PIN 1234),
    // after a reset
    inline sgcl::crypto::pkcs11::session session() {
        control(0);
        auto m = sgcl::crypto::pkcs11::module::load(sgcl::string(helper_path(SGCL_TEST_PKCS11_TOKEN)));
        EXPECT_TRUE(m.has_value());
        auto s = m->open("signing", true);
        EXPECT_TRUE(s.has_value());
        EXPECT_TRUE(s->login(sgcl::crypto::secret_text("1234").as_span()).has_value());
        return *s;
    }
}
#endif
