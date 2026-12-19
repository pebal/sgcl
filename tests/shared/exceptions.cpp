//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// Exceptions across the shared library's boundary (ctest shared_exceptions,
// DESIGN 580): a program linking the shared library catches by type what
// the library throws from its own, out-of-line code. The library is built
// with -fvisibility=hidden; a thrown type whose typeinfo is hidden there
// (bad_expected_access<E> with the template or E hidden) is another type to
// the program's catch, which then matches nothing (clang on Apple's arm64:
// a hidden type's typeinfo is unique to its image and compared by address;
// a type of default visibility has a typeinfo compared by name). The
// program is built against the shared library in both configurations: sgcl
// itself with SGCL_SHARED, else the shared copy sgcl_shared_engine_images,
// which this program and tests_core_images link and tests_core no longer
// builds (tests/CMakeLists.txt). Every case names the library function that
// throws, each defined in src/ (out of line), and prints `ok` or `FAILED`;
// the program fails when one fails.
#include <sgcl/core.h>
#include <sgcl/crypto/age.h>
#include <sgcl/encoding/json_path.h>
#include <sgcl/encoding/mime.h>
#include <sgcl/encoding/uuid.h>
#include <sgcl/net/ip_set.h>
#include <sgcl/txt/html_stencil.h>
#include <sgcl/txt/locale.h>
#include <sgcl/txt/stencil.h>

#include <cstdio>
#include <exception>
#include <stdexcept>

namespace {
    using namespace sgcl;

    int failed = 0;

    // f throws X from the library: caught by the program as X, with check
    // true of it
    template<class X, class F, class C>
    void expect_caught(const char* name, F f, C check) {
        bool ok = false;
        try {
            f();
        } catch (const X& x) {
            ok = check(x);
        } catch (...) {
            try {
                throw;
            } catch (const std::exception& x) {
                std::printf("  %s: caught as std::exception only: %s\n", name, x.what());
            } catch (...) {
                std::printf("  %s: caught by catch (...) only\n", name);
            }
        }
        std::printf("%s %s\n", ok ? "ok    " : "FAILED", name);
        failed += !ok;
    }

    template<class X, class F>
    void expect_caught(const char* name, F f) {
        expect_caught<X>(name, f, [](const X&) { return true; });
    }

    // A function of a stencil's pipeline that throws what it is given: the
    // throw is the program's, the frames between it and the catch the
    // library's render (txt::stencil::render, src/txt/stencil.cpp)
    template<class X>
    void render_throwing(X x) {
        txt::stencil_functions functions;
        functions.add("boom", [x](const txt::value&, span<const txt::value>) -> txt::value {
            throw x;
        });
        auto t = txt::stencil::parse(string("{{ . | boom }}"), functions).value();
        (void)t.render(txt::value(1));
    }
}

int main() {
    // bad_expected_access<E> thrown by the library's constructors that read
    // a literal (DESIGN 234): explicit T(const string&) : T(parse(text).value())
    expect_caught<bad_expected_access<io::error>>("net::ip_set(const string&) -> bad_expected_access<io::error>",
        [] { (void)net::ip_set(string("not a network")); },
        [](const auto& x) { return !x.error().message().empty(); });
    expect_caught<bad_expected_access<encoding::error>>("encoding::uuid(const string&) -> bad_expected_access<encoding::error>",
        [] { (void)encoding::uuid(string("not a uuid")); },
        [](const auto& x) { return !x.error().message().empty(); });
    expect_caught<bad_expected_access<encoding::error>>("encoding::mime(const string&) -> bad_expected_access<encoding::error>",
        [] { (void)encoding::mime(string("no/type/here")); });
    expect_caught<bad_expected_access<encoding::error>>("encoding::json_path(const string&) -> bad_expected_access<encoding::error>",
        [] { (void)encoding::json_path(string("$[")); });
    expect_caught<bad_expected_access<txt::code_error>>("txt::region(const string&) -> bad_expected_access<txt::code_error>",
        [] { (void)txt::region(string("not a region")); });
    expect_caught<bad_expected_access<txt::stencil_error>>("txt::html_stencil(const string&) -> bad_expected_access<txt::stencil_error>",
        [] { (void)txt::html_stencil(string("{{ if }}")); },
        [](const auto& x) { return x.error().offset() > 0; });

    // the same through the bases: the library's bad_expected_access<void>,
    // and std::exception (libc++'s, one typeinfo for every image)
    expect_caught<bad_expected_access<void>>("encoding::uuid(const string&) -> bad_expected_access<void>",
        [] { (void)encoding::uuid(string("not a uuid")); });
    expect_caught<std::exception>("encoding::uuid(const string&) -> std::exception",
        [] { (void)encoding::uuid(string("not a uuid")); },
        [](const std::exception& x) { return x.what() != nullptr && *x.what() != 0; });

    // a std exception the library throws
    expect_caught<std::invalid_argument>("crypto::age::recipient(const string&) -> std::invalid_argument",
        [] { (void)crypto::age::recipient(string("not a recipient")); });

    // the program's exceptions through the library's frames (a function of
    // a stencil's pipeline called by the library's render)
    expect_caught<std::runtime_error>("std::runtime_error through txt::stencil::render",
        [] { render_throwing(std::runtime_error("boom")); });
    expect_caught<bad_expected_access<io::error>>("bad_expected_access<io::error> through txt::stencil::render",
        [] { render_throwing(bad_expected_access<io::error>(io::error(io::errc::invalid_argument, "boom"))); });

    std::printf("%s\n", failed ? "shared_exceptions: FAILED" : "shared_exceptions: ok");
    return failed ? 1 : 0;
}
