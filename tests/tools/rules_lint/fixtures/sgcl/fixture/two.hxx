// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py), a public header of the fixture tree: the codes of
// DESIGN 1076 — S5 (a slice of a container member whose elements die with their owner), R3 widened (a keep handed to a
// function of another unit that gives it to add_timer: package 1005's D1, delay_queue's DelayCore::arm), V6 over an
// out-of-line constructor (package 1005's D7, supervisor_error's form), V12 read by the parameter's use and name, V13
// (a family + span pair without the form taking an expected of a member). The bodies lie in src/two.cxx, the
// instantiations in src/two_user.cxx; R4 lies in src/two.cxx alone. Each line with an "expect:" comment says what the
// lint must find on it; a line without one must give nothing.
#pragma once
#include <sgcl/core/core.h>
#include <sgcl/core/vector.h>
#include <sgcl/async/timer.h>

#include <cstddef>
#include <cstdint>

namespace sgcl::fixture {
    // ---- S5 --------------------------------------------------------------------------------------------------------
    // a public class with a state (two fields: no one-word handle, so no handle code reads it)
    class two_list {
    public:
        struct State;
        two_list();
        slice<const string> names() const;      // a vector<string> member's slice (src/two.cxx)
        slice<const string> converted() const;  // the same by the conversion
        slice<const int> counts() const;        // ints: trivially destructible
        slice<const string> kept() const;       // a slice member (what VectorRelease gives)
        string_slice text() const;              // a string member: characters
    private:
        tracked_ptr<State> _s;
        int _n = 0;
    };
    // a value whose inline methods hand out its members' slices
    struct two_names {
        vector<string> items;
        vector<int> numbers;
        slice<const string> all() const {
            return items.as_slice();   // expect: S5: a vector<string> member of a value
        }
        slice<const int> nums() const {
            return numbers.as_slice();
        }
    };

    // ---- R3: package 1005's D1 -------------------------------------------------------------------------------------
    namespace detail {
        // delay_queue's DelayCore at 22482dfe0: arm gives its keep to add_timer, its body in src/two.cxx
        struct TwoCore {
            tracked_ptr<async::detail::Timer> timer;
            void arm(const tracked_ptr<void>& keep, int64_t now);
            void arm_weak(const weak_ptr<void>& target, int64_t now);
        };
    }
    // delay_queue's DelayState: the call made in the header, instantiated by src/two_user.cxx, which does not hold
    // arm's body
    template<class T>
    struct TwoQueueState {
        weak_ptr<TwoQueueState> self;
        detail::TwoCore _core;
        T last{};
        void push(int64_t now) {
            _core.arm(tracked_ptr<void>(self.lock()), now);   // expect: R3: the maker's own word handed to arm, which gives it to add_timer (src/two.cxx)
        }
        void push_weak(int64_t now) {
            _core.arm_weak(weak_ptr<void>(self.lock()), now);
        }
        void push_other(const tracked_ptr<void>& other, int64_t now) {
            _core.arm(other, now);
        }
    };

    // ---- V6 over an out-of-line constructor: package 1005's D7 (supervisor_error before its fix) -------------------
    class SGCL_TYPE_VISIBLE two_error {
    public:
        SGCL_API two_error(string child, string error, size_t restarts, int within);   // expect: V6: both kept (src/two.cxx)
        const string& child() const noexcept { return _child; }
        const string& error() const noexcept { return _error; }
    private:
        string _child;
        string _error;
        size_t _restarts = 0;
        int _within = 0;
    };

    // ---- V12 -------------------------------------------------------------------------------------------------------
    void two_bytes(const char* data, size_t n);   // a length beside it: bytes
    void two_reason(const char* reason, size_t offset);   // expect: V12: an offset is no length, the name says text
    void two_raw(const char* p);                  // its body casts it to bytes (src/two.cxx)
    void two_label(const char* p);                // expect: V12: its body makes a string_view of it
    void two_unknown(const char* p);              // expect: V12: undecided, neither the use nor the name tells
    extern "C" void two_c_api(const char* p);     // a C API's own signature

    // ---- V13 -------------------------------------------------------------------------------------------------------
    // a bytes pair without the expected form
    template<class B>
    requires sgcl::detail::ListsFamilies<B> && req::declares<B, sgcl::family::bytes>
    void two_keep(const B& data, int level);   // expect: V13: a bytes pair without its expected form
    void two_keep(span<const byte> data, int level);
    // a bytes pair with it
    template<class B>
    requires sgcl::detail::ListsFamilies<B> && req::declares<B, sgcl::family::bytes>
    void two_held(const B& data);
    void two_held(span<const byte> data);
    template<class B, class E>
    requires sgcl::detail::ListsFamilies<B> && req::declares<B, sgcl::family::bytes>
    void two_held(const expected<B, E>& data) {
        two_held(data.value());
    }
    // pairs of two arities whose expected form has one: the second pair is listed (zip's and sevenzip's from)
    template<class B>
    requires sgcl::detail::ListsFamilies<B> && req::declares<B, sgcl::family::bytes>
    void two_from(const B& data);
    void two_from(span<const byte> data);
    template<class B, class E>
    requires sgcl::detail::ListsFamilies<B> && req::declares<B, sgcl::family::bytes>
    void two_from(const expected<B, E>& data) {
        two_from(data.value());
    }
    template<class B>
    requires sgcl::detail::ListsFamilies<B> && req::declares<B, sgcl::family::bytes>
    void two_from(const B& data, int limit);   // expect: V13: the expected form has another arity
    void two_from(span<const byte> data, int limit);
    // a text pair
    void two_write(int id, const sgcl::req::declares<sgcl::family::text> auto& text);   // expect: V13: a text pair
    void two_write(int id, string_view text);
    // a trailing requires-clause (crypto's mixin::private_key::from_pkcs8_der)
    template<class B>
    void two_trailing(const B& data, span<const byte> password)   // expect: V13: its constraint after the parameters
    requires req::declares<B, sgcl::family::bytes>;
    void two_trailing(span<const byte> data, span<const byte> password);
    // a family that is no data (age's recipient and jose's jwk take a key's family beside a span of DER): no pair
    template<class C>
    requires req::declares<C, sgcl::family::contiguous<byte>>
    void two_sequence(const C& items);
    void two_sequence(span<const byte> items);
    // a member form with no span beside it: no pair
    template<class B>
    requires sgcl::detail::ListsFamilies<B> && req::declares<B, sgcl::family::bytes>
    void two_alone(const B& data);
}
