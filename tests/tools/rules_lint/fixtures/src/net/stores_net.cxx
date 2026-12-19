// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py), a unit of src/net: G6 (a store of a state that a
// peer's requests or input may fill), package 1270. A row stands at the field's declaration; each line with an
// "expect:" comment says what the lint must find on it; a line without one must give nothing. M5 (package 1401)
// reads the same growths: a managed array of a made record's chain, grown and never shrunk.
#include <sgcl/core/core.h>
#include <sgcl/core/vector.h>
#include "../../sgcl/net/fixture_stores.hxx"

#include <sgcl/core/deque.h>
#include <sgcl/core/inplace_vector.h>
#include <sgcl/core/map.h>
#include <sgcl/core/string.h>

#include <cstddef>
#include <optional>

namespace sgcl::fixture::stores {
    // the header's HeldInner, which its HeldState holds (a state only the header makes), grown here through a
    // reference to it alone (no state in the chain); the unit calls nothing of the header's that makes the state
    void grow_inner(HeldInner& in, int v) {
        in.queue.push_back(v);
    }

    struct Session {
        sgcl::vector<int> messages;   // expect: G6, M5: an element of a state's map, grown through operator[]
    };
    struct Queue {
        sgcl::vector<int> items;   // expect: G6, M5: held by value in a state
    };
    // a state: made by make_tracked
    struct State {
        sgcl::vector<int> pending;            // expect: G6, M5: grown with no compare of its size
        sgcl::vector<int> kept;               // expect: G6, M5: grown after a compare of its size
        sgcl::map<int, Session> sessions;     // expect: G6: grown by operator[]
        Queue queue;
        sgcl::deque<int> through_reference;    // expect: G6, M5: grown through a local reference
        sgcl::map<int, int> by_key;            // expect: G6: grown after a compare of an iterator alone: no size compare
        sgcl::vector<int> counted;             // expect: G6, M5: grown after a compare of a local holding its size
        std::optional<int> last;              // an optional's emplace grows nothing
        sgcl::vector<char> buffer;            // expect: M5: a buffer of characters (G6 leaves it)
        sgcl::string text;                    // a string
        sgcl::vector<int> made;               // grown in the constructor alone
        sgcl::inplace_vector<int, 8> few;     // a fixed capacity

        State() { made.push_back(1); }
    };
    // a parser's per-call tables: only a stack holds it
    struct Parser {
        sgcl::vector<int> stack;
        void push(int v) { stack.push_back(v); }
    };

    void receive(State& st, int v) {
        st.pending.push_back(v);
        if (st.kept.size() < 16) st.kept.push_back(v);
        st.sessions[v].messages.push_back(v);
        st.queue.items.emplace_back(v);
        auto& r = st.through_reference;
        r.push_back(v);
        if (st.by_key.find(v) == st.by_key.end()) st.by_key[v] = v;
        const size_t held = st.counted.size();
        if (held < 32) st.counted.push_back(v);
        st.last.emplace(v);
        st.buffer.push_back(char(v));
        st.text = st.text + "x";
        st.few.push_back(v);
        Parser p;
        p.push(v);
    }

    // package 1341: a record reached first ten levels deep, at the walk's last level (Far holds Level1 ... Level9,
    // Level9 holds Hub), then one level deep (Near holds Hub): Hub's store DeepStore is held through Near, whichever
    // state the walk reads first (a record seen at its last level was not read again where it lies nearer, so
    // DeepStore was held or not by the order of the states' addresses)
    struct DeepStore {
        sgcl::vector<int> items;   // expect: G6, M5: held through Near, two levels down, after Far's ten
    };
    struct Hub {
        DeepStore store;
    };
    struct Level9 { Hub hub; };
    struct Level8 { Level9 next; };
    struct Level7 { Level8 next; };
    struct Level6 { Level7 next; };
    struct Level5 { Level6 next; };
    struct Level4 { Level5 next; };
    struct Level3 { Level4 next; };
    struct Level2 { Level3 next; };
    struct Level1 { Level2 next; };
    struct Far {
        Level1 next;
    };
    struct Near {
        Hub hub;
    };
    void grow_deep(DeepStore& d, int v) {
        d.items.push_back(v);
    }

    void made() {
        auto far = make_tracked<Far>();
        auto near = make_tracked<Near>();
        grow_deep(near->hub.store, 3);
        (void)far;
        tracked_ptr<HeldLog> log = make_tracked<HeldLog>();   // the header's HeldLog made managed here alone
        (void)log;
        auto st = make_tracked<State>();
        receive(*st, 1);
        tracked_ptr<registry> r = make_tracked<registry>();
        r->add(2);
    }
}
