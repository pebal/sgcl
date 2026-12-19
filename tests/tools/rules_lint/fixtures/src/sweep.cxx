// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py): a destructor the collector runs (RULES 3.8, core
// README "The rules" 5), code D3. The collector destroys a class the unit makes managed (make_tracked<T>,
// tracked_ptr<T>, weak_ptr<T>) and every class such an object holds by value, on its own threads, in any order: a
// tracked_ptr member is read through if_alive(), a member holding a tracked word is never copied nor stored into, and a
// member container is cleared or left to its destructor, never erased from. Each line with an "expect:" comment says
// what the lint must find on it; a line without one must give nothing.
#include <sgcl/core/core.h>
#include <sgcl/core/list.h>
#include <sgcl/core/vector.h>
#include <sgcl/core/weak_ptr.h>

#include <utility>
#include <vector>

using namespace sgcl;

struct Peer {
    int n = 0;
    void touch() {}
};

void keep_pointer(tracked_ptr<Peer> p);
void look_at(const tracked_ptr<Peer>& p);
void look_at_text(const string& s);
void keep_text(string s);

struct Part {
    tracked_ptr<Peer> inner;
    ~Part() {
        inner->touch();  // expect: D3: a class held by value in a managed one
    }
};

struct Node {
    tracked_ptr<Peer> peer;
    tracked_ptr<Peer> other;
    weak_ptr<Peer> watcher;
    string name;
    list<int> items;
    vector<tracked_ptr<Peer>> peers;
    std::vector<int> plain;  // expect: M1: a growing std container in a managed object (information)
    Part part;
    tracked_ptr<Peer> many[2];

    ~Node() {
        peer->touch();                     // expect: D3: through ->
        (*peer).touch();                   // expect: D3: through *
        int n = peer->n;                   // expect: D3
        tracked_ptr<Peer> copy = peer;     // expect: D3: a copy into a local
        keep_pointer(other);               // expect: D3: a copy into an argument by value
        auto moved = std::move(other);     // expect: D3: a move is a copy
        weak_ptr<Peer> w = watcher;        // expect: D3: a weak_ptr copied
        keep_text(name);                   // expect: D3: a string holds a tracked word
        auto lambda = [p = peer] { (void)p; };  // expect: D3: a capture copies it
        copy = peer;                       // expect: D3: copied by an assignment
        peer = copy;                       // expect: D3: a store into the dying object
        items.pop_front();                 // expect: D3: a member container
        items.erase(items.begin());        // expect: D3
        peers.pop_back();                  // expect: D3
        many[0]->touch();                  // expect: D3: an array member's element
        part.inner->touch();               // expect: D3: a member of a member
        if (auto p = peer.if_alive()) p->touch();  // expect: none: the rule's form
        if (peer) look_at(peer);           // expect: none: bool, and a const reference
        if (peer.get() == other.get()) n++;  // expect: none: the raw reads
        if (peer == other) n++;            // expect: none: a comparison
        look_at_text(name);                // expect: none: by const reference
        (void)name.size();                 // expect: none: a handle's method in place
        peer = nullptr;                    // expect: none: a null stored
        other.reset();                     // expect: none: reset() with no argument
        items.clear();                     // expect: none: clearing is the rule's form
        plain.pop_back();                  // expect: none: a std container of plain data
        (void)n;
        (void)lambda;
    }
};

// a node keeping its elements in a union ends them in place (RULES 3.7): the explicit destructor reads nothing
struct Leaf {
    unsigned count = 0;
    union {
        tracked_ptr<Peer> values[2];
    };
    Leaf() noexcept {}
    ~Leaf() {
        for (auto i = count; i > 0; --i) {
            values[i - 1].~tracked_ptr();  // expect: E1: an element ended in place, no D3 (E1 is information)
        }
    }
};

tracked_ptr<Leaf> make_leaf() {
    return make_tracked<Leaf>();
}

// a class nothing makes managed: its destructor runs on its own thread
struct OnStack {
    tracked_ptr<Peer> peer;
    ~OnStack() {
        peer->touch();  // expect: none: not a managed class
    }
};

// a template made managed: read in its instantiation, reported at the template's line
template<class T>
struct Holder {
    tracked_ptr<T> held;
    ~Holder() {
        held->touch();  // expect: D3
    }
};

tracked_ptr<Node> make_node() {
    return make_tracked<Node>();
}

tracked_ptr<Holder<Peer>> make_holder() {
    return make_tracked<Holder<Peer>>();
}

void on_stack() {
    OnStack s;
    (void)s;
}

// package 1341 (review D3): a class two managed classes hold by value names the least of them by name in its row,
// whatever the order of their addresses (ZetaHolder is declared first, so its address is the lower one)
struct SharedPart {
    tracked_ptr<Peer> inner;
    ~SharedPart() {
        inner->touch();  // expect: D3: held by value in two managed classes
    }
};

struct ZetaHolder {
    SharedPart part;
};

struct AlphaHolder {
    SharedPart part;
};

tracked_ptr<ZetaHolder> make_zeta() {
    return make_tracked<ZetaHolder>();
}

tracked_ptr<AlphaHolder> make_alpha() {
    return make_tracked<AlphaHolder>();
}
