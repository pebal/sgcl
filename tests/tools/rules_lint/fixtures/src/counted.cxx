// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py): the counted form of plain memory (DESIGN 1397, 1399,
// package 1401). M1 and M2 read a counted member as counted (CountedVector, CountedString, CountedPtr, CountedArray,
// a class marked `// counted:` on its line or the first line of the block above it): no row of it, and a row of a
// plain member beside one names it as counted; a std container of counted ones, a counted container of plain ones and
// a class whose `counted:` begins a wrapped prose line are rows. M3 lists a counted type in static or thread_local
// storage (a static member at its definition alone), in a record held there, and as the local of a call that never
// suspends (undecided where the call hands it on; none where it returns it, nor in a coroutine). M4 lists a local of a
// coroutine that allocates through the ordinary allocator alive across a co_await of its scope, and such a parameter
// by value (none for a counted local, a scope that ends before the await, an await in the initializer alone, a type a
// template parameter makes; M3 none for what a reference reaches: a capture by reference, a reference member). M5
// lists a managed array without tracked words that one holder grows outside its constructor: decided where it is also
// shrunk or cleared, undecided where not; none for an array handed out as a slice, one whose elements hold tracked
// words (a function's included), one grown in the constructor alone or by a body that builds its holder (a local by
// value, an owner the body makes), one of a record nobody makes managed, a class template's field whose element its
// user's type makes. Each line with an "expect:"
// comment says what the lint must find on it; a line without one must give nothing.
#include <sgcl/core/core.h>
#include <sgcl/core/vector.h>
#include <sgcl/core/function.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/encoding/detail/text_buffer.h>
#include <src/core/detail/counted_memory.h>

#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

using namespace sgcl;

namespace {
    // ---- M1 and M2 ---------------------------------------------------------------------------------------------
    struct Fixed {
        int x = 0;
        detail::CountedVector<int> inside;
    };
    struct Mixed {
        std::vector<int> plain;
        detail::CountedString counted;
    };
    // counted: the class's bodies count its block by counted_realloc and counted_free (a fixture of the mark)
    struct OwnCount {
        std::unique_ptr<char[]> block;
        size_t size = 0;
    };
    struct NoMark {
        std::unique_ptr<char[]> block;
        size_t size = 0;
    };
    // a comment whose sentence wraps so that its second line begins with the word the mark begins with, which is
    // counted: no mark, a mark stands on the class's own line or on the first line of the block above it
    struct ProseCount {
        std::unique_ptr<char[]> block;
    };
    struct CountedRecord {
        detail::CountedVector<int> items;
        detail::CountedString text;
        detail::CountedPtr<Fixed> fixed_counted;
        detail::CountedArray<int> array;
        OwnCount own;
        NoMark no_mark;                                // expect: M1: no mark, a plain block
        Mixed mixed;                                   // expect: M1: the plain one, the counted one named beside it
        detail::CountedPtr<std::vector<int>> holding;  // expect: M1: a counted object holding a plain vector
        std::unique_ptr<Fixed> fixed;                  // expect: M2: its own bytes plain, the counted one inside named
        ProseCount prose;                              // expect: M1: a wrapped prose line is no mark
        std::vector<detail::CountedString> nested;     // expect: M1: the vector's own block plain
        std::map<int, detail::CountedString> by_key;   // expect: M1: the map's nodes plain
        detail::CountedVector<std::string> strings;    // expect: M1: each element's block plain
    };
    // a class template's field whose element its user's type makes is the user's (as M1 leaves it): none, though
    // grown and shrunk, here made with int
    template<class T>
    struct Pooled {
        sgcl::vector<T> idle;
        void put(T x) {
            idle.push_back(x);
        }
        void take() {
            idle.pop_back();
        }
    };

    // ---- M3 ----------------------------------------------------------------------------------------------------
    detail::CountedVector<int> global_list;         // expect: M3: static storage
    thread_local detail::CountedString tls_text;    // expect: M3: thread_local storage
    struct HoldsCounted {
        detail::CountedVector<int> v;
    };
    HoldsCounted global_holder;                     // expect: M3: a record held there
    // a static member declared in its class and defined outside it: one row, at the definition
    struct WithStatic {
        static detail::CountedVector<int> shared;
    };
    detail::CountedVector<int> WithStatic::shared;  // expect: M3: the definition alone
    std::vector<int> global_plain;                  // the ordinary allocator: none

    int local_dies() {
        detail::CountedVector<int> v;               // expect: M3: the local of a call that never suspends
        v.push_back(1);
        return int(v.size());
    }
    detail::CountedVector<int> local_returned() {
        detail::CountedVector<int> v;
        v.push_back(1);
        return v;
    }
    void local_moved(HoldsCounted& h) {
        detail::CountedVector<int> v;               // expect: M3: undecided, moved into the holder
        v.push_back(2);
        h.v = std::move(v);
    }
    void local_swapped(HoldsCounted& h) {
        detail::CountedVector<int> v;               // expect: M3: undecided, swapped with the holder's
        v.swap(h.v);
    }
    size_t static_local() {
        static detail::CountedString s;             // expect: M3: a function's static
        return s.size();
    }
    size_t references(HoldsCounted& h) {
        auto& r = h.v;
        detail::CountedVector<int>* p = &global_list;
        return r.size() + p->size();
    }
    size_t in_lambda() {
        auto f = [] {
            detail::CountedString s;                // expect: M3: a lambda's local
            s += "x";
            return s.size();
        };
        return f();
    }
    // a reference holds nothing of its target: a lambda's capture by reference, a struct's reference member
    struct RefersCounted {
        HoldsCounted& h;
    };
    size_t by_reference(HoldsCounted& h) {
        auto f = [&h] { return h.v.size(); };
        RefersCounted r{h};
        return f() + r.h.v.size();
    }

    // ---- M4 ----------------------------------------------------------------------------------------------------
    async::task<int> step();
    async::task<std::vector<int>> make_values();

    async::task<int> across_vector() {
        std::vector<int> v{1, 2};                   // expect: M4: across the await
        co_await step();
        co_return int(v.size());
    }
    async::task<int> across_parameter(std::string text) {  // expect: M4: a parameter kept in the frame
        co_await step();
        co_return int(text.size());
    }
    async::task<int> scope_ends_before() {
        int n = 0;
        {
            std::vector<int> v{1};
            n = int(v.size());
        }
        co_await step();
        co_return n;
    }
    async::task<int> counted_across() {
        detail::CountedVector<int> v{1};
        co_await step();
        co_return int(v.size());
    }
    async::task<int> in_loop() {
        int n = 0;
        for (int i = 0; i < 3; ++i) {
            std::string s(4, 'x');                  // expect: M4: across the await of the same turn
            co_await step();
            n += int(s.size());
        }
        co_return n;
    }
    async::task<int> await_in_initializer() {
        std::vector<int> v = co_await make_values();
        co_return int(v.size());
    }
    async::task<int> unique_across() {
        auto p = std::make_unique<Fixed>();         // expect: M4: a unique_ptr across the await
        co_await step();
        co_return p->x;
    }
    // a type a template parameter makes is the template's user's: the callable, a vector of its element
    template<class F, class T>
    async::task<int> of_parameter(F f, T x) {
        std::vector<T> v{x};
        co_await step();
        co_return f() + int(v.size());
    }

    // ---- M5 ----------------------------------------------------------------------------------------------------
    struct Item {
        tracked_ptr<Item> next;
    };
    struct ArrayHolder {
        sgcl::vector<int> grown;                    // expect: M5: grown and cleared
        sgcl::vector<int> built;                    // expect: M5: undecided, grown alone
        sgcl::vector<int> sliced;
        sgcl::vector<tracked_ptr<Item>> tracked;
        sgcl::vector<function<void()>> callbacks;   // a closure's word in the function's own storage: no row
        sgcl::vector<int> swapped;                  // expect: M5: grown, given back by a swap with a new one
        sgcl::vector<int> in_constructor;
        encoding::detail::CharBuffer text;          // expect: M5: a block grown and cleared
        ArrayHolder() {
            in_constructor.push_back(1);
        }
        void add(int x) {
            grown.push_back(x);
            text.append("x", 1);
            callbacks.push_back([x] { (void)x; });
            swapped.push_back(x);
        }
        void reset() {
            grown.clear();
            text.clear();
            callbacks.clear();
            sgcl::vector<int>().swap(swapped);
        }
        void build(int n) {
            for (int i = 0; i < n; ++i) {
                built.push_back(i);
                sliced.push_back(i);
                tracked.push_back(make_tracked<Item>());
            }
        }
        slice<const int> view() const {
            return sliced.as_slice();
        }
    };
    struct Wrapped {
        sgcl::vector<int> lines;                    // expect: M5: grown by the inner record's own method
        void put(int x) {
            lines.push_back(x);
        }
        void drop() {
            lines.pop_back();
        }
    };
    struct WrapHolder {
        Wrapped w;
    };
    // built by a builder (a local by value, returned) and by a body that makes its owner: the holder's construction,
    // as a constructor's, no row
    struct Built {
        sgcl::vector<int> at;
    };
    Built build_one() {
        Built b;
        b.at.push_back(1);
        b.at.pop_back();
        return b;
    }
    tracked_ptr<Built> made_here() {
        tracked_ptr<Built> p = make_tracked<Built>();
        p->at.push_back(1);
        p->at.clear();
        auto& at = p->at;  // through a local reference to the member
        at.push_back(2);
        sgcl::vector<int>().swap(at);
        return p;
    }
    struct NeverMade {
        sgcl::vector<int> grown;
        void add(int x) {
            grown.push_back(x);
            grown.clear();
        }
    };
}

// the functions used, so that every body is emitted
size_t counted_fixture(HoldsCounted& h) {
    tracked_ptr<CountedRecord> r = make_tracked<CountedRecord>();
    tracked_ptr<ArrayHolder> a = make_tracked<ArrayHolder>();
    a->add(1);
    a->reset();
    a->build(2);
    tracked_ptr<WrapHolder> w = make_tracked<WrapHolder>();
    w->w.put(1);
    w->w.drop();
    tracked_ptr<Built> built = make_tracked<Built>(build_one());
    (void)made_here();
    tracked_ptr<Pooled<int>> pooled = make_tracked<Pooled<int>>();
    pooled->put(1);
    pooled->take();
    NeverMade m;
    m.add(1);
    local_moved(h);
    local_swapped(h);
    (void)across_vector();
    (void)across_parameter(std::string("x"));
    (void)scope_ends_before();
    (void)counted_across();
    (void)in_loop();
    (void)await_in_initializer();
    (void)unique_across();
    (void)of_parameter([s = std::string("x")] { return int(s.size()); }, 1);
    return size_t(local_dies()) + local_returned().size() + static_local() + references(h) + in_lambda() +
           by_reference(h) + a->view().size() + global_plain.size() + tls_text.size() + global_holder.v.size() + WithStatic::shared.size() +
           r->items.size();
}
