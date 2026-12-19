//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The managed allocations made under the pkcs11 registry's lock (RULES 3.8,
// DESIGN 685): none may be, since the module and session states' destructors,
// which the sweep runs, take that lock, and an allocation at the memory
// ceiling waits for a sweep. This program is built with assertions on and
// with src/crypto/pkcs11.cpp compiled into it the same way
// (tests/CMakeLists.txt: -UNDEBUG on this program only; the library's layout
// does not depend on NDEBUG), so that the engine's count of a thread's
// managed allocations (memory_counters.h), which only code built with
// assertions keeps, counts what pkcs11.cpp allocates; the registry's lock adds
// what each of its sections made to detail::pkcs11_registry_allocations(). A
// child of tests_crypto (Pkcs11.NothingAllocatesUnderTheRegistrysLock), one
// case per argument, an alarm of 60 s as the net; a case writes its line on
// stderr and returns 0 when the library behaves.
//   self_check   an allocation made under the lock (the test hook) is counted:
//                the count is live in this build
//   lifecycle    every section of the lock: the first load of a path in the
//                process (its node inserted), a second load (shared), sessions
//                opened (their holders counted), a module and a session
//                dropped (their destructors in the sweep, the last one
//                finalizing), a load after it (the path's entry stored again),
//                a load during a close that waits for a call in flight (the
//                load waits for the close's C_Finalize), a close; the count
//                stays 0
#include <sgcl/core.h>
#include <sgcl/crypto.h>
#include <src/crypto/pkcs11_state.h>
#include <tests/helper_path.h>

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <string>
#include <thread>
#include <unistd.h>

#if defined(NDEBUG)
#error "the pkcs11 assertion cases are built with assertions on (tests/CMakeLists.txt: -UNDEBUG)"
#endif

using namespace sgcl;
namespace p11 = sgcl::crypto::pkcs11;

namespace {
    const char* token_path() {
        return helper_path(SGCL_TEST_PKCS11_TOKEN);
    }

    void* token_symbol(const char* name) {
        static void* lib = ::dlopen(token_path(), RTLD_NOW);
        return lib ? ::dlsym(lib, name) : nullptr;
    }

    void control(int what, unsigned long arg = 0) {
        reinterpret_cast<void (*)(int, unsigned long)>(token_symbol("sgcl_test_token_control"))(what, arg);
    }

    unsigned long count(int what) {
        return reinterpret_cast<unsigned long (*)(int)>(token_symbol("sgcl_test_token_count"))(what);
    }

    bool token_wait(int what, unsigned long ms) {
        return reinterpret_cast<bool (*)(int, unsigned long)>(token_symbol("sgcl_test_token_wait"))(what, ms);
    }

    [[noreturn]] void fail(const char* what) {
        std::fprintf(stderr, "lifecycle: %s\n", what);
        std::exit(1);
    }

    int self_check() {
        p11::detail::pkcs11_with_registry_locked(
            [](void*) {
                auto p = make_tracked<int>(1);   // counted: this program is built with assertions on
                if (*p != 1) {
                    std::abort();
                }
            },
            nullptr);
        const size_t n = p11::detail::pkcs11_registry_allocations();
        std::fprintf(stderr, "self_check: %zu counted\n", n);
        return n >= 1 ? 0 : 1;
    }

    // a module and a session of it, both dropped
    [[gnu::noinline]] void load_and_drop() {
        auto m = p11::module::load(string(token_path()));
        if (!m || !m->open(0)) {
            fail("load and open");
        }
    }

    // a load during a close that waits for a call in flight: the load waits
    // for the close's C_Finalize, then initializes again
    [[gnu::noinline]] void close_during_a_call(unsigned long inits, unsigned long finals) {
        auto m = p11::module::load(string(token_path()));   // the path's entry stored again
        if (!m || count(0) != inits + 2) {
            fail("a load after the finalization initializes again");
        }
        auto s = m->open("signing", true);
        if (!s || !s->login(crypto::secret_text("1234").as_span())) {
            fail("open and login");
        }
        auto k = s->generate(crypto::x509::key_kind::p256, {.label = "lock"});
        if (!k) {
            fail("generate");
        }
        control(8);   // the next C_Sign waits inside the token
        std::thread signer([&] {
            p11::private_key mine = *k;
            (void)mine.sign(crypto::hash_id::sha256, span<const byte>(reinterpret_cast<const byte*>("l"), 1));
        });
        if (!token_wait(0, 60000)) {
            fail("no C_Sign reached the gate");
        }
        std::thread closer([&] {
            p11::module mine = *m;
            (void)mine.close();
        });
        while (m->slots()) {
            std::this_thread::yield();   // close() has not begun
        }
        std::atomic<bool> works{false};
        std::thread loader([&] {
            auto again = p11::module::load(string(token_path()));   // waits for the close's C_Finalize
            works = again && again->slots();
            if (again) {
                (void)again->close();
            }
        });
        control(9);   // the call in flight ends, the close finalizes, the load initializes
        signer.join();
        closer.join();
        loader.join();
        if (!works.load() || count(0) != inits + 3 || count(1) != finals + 3 || count(4) != 0) {
            fail("the load after the close initialized after its C_Finalize");
        }
    }

    int lifecycle() {
        control(0);
        const unsigned long inits = count(0), finals = count(1);
        load_and_drop();   // the first load of the path: its node inserted
        {
            auto a = p11::module::load(string(token_path()));
            auto b = p11::module::load(string(token_path()));   // shared
            if (!a || !b || !a->open(0) || !b->open(0) || count(0) != inits + 1) {
                fail("a second load shares the first's initialization");
            }
        }
        collector::force_collect(true);   // the destructors in the sweep, the last one finalizing
        collector::force_collect(true);
        if (count(1) != finals + 1 || count(3) != 0) {
            fail("the dropped modules and sessions finalized");
        }
        close_during_a_call(inits, finals);
        collector::force_collect(true);
        collector::force_collect(true);
        const size_t n = p11::detail::pkcs11_registry_allocations();
        std::fprintf(stderr, "lifecycle: %zu allocated under the lock\n", n);
        return n == 0 ? 0 : 1;
    }
}

int main(int argc, char** argv) {
    ::alarm(60);
    const char* which = argc > 1 ? argv[1] : "";
    if (std::strcmp(which, "self_check") == 0) {
        return self_check();
    }
    if (std::strcmp(which, "lifecycle") == 0) {
        return lifecycle();
    }
    std::fprintf(stderr, "unknown case: %s\n", which);
    return 2;
}
