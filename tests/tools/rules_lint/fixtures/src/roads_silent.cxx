// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py), package 1459: the lines of the review's samples
// that break nothing a program of the library would write (design-review-V-N, class N: a contrived spelling, a form
// outside the rule's letter, a name std does not let a program take the address of, a template nobody uses), which
// the roads of package 1459 leave silent; it reads sgcl/fixture/roads_silent.hxx too, and tests/roads_silent_test.cxx
// holds the line of the tests. The review's sample x1_generic_lambda.cxx:19 (`[](auto e) { throw e; }` called with a
// std::bad_alloc) is not among them: the generic lambda's road reads it, a bad_alloc thrown (src/roads_generic.cxx).
// Each line with an "expect:" comment says what the lint must find on it; a line without one must give nothing.
#include "../sgcl/fixture/roads_silent.hxx"
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <exception>
#include <new>
#include <string_view>
#include <strings.h>
#include <unistd.h>
#include <sgcl/core/weak_ptr.h>
#include <sgcl/async/coroutine.h>

namespace sgcl::fixture_roads_silent {
    struct Held {
        string name;
        int n = 0;
    };
    namespace {
        async::task<int> step() { co_return 1; }
    }

    // F1: the address as an integer of the frame (the frame is scanned conservatively)
    struct Conn {
        int ticks = 0;
    };
    async::task<std::uintptr_t> address_as_integer(weak_ptr<Conn> weak) {
        std::uintptr_t seen = 0;
        for (;;) {
            co_await step();
            auto c = weak.lock();
            if (!c) co_return seen;
            std::uintptr_t addr = reinterpret_cast<std::uintptr_t>(c.get());  // expect: none: no author writes it (N)
            seen ^= addr;
        }
    }

    // X1: a bad_alloc through an exception_ptr; libc++'s reserved helper
    void through_exception_ptr() {
        std::rethrow_exception(std::make_exception_ptr(std::bad_alloc()));  // expect: none: contrived (N)
    }
    void reserved_helper() {
        std::__throw_bad_alloc();  // expect: none: a reserved name of libc++ (N)
    }

    // A1 and B1: a pointer to a function of std, whose address a program may not take ([namespace.std])
    using Cmp = bool (*)(const Held&, const Held&);
    bool by_n(const Held& a, const Held& b) { return a.n < b.n; }
    void sort_through_pointer(Held* first, Held* last) {
        void (*alg)(Held*, Held*, Cmp) = std::stable_sort;
        alg(first, last, &by_n);  // expect: none: a pointer to a std function template (N)
    }
    void copy_through_pointer(char* d, const char* s, size_t n) {
        void* (*copy)(void*, const void*, size_t) = &std::memcpy;
        copy(d, s, n);  // expect: none: a pointer to memcpy (N)
    }

    // B1: copies of string semantics, no copy_bytes equivalent
    void string_copies(char* d, const char* s, size_t n) {
        memccpy(d, s, 0, n);  // expect: none: a copy up to a byte (N)
        strncpy(d, s, n);     // expect: none: NUL padding (N)
    }

    // V4: a literal nullptr that reaches no parameter
    std::string_view name_of(int k) {
        if (k) return "x";
        return nullptr;  // expect: none: a return value, not a parameter (N)
    }
    size_t locals() {
        std::string_view local = nullptr;  // expect: none: a local, not a parameter (N)
        std::string_view zero(0);          // expect: none: a local, not a parameter (N)
        return local.size() + zero.size();
    }
    struct Opts {
        std::string_view name;  // expect: V1
        int level = 0;
    };
    size_t fields() {
        Opts a{.name = nullptr};  // expect: none: a field, not a parameter (N)
        Opts b{nullptr, 1};       // expect: none: the same (N)
        return a.name.size() + b.name.size();
    }

    // D1: a class template's destructor no code uses
    template<class T>
    struct Unused {
        T v{};
        ~Unused() noexcept(false) {}  // expect: none: never instantiated, no code (N)
    };
    size_t unused_size(Unused<int>* p) { return sizeof(*p); }

    // W2: sleep through a pointer to it
    void nap_through_pointer() {
        unsigned (*nap)(unsigned) = &::sleep;
        nap(1);  // expect: none: contrived (N)
    }
}
