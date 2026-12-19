// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py), a public header of the fixture tree: a value type whose
// coroutine writes it (RULES 3.1, 3.9, DESIGN 866, 873), code H1. A public class (outside detail, a name not
// PascalCase) that holds a tracked word and is not a one-word handle, with a coroutine member — its own or a base's —
// that a caller is handed (public, or returned by a public plain entry) and that writes the object anywhere in its
// body: `x.async_y().wait()` runs the whole body on a worker, which then writes into the stack of the thread that holds
// x. The finding stands at the class. Writes: an assignment to a member that holds a tracked word (before any co_await
// too), a non-const call on one, one passed by reference, an element of an inline array, what an optional member holds,
// a method of this whose body writes (at most three calls deep), a method of this the unit does not define (within the
// same three calls), a write in a lambda of the body, a detail base's coroutine, a private coroutine a public entry
// returns. None: a coroutine never handed to a caller, a write of a member without a tracked word, through a unique_ptr
// member, by a static coroutine, by a detail class nothing public derives from, by a one-word handle, an atomic's
// exchange, an element of a vector (its buffer), reads alone, a write four calls deep (a defined method or one the unit
// does not define), a class without a tracked word. Each line with an "expect:" comment says what the lint must find; a
// line without, nothing.
#pragma once
#include <sgcl/core/core.h>
#include <sgcl/core/atomic.h>
#include <sgcl/core/array.h>
#include <sgcl/core/vector.h>
#include <sgcl/async/coroutine.h>

#include <memory>

namespace sgcl::fixture {
    namespace detail {
        inline async::task<int> one() {
            co_return 1;
        }

        inline void fill(string& s) {
            s = string("filled");
        }

        inline void look(const string& s) {
            (void)s.size();
        }

        struct Block {
            int n = 0;
        };

        struct Heap {
            int pending = 0;
        };

        // a base of the library's streams: its coroutine is reported at the public class that derives from it
        class StreamBase {
        public:
            async::task<int> async_fill() {
                int n = co_await one();
                _block = make_tracked<Block>();
                co_return n;
            }

        protected:
            tracked_ptr<Block> _block;
        };

        // a detail class nothing public derives from (made by make_tracked): none
        class Relaxed {
        public:
            async::task<int> async_read() {
                _text = string("x");
                co_return co_await one();
            }

        private:
            string _text;
        };
    }

    class assigns_after_await {   // expect: H1, H4: _block = after the co_await
    public:
        async::task<int> async_next() {
            int n = co_await detail::one();
            _block = make_tracked<detail::Block>();
            co_return n;
        }

    private:
        tracked_ptr<detail::Block> _block;
    };

    class assigns_before_await {   // expect: H1: before any co_await, the worker runs it too
    public:
        async::task<int> async_next() {
            _name = string("before");
            co_return co_await detail::one();
        }

    private:
        string _name;
    };

    class calls_a_mutator {   // expect: H1: a non-const method on a member
    public:
        async::task<int> async_next() {
            int n = co_await detail::one();
            _names.push_back(string("name"));
            co_return n;
        }

    private:
        vector<string> _names;
    };

    class passes_by_reference {   // expect: H1: a member passed by non-const reference
    public:
        async::task<int> async_next() {
            detail::look(_text);   // a const reference: no write
            detail::fill(_text);
            co_return co_await detail::one();
        }

    private:
        string _text;
    };

    class through_a_method {   // expect: H1, H4: a method of this that writes
    public:
        async::task<int> async_next() {
            int n = co_await detail::one();
            _received(n);
            co_return n;
        }

    private:
        void _received(int n) {
            if (n) _block = make_tracked<detail::Block>();
        }

        tracked_ptr<detail::Block> _block;
    };

    class three_calls_deep {   // expect: H1, H4: a write three calls down
    public:
        async::task<int> async_next() {
            _a();
            co_return co_await detail::one();
        }

    private:
        void _a() { _b(); }
        void _b() { _c(); }
        void _c() { _block = make_tracked<detail::Block>(); }

        tracked_ptr<detail::Block> _block;
    };

    class four_calls_deep {   // expect: H4: H1 none, past the limit of three calls
    public:
        async::task<int> async_next() {
            _a();
            co_return co_await detail::one();
        }

    private:
        void _a() { _b(); }
        void _b() { _c(); }
        void _c() { _d(); }
        void _d() { _block = make_tracked<detail::Block>(); }

        tracked_ptr<detail::Block> _block;
    };

    class calls_an_undefined_method {   // expect: H1, H4: a method no file of the unit defines may write
    public:
        async::task<int> async_next() {
            _finish();
            co_return co_await detail::one();
        }

    private:
        void _finish();

        tracked_ptr<detail::Block> _block;
    };

    class undefined_three_calls_deep {   // expect: H1, H4: an undefined method at the third call stands for its body
    public:
        async::task<int> async_next() {
            _a();
            co_return co_await detail::one();
        }

    private:
        void _a() { _b(); }
        void _b() { _c(); }
        void _c();

        tracked_ptr<detail::Block> _block;
    };

    class undefined_four_calls_deep {   // expect: H4: H1 none, an undefined method past the limit is not followed either
    public:
        async::task<int> async_next() {
            _a();
            co_return co_await detail::one();
        }

    private:
        void _a() { _b(); }
        void _b() { _c(); }
        void _c() { _d(); }
        void _d();

        tracked_ptr<detail::Block> _block;
    };

    class writes_in_a_lambda {   // expect: H1, H4: the lambda's body runs on the worker
    public:
        async::task<int> async_next() {
            auto set = [this] { _block = make_tracked<detail::Block>(); };
            set();
            co_return co_await detail::one();
        }

    private:
        tracked_ptr<detail::Block> _block;
    };

    class writes_an_inline_element {   // expect: H1: an element of an inline array lies in the object
    public:
        async::task<int> async_next() {
            _names[0] = string("first");
            co_return co_await detail::one();
        }

    private:
        array<string, 2> _names;
    };

    class writes_an_optional_value {   // expect: H1: what an optional member holds lies in the object
    public:
        async::task<int> async_next() {
            *_last = string("last");
            co_return co_await detail::one();
        }

    private:
        optional<string> _last;
    };

    class derives_a_writing_base   // expect: H1: the coroutine of a detail base
    : public detail::StreamBase {
    public:
        int count = 0;
    };

    // rules-lint: ok the fixture's contract: the asynchronous forms run from a task or on an object of make_tracked
    class kept_by_contract {   // expect: H1/marked, H4/marked
    public:
        async::task<int> async_next() {
            _block = make_tracked<detail::Block>();
            co_return co_await detail::one();
        }

    private:
        tracked_ptr<detail::Block> _block;
    };

    class templated_coroutine {   // expect: H1: a member function template, in the specialization a unit makes
    public:
        template<class T>
        async::task<T> async_read() {
            _text = string("read");
            co_return T(co_await detail::one());
        }

        template<class T>
        async::task<T> async_never() {   // never instantiated: not read
            _text = string("never");
            co_return T();
        }

    private:
        string _text;
    };

    class returned_by_an_entry {   // expect: H1: a private coroutine a public plain entry returns
    public:
        async::task<int> async_read() {
            return _co_read();
        }

    private:
        async::task<int> _co_read() {
            _text = string("read");
            co_return co_await detail::one();
        }

        string _text;
    };

    class awaited_inside_only {   // expect: none: its coroutine is never handed to a caller
    public:
        auto op() {
            return [this] { return _co_wait(); };   // an operation's awaited form: a lambda, the body another function
        }

        int start() {
            async::task<int> t = _co_wait();   // not returned
            return 0;
        }

    private:
        async::task<int> _co_wait() {
            _text = string("waited");
            co_return co_await detail::one();
        }

        string _text;
    };

    class writes_plain_members {   // expect: none: the members it writes hold no tracked word
    public:
        async::task<int> async_read() {
            int n = co_await detail::one();
            _remaining -= n;
            _scratch += "x";
            co_return n;
        }

    private:
        string _name;
        size_t _remaining = 0;
        std::string _scratch;
    };

    class writes_through_a_pointer {   // expect: none: the heap a unique_ptr member holds is not the object
    public:
        async::task<int> async_write() {
            int n = co_await detail::one();
            _s->pending = n;
            co_return n;
        }

    private:
        std::unique_ptr<detail::Heap> _s = std::make_unique<detail::Heap>();
        string _name;
    };

    class static_coroutine {   // expect: H4: H1 none, no this
    public:
        static async::task<int> co_read(tracked_ptr<detail::Block> keep) {
            keep->n = co_await detail::one();
            co_return keep->n;
        }

    private:
        tracked_ptr<detail::Block> _s;
    };

    class one_word_handle {   // expect: H4, H5: H1 none, a one-word handle
        friend struct sgcl::detail::HandleWord;

    public:
        async::task<int> async_next() {
            _s = make_tracked<detail::Block>();
            co_return co_await detail::one();
        }

    private:
        tracked_ptr<detail::Block>& _handle_word() noexcept {
            return _s;
        }

        const tracked_ptr<detail::Block>& _handle_word() const noexcept {
            return _s;
        }

        tracked_ptr<detail::Block> _s;
    };

    class exchanges_an_atomic {   // expect: none: an atomic's exchange is the atomic protocol
    public:
        async::task<int> async_next() {
            tracked_ptr<detail::Block> fresh = make_tracked<detail::Block>();
            tracked_ptr<detail::Block> old = _round.load();
            _round.compare_exchange_strong(old, fresh);
            co_return co_await detail::one();
        }

    private:
        atomic<tracked_ptr<detail::Block>> _round;
    };

    class writes_a_vector_element {   // expect: none: a vector's element lies in its buffer, and reads write nothing
    public:
        async::task<int> async_next() {
            _names[0] = string("first");
            co_return int(_names.front().size()) + co_await detail::one();
        }

    private:
        vector<string> _names = vector<string>(1);
    };

    class reads_alone {   // expect: none: a const coroutine reads
    public:
        async::task<int> async_size() const {
            co_return int(_name.size()) + co_await detail::one();
        }

    private:
        string _name;
    };

    class no_tracked_word {   // expect: none: nothing tracked to write
    public:
        async::task<int> async_next() {
            _n = co_await detail::one();
            co_return _n;
        }

    private:
        int _n = 0;
    };
}
