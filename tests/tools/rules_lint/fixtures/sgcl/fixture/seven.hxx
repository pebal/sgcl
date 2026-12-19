// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py), a public header of the fixture tree: the seven codes
// of DESIGN 1052, information all — V11 (a string by value kept by a constructor of a template), V12 (a text
// parameter spelled const char*), H4 and H5 (a public handle no test constructs empty, or asserts req::handle of),
// P4 (a holder into a map used after a call that may invalidate it), R3 (a timer or a ticker keeping its maker) and
// K5 (a URL's text in an error message). The bodies lie in src/seven.cxx; the tests of the handles in
// tests/seven_test.cxx. Each line with an "expect:" comment says what the lint must find on it; a line without one
// must give nothing.
#pragma once
#include <sgcl/core/core.h>
#include <sgcl/core/flat_map.h>
#include <sgcl/core/map.h>
#include <sgcl/async/every.h>
#include <sgcl/async/timer.h>

#include <cstddef>

// K5's URL: a model of sgcl::net::url with the two methods the fixture calls (the library's header makes std::pair a
// managed type, which P1 would then read in sgcl/fixture/api.hxx's iterator; the whole tree's run reads the real one)
namespace sgcl::net {
    class url {
    public:
        string to_string() const;
        string_view host() const;
    };
}

namespace sgcl::fixture {
    // ---- V11 -------------------------------------------------------------------------------------------------------
    // a constructor of a class template keeping its string: V6 reads no template, V11 the instantiations
    template<class T>
    struct template_keeper {
        explicit template_keeper(string name)   // expect: V11: kept in a member, in template_keeper<int>
        : _name(name) {
        }
        string _name;
        T value{};
    };
    // a constructor template keeping its string
    struct callback_keeper {
        template<class F>
        callback_keeper(string name, F f)   // expect: V11: moved into a member, in the instantiation src/seven.cxx makes
        : _name(std::move(name)) {
            f();
        }
        string _name;
    };
    // a constructor of a class template that only reads its string (V5's form, which no code reads in a template)
    template<class T>
    struct template_reader {
        explicit template_reader(string name)
        : _size(name.size()) {
        }
        size_t _size;
    };
    // a template parameter's text: its user's
    template<class T>
    struct dependent_keeper {
        explicit dependent_keeper(T name)
        : _name(name) {
        }
        T _name;
    };
    // a constructor of a class template keeping its string through a function of the tree (string::concat): kept,
    // read by the function's body, also where a precompiled header's `#pragma clang system_header` makes the tree's
    // headers system headers of the compile (case 29; DESIGN 1285)
    template<class T>
    struct concat_keeper {
        explicit concat_keeper(string name)   // expect: V11: kept through string::concat, in concat_keeper<int>
        : _s(string::concat("<", name, ">")) {
        }
        string _s;
        T value{};
    };
    // a plain constructor keeping its string: V6's, already (the proposal's form; DESIGN 1052)
    struct plain_keeper {
        explicit plain_keeper(string name);   // expect: V6: V6 reads constructors
        string _name;
    };

    // ---- V12 -------------------------------------------------------------------------------------------------------
    void log_text(const char* text);                         // expect: V12: a function
    void log_two(int level, char const* text);               // expect: V12: char const* spelled the other way
    using c_text = const char*;
    void log_alias(c_text text);                             // expect: V12: through an alias
    struct named_text {
        explicit named_text(const char* name);               // expect: V12: a constructor
        named_text(std::nullptr_t) = delete;
        int n = 0;
    };
    bool operator==(const named_text& a, const char* b);     // expect: V12: an operator
    void refuse_text(const char* text) = delete;              // a refusal
    void fill_text(char* out, size_t n);                      // a buffer the function writes
    void literal_text(const char (&text)[4]);                 // the one-text form of DESIGN 988
    void many_texts(const char* const* list, size_t n);       // a list of texts
    void read_view(string_view text);                         // the read form
    void on_text(void (*f)(const char*));                     // a callback's parameter
    namespace detail {
        void detail_text(const char* text);                   // detail
    }

    // ---- H4, H5 ----------------------------------------------------------------------------------------------------
    struct HandleFixtureState {
        int n = 0;
    };
    // the protocol of RULES 4 "Shape of types" (sgcl::req::handle)
#define SGCL_FIXTURE_PROTOCOL(T)                                                            \
    friend struct sgcl::detail::HandleWord;                                                 \
    T(sgcl::detail::FromWord, const tracked_ptr<HandleFixtureState>& w) noexcept : _s(w) {} \
    tracked_ptr<HandleFixtureState>& _handle_word() noexcept { return _s; }                 \
    const tracked_ptr<HandleFixtureState>& _handle_word() const noexcept { return _s; }

    // no test constructs it, none asserts req::handle of it
    class untested_handle {   // expect: H4, H5
    public:
        untested_handle() = default;
        int size() const;
    private:
        SGCL_FIXTURE_PROTOCOL(untested_handle)
        tracked_ptr<HandleFixtureState> _s;
    };
    // a variable of the tests, a method called on it, and the assertion
    class tested_handle {
    public:
        tested_handle() = default;
        int size() const;
    private:
        SGCL_FIXTURE_PROTOCOL(tested_handle)
        tracked_ptr<HandleFixtureState> _s;
    };
    // a temporary of the tests, and the assertion through a concept of the tests
    class temporary_handle {
    public:
        temporary_handle() = default;
        int size() const;
    private:
        SGCL_FIXTURE_PROTOCOL(temporary_handle)
        tracked_ptr<HandleFixtureState> _s;
    };
    // a variable of the tests assigned before its first use: no test of the empty handle
    class assigned_handle {   // expect: H4: the first use assigns it
    public:
        assigned_handle() = default;
        static assigned_handle make();
        int size() const;
    private:
        SGCL_FIXTURE_PROTOCOL(assigned_handle)
        tracked_ptr<HandleFixtureState> _s;
    };
    // asserted only to fail: a negated assertion is none (it names its word, but has no constructor from it)
    class refused_handle {   // expect: H5: tested empty, asserted only negated
    public:
        refused_handle() = default;
        int size() const;
    private:
        friend struct sgcl::detail::HandleWord;
        tracked_ptr<HandleFixtureState>& _handle_word() noexcept { return _s; }
        const tracked_ptr<HandleFixtureState>& _handle_word() const noexcept { return _s; }
        tracked_ptr<HandleFixtureState> _s;
    };
    // a class template: one handle, a test of any instantiation serves it
    template<class T>
    class template_handle {
    public:
        template_handle() = default;
        int size() const { return _s ? _s->n : 0; }
    private:
        SGCL_FIXTURE_PROTOCOL(template_handle)
        tracked_ptr<HandleFixtureState> _s;
    };
    // a member class of a class template: one handle, a test of any instantiation serves it (src/seven.cxx makes
    // handle_owner<long>'s, the tests construct handle_owner<int>'s)
    template<class T>
    struct handle_owner {
        class member_handle {
        public:
            member_handle() = default;
            int size() const { return _s ? _s->n : 0; }
        private:
            tracked_ptr<HandleFixtureState> _s;
        };
    };
    // without the protocol: H5 is lint_rules_grep H2's; constructed by no test
    class bare_handle {   // expect: H4: no protocol, so no H5
    public:
        bare_handle() = default;
        int size() const;
    private:
        tracked_ptr<HandleFixtureState> _s;
    };
    // a default constructor that makes the state (src/seven.cxx), no protocol
    class stateful_handle {   // expect: H4: its default constructor makes its state
    public:
        stateful_handle();
        int size() const;
    private:
        tracked_ptr<HandleFixtureState> _s;
    };
    // no public default constructor: no H4
    class made_only_handle {   // expect: H5
    public:
        explicit made_only_handle(int n);
        int size() const;
    private:
        SGCL_FIXTURE_PROTOCOL(made_only_handle)
        tracked_ptr<HandleFixtureState> _s;
    };
#undef SGCL_FIXTURE_PROTOCOL

    // ---- P4: in src/seven.cxx --------------------------------------------------------------------------------------

    // ---- R3 --------------------------------------------------------------------------------------------------------
    struct R3Self {
        void arm();
        void arm_locked();
        void arm_weak();
        tracked_ptr<async::detail::Timer> timer;
        weak_ptr<R3Self> self;
    };
    struct R3Pool;
    struct R3Expiry {
        tracked_ptr<R3Pool> pool;
        int id = 0;
    };
    struct R3Pool {
        void put(const tracked_ptr<R3Pool>& me, int id);
        void put_unknown(const tracked_ptr<R3Pool>& me, int id);
        void put_dedicated(int id);
    };
    void r3_pool_user(const tracked_ptr<R3Pool>& p);
    struct R3Tick {
        async::stop_source start();
        async::stop_source start_weak();
        void tick();
    };

    // ---- K5 --------------------------------------------------------------------------------------------------------
    struct fixture_error {
        fixture_error(int code, string_view text);
        int code = 0;
    };
    fixture_error k5_text(const net::url& u);
    fixture_error k5_concat(const net::url& u);
    fixture_error k5_named(string_view base_url);
    fixture_error k5_local(const net::url& u);
    fixture_error k5_helper(const net::url& u);
    fixture_error k5_host(const net::url& u);
    fixture_error k5_other(string_view name);
    fixture_error k5_function(const net::url& u);
    fixture_error k5_helped(string_view base_url);
}
