// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py): the items of package 1084 — the bodies of
// sgcl/fixture/later.hxx's V12 parameters, K5's errors made by braces or by an assignment into their field (in the
// function and in a helper of the unit), X3's written fields of a state on one cache line. Each line with an
// "expect:" comment says what the lint must find on it; a line without one must give nothing.
#include "../sgcl/fixture/later.hxx"
#include "later_shared.hxx"

#include <sgcl/core/detail/bytes.h>

#include <atomic>
#include <cstdint>
#include <cstring>
#include <string>

// K5's URL: a model of sgcl::net::url, as sgcl/fixture/seven.hxx has it
namespace sgcl::net {
    class url {
    public:
        string to_string() const;
    };
}

namespace sgcl::fixture {
    // ---- V12: the bodies -------------------------------------------------------------------------------------------
    void later_copy(char* to, const char* p) {
        sgcl::detail::copy_bytes(to, p, std::strlen(p));
    }
    void later_cast_copy(byte* to, const char* p) {
        sgcl::detail::copy_bytes(to, reinterpret_cast<const byte*>(p), std::char_traits<char>::length(p));
    }
    void later_local_count(char* to, const char* p) {
        size_t n = std::strlen(p);
        sgcl::detail::copy_bytes(to, p, n + 1);
    }
    void later_view_count(char* to, const char* p) {
        sgcl::detail::copy_bytes(to, p, string_view(p).size());
    }
    void later_raw_copy(char* to, const char* p, int k) {
        sgcl::detail::copy_bytes(to, p, size_t(k));
    }

    // ---- K5: an error made by braces, or by an assignment into its field ------------------------------------------
    namespace {
        struct later_error {   // an aggregate: braces make it, no constructor
            int code = 0;
            string message;
        };
        string url_in_message(const string& text) { return text; }
        // helpers of the unit that keep the text in the message
        later_error braced_helper(const string& target) {
            auto e = later_error{1, target};
            return e;
        }
        later_error assigned_helper(const string& target) {
            later_error e;
            e.message = target;
            return e;
        }
        // one that hands the text to url_in_message, and decides the code by it
        later_error assigned_safe(const string& target) {
            later_error e;
            e.code = target.empty() ? 1 : 2;
            e.message = url_in_message(target);
            return e;
        }
        later_error k5_braced(const net::url& u) {
            return braced_helper(u.to_string());   // expect: K5: a helper making the error by braces
        }
        later_error k5_assigned(const net::url& u) {
            return assigned_helper(u.to_string());   // expect: K5: a helper assigning the message
        }
        later_error k5_assigned_safe(const net::url& u) {
            return assigned_safe(u.to_string());
        }
        later_error k5_braced_here(const net::url& u) {
            return later_error{3, u.to_string()};   // expect: K5: braces in the function itself
        }
        later_error k5_assigned_here(const net::url& u) {
            later_error e;
            e.message = u.to_string();   // expect: K5: an assignment in the function itself
            return e;
        }
    }

    // ---- X3: written fields of a state on one cache line ----------------------------------------------------------
    struct LaterState {
        std::atomic<uint64_t> served{0};   // written by serve()
        std::atomic<bool> closing{false};   // expect: X3: written by close(), on served's line
        size_t cap = 4;   // expect: X3: read by serve(), beside closing
        alignas(128) std::atomic<uint64_t> failures{0};   // a line of its own
        std::atomic<uint64_t> refused{0};   // written by serve() alone, as failures is
        alignas(128) size_t requests = 0;   // a counter written by serve() and close()
        size_t drops = 0;   // expect: X3: a counter written by serve() and drain(), on requests' line
        void serve();
        void close();
        void drain();
    };
    void LaterState::serve() {
        if (served.fetch_add(1) >= cap) {
            failures.fetch_add(1);
            refused.fetch_add(1);
            ++drops;
        }
        ++requests;
    }
    void LaterState::close() {
        closing.store(true);
        ++requests;
    }
    void LaterState::drain() {
        drops = 0;
    }
    void LaterSharedState::hit() {
        if (size_t(hits.load()) < budget) hits.fetch_add(1);
    }
}
