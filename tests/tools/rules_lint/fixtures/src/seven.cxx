// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py): the unit that reads sgcl/fixture/seven.hxx, the codes
// of DESIGN 1052 (V11, V12, H4, H5, P4, R3, K5); its bodies, and P4's functions. Each line with an "expect:" comment
// says what the lint must find on it; a line without one must give nothing.
#include "../sgcl/fixture/seven.hxx"
#include <sgcl/core/sorted_multimap.h>
#include <chrono>
#include <iterator>
#include <unordered_map>
#include <utility>

namespace sgcl::fixture {
    // ---- V11: the instantiations ------------------------------------------------------------------------------------
    template_keeper<int> make_keeper() { return template_keeper<int>(string("a")); }
    callback_keeper make_callback() { return callback_keeper(string("b"), [] {}); }
    template_reader<int> make_reader() { return template_reader<int>(string("c")); }
    concat_keeper<int> make_concat() { return concat_keeper<int>(string("e")); }
    dependent_keeper<string> make_dependent() { return dependent_keeper<string>(string("d")); }
    plain_keeper::plain_keeper(string name)
    : _name(std::move(name)) {
    }

    // ---- V12: the bodies ---------------------------------------------------------------------------------------------
    void log_text(const char* text) { (void)text; }
    void log_two(int level, char const* text) { (void)level; (void)text; }
    void log_alias(c_text text) { (void)text; }
    named_text::named_text(const char* name) { n = name ? 1 : 0; }
    bool operator==(const named_text& a, const char* b) { return a.n == (b ? 1 : 0); }
    void fill_text(char* out, size_t n) { if (n) out[0] = 0; }
    void literal_text(const char (&text)[4]) { (void)text; }
    void many_texts(const char* const* list, size_t n) { (void)list; (void)n; }
    void read_view(string_view text) { (void)text; }
    void on_text(void (*f)(const char*)) { f("x"); }
    namespace detail {
        void detail_text(const char* text) { (void)text; }
    }

    // ---- H4, H5: the bodies, each testing its word ---------------------------------------------------------------------
    int untested_handle::size() const { return _s ? _s->n : 0; }
    int tested_handle::size() const { return _s ? _s->n : 0; }
    int temporary_handle::size() const { return _s ? _s->n : 0; }
    assigned_handle assigned_handle::make() { return assigned_handle(); }
    int assigned_handle::size() const { return _s ? _s->n : 0; }
    int refused_handle::size() const { return _s ? _s->n : 0; }
    int bare_handle::size() const { return _s ? _s->n : 0; }
    stateful_handle::stateful_handle()
    : _s(make_tracked<HandleFixtureState>()) {
    }
    int stateful_handle::size() const { return _s->n; }
    made_only_handle::made_only_handle(int n)
    : _s(make_tracked<HandleFixtureState>()) {
        _s->n = n;
    }
    int made_only_handle::size() const { return _s ? _s->n : 0; }
    int template_handle_user() { return template_handle<int>().size(); }
    int member_handle_user() {
        handle_owner<long>::member_handle h;
        return h.size();
    }

    // ---- P4 ----------------------------------------------------------------------------------------------------------
    namespace {
        void refill(flat_map<int, int>& m) { m.clear(); }
        struct P4Holder {
            flat_map<int, int> entries;
            int read() {
                auto& v = entries[1];
                entries.erase(2);
                return v;   // expect: P4: a field of this, erased
            }
        };
    }
    // a flat map: every insertion and erasure invalidates
    int p4_flat(flat_map<int, int>& m) {
        auto& v = m[1];
        m.insert({2, 2});
        return v;   // expect: P4: an insertion into a flat map
    }
    // a node map: an erasure invalidates the erased element's alone (undecided)
    int p4_erase(map<int, int>& m) {
        auto& v = m.at(1);
        m.erase(2);
        return v;   // expect: P4: undecided
    }
    // a node map's clear
    int p4_clear(map<int, int>& m) {
        auto it = m.find(1);
        m.clear();
        return it == m.end() ? 0 : it->second;   // expect: P4: cleared
    }
    // std's unordered map: an insertion may rehash, which invalidates its iterators. The lint knows the iterator by
    // its name in std's internals (libc++'s __hash_map_iterator here; the tool's iteratorName, package 1459): this
    // line fails when no name of the predicate matches a real iterator
    int p4_unordered(std::unordered_map<int, int>& u) {
        auto it = u.find(1);
        u.emplace(2, 2);
        return it == u.end() ? 0 : it->second;   // expect: P4: an iterator after a rehash
    }
    // ... and never its references
    int p4_unordered_reference(std::unordered_map<int, int>& u) {
        auto& v = u[1];
        u.emplace(2, 2);
        return v;
    }
    // a range-for over a flat map erasing: the loop's own iterator, at the erasure
    void p4_loop(flat_map<int, int>& m) {
        for (auto&& [k, v] : m) {
            if (k == v) m.erase(k);   // expect: P4: the range-for's iterator
        }
    }
    // the same over a node map: the erased element may be the current one (undecided)
    void p4_node_loop(map<int, int>& m) {
        for (auto&& [k, v] : m) {
            if (k == v) m.erase(k);   // expect: P4: undecided
        }
    }
    // a function that takes the map by non-const reference (undecided)
    int p4_call(flat_map<int, int>& m) {
        auto& v = m[1];
        refill(m);
        return v;   // expect: P4: a call taking the map
    }
    // a raw pointer to an element
    int p4_pointer(flat_map<int, int>& m) {
        int* p = &m[1];
        m.clear();
        return *p;   // expect: P4: a pointer
    }
    int p4_field() {
        P4Holder h;
        return h.read();
    }
    // the forms it must not list: an insertion into a node map (its page: never invalid)
    int p4_insert_node(map<int, int>& m) {
        auto& v = m[1];
        m.insert({2, 2});
        return v;
    }
    // an iterator found again after the erasure
    int p4_refound(flat_map<int, int>& m) {
        auto it = m.find(1);
        m.erase(2);
        it = m.find(1);
        return it == m.end() ? 0 : it->second;
    }
    // a path that returns after the clear
    int p4_returned(flat_map<int, int>& m, bool x) {
        auto& v = m[1];
        if (x) {
            m.clear();
            return 0;
        }
        return v;
    }
    // an erasure that leaves the loop
    void p4_break(flat_map<int, int>& m) {
        for (auto&& [k, v] : m) {
            if (k == v) {
                m.erase(k);
                break;
            }
        }
    }
    // a holder made after the change
    int p4_after(flat_map<int, int>& m) {
        m.clear();
        auto& v = m[1];
        return v;
    }
    // a copy, no holder
    int p4_copy(flat_map<int, int>& m) {
        int v = m[1];
        m.clear();
        return v;
    }
    // a copy of an element whose type is a pointer: it points where the element pointed, not into the map (D1 of the
    // review)
    int p4_pointer_copy(flat_map<int, int*>& m) {
        int* p = m[1];
        m.clear();
        return p ? *p : 0;
    }
    // a copy of a tracked_ptr element, over a node map and over a flat map (net's DotConn::take)
    namespace {
        struct P4Item {
            int n = 0;
        };
    }
    int p4_tracked_copy(map<int, tracked_ptr<P4Item>>& m) {
        auto it = m.find(1);
        if (it == m.end()) return 0;
        tracked_ptr<P4Item> w = it->second;
        m.erase(it);
        return w ? w->n : 0;
    }
    int p4_tracked_copy_flat(flat_map<int, tracked_ptr<P4Item>>& m) {
        auto it = m.find(1);
        if (it == m.end()) return 0;
        tracked_ptr<P4Item> w = it->second;
        m.erase(it);
        return w ? w->n : 0;
    }
    // sorted_multimap's clear (D4 of the review), and a local iterator of a hash map after a rehash and an insertion
    int p4_multi(sorted_multimap<int, int>& m) {
        auto it = m.find(1);
        m.clear();
        return it == m.end() ? 0 : it->second;   // expect: P4: sorted_multimap
    }
    int p4_local(map<int, int>& m) {
        auto b = m.begin(0);
        m.rehash(64);
        return b == m.end(0) ? 0 : b->second;   // expect: P4: a local iterator after a rehash
    }
    int p4_local_insert(map<int, int>& m) {
        auto b = m.begin(0);
        m.insert({2, 2});
        return b == m.end(0) ? 0 : b->second;   // expect: P4: undecided, only a growing insertion
    }
    // a call that changes nothing
    int p4_const(map<int, int>& m) {
        auto& v = m.at(1);
        bool has = m.contains(2);
        return has ? v : 0;
    }
    // another map changed
    int p4_other(flat_map<int, int>& m, flat_map<int, int>& n) {
        auto& v = m[1];
        n.clear();
        return v;
    }
    // a reference to the map is the same map
    int p4_alias(flat_map<int, int>& m) {
        auto& same = m;
        auto& v = same[1];
        m.clear();
        return v;   // expect: P4: through an alias of the map
    }
    // a structured binding of an emplace into an unordered map, then an insertion
    int p4_emplaced(std::unordered_map<int, int>& u) {
        auto [it, made] = u.emplace(1, 1);
        u.emplace(2, 2);
        return made ? it->second : 0;   // expect: P4: the binding's iterator
    }
    // a swap of std: the holders follow their elements
    int p4_swapped(flat_map<int, int>& m, flat_map<int, int>& n) {
        auto it = m.find(1);
        std::swap(m, n);
        return it == n.end() ? 0 : it->second;
    }
    // package 1467: a node map's end(), which no erasure invalidates, is no erased element's (sorted_map's erase_if):
    // none; an end() assigned another position before the erasure is listed as before
    int p4_end(sorted_multimap<int, int>& m) {
        int erased = 0;
        for (auto it = m.begin(), last = m.end(); it != last;) {
            if (it->second) {
                it = m.erase(it);
                ++erased;
            } else {
                ++it;
            }
        }
        return erased;
    }
    int p4_end_assigned(sorted_multimap<int, int>& m) {
        auto last = m.end();
        last = m.find(3);
        m.erase(1);
        return last == m.end() ? 0 : last->second;   // expect: P4: undecided, no end() any more
    }
    // the review of package 1467 (D1): an end() moved off the end before the erasure may be the erased element's,
    // whatever moves it: a step of its own operators, a call taking it by non-const reference, a non-const method
    using EndIt = sorted_multimap<int, int>::iterator;
    void p4_step_back(EndIt& it) {
        --it;
    }
    int p4_end_stepped(sorted_multimap<int, int>& m) {
        auto last = m.end();
        --last;
        m.erase(1);
        return last->second;   // expect: P4: undecided, the end stepped back
    }
    int p4_end_stepped_post(sorted_multimap<int, int>& m) {
        auto last = m.end();
        last--;
        m.erase(1);
        return last->second;   // expect: P4: undecided, a postfix step
    }
    int p4_end_advanced(sorted_multimap<int, int>& m) {
        auto last = m.end();
        std::advance(last, -1);
        m.erase(1);
        return last->second;   // expect: P4: undecided, std::advance takes it by reference
    }
    int p4_end_swapped(sorted_multimap<int, int>& m) {
        auto last = m.end();
        auto first = m.begin();
        std::swap(last, first);
        m.erase(1);
        return last == m.end() ? 0 : last->second;   // expect: P4: undecided, std::swap takes it by reference
    }
    int p4_end_helped(sorted_multimap<int, int>& m) {
        auto last = m.end();
        p4_step_back(last);
        m.erase(1);
        return last->second;   // expect: P4: undecided, a helper takes it by reference
    }

    // ---- R3 ----------------------------------------------------------------------------------------------------------
    namespace {
        void r3_fire(void*) {}
    }
    void R3Self::arm() {
        timer = async::detail::add_timer(std::chrono::milliseconds(5), tracked_ptr<R3Self>(this), &r3_fire);   // expect: R3: this
    }
    void R3Self::arm_locked() {
        auto me = self.lock();
        timer = async::detail::add_timer(std::chrono::milliseconds(5), me, &r3_fire);   // expect: R3: a weak field's lock()
    }
    void R3Self::arm_weak() {
        timer = async::detail::add_weak_timer(clock::now(), weak_ptr<void>(self.lock()), &r3_fire);
    }
    void R3Pool::put(const tracked_ptr<R3Pool>& me, int id) {
        tracked_ptr<R3Expiry> e = make_tracked<R3Expiry>();
        e->pool = me;
        e->id = id;
        async::detail::add_timer(std::chrono::milliseconds(5), e, &r3_fire);   // expect: R3: a call of the unit passes p to p->put
    }
    void R3Pool::put_unknown(const tracked_ptr<R3Pool>& me, int id) {
        tracked_ptr<R3Expiry> e = make_tracked<R3Expiry>();
        e->pool = me;
        e->id = id;
        async::detail::add_timer(std::chrono::milliseconds(5), e, &r3_fire);   // expect: R3/info: a parameter no call shows, undecided: information (DESIGN 1076)
    }
    void R3Pool::put_dedicated(int id) {
        tracked_ptr<R3Expiry> e = make_tracked<R3Expiry>();
        e->id = id;
        async::detail::add_timer(std::chrono::milliseconds(5), e, &r3_fire);
    }
    void r3_pool_user(const tracked_ptr<R3Pool>& p) { p->put(p, 1); }
    async::stop_source R3Tick::start() {
        return async::every(std::chrono::milliseconds(5), [self = tracked_ptr<R3Tick>(this)] { self->tick(); });   // expect: R3: a ticker
    }
    async::stop_source R3Tick::start_weak() {
        return async::every(std::chrono::milliseconds(5), [weak = weak_ptr<R3Tick>(tracked_ptr<R3Tick>(this))] {
            if (auto self = weak.lock()) self->tick();
        });
    }
    void R3Tick::tick() {}

    // ---- K5 ----------------------------------------------------------------------------------------------------------
    namespace {
        // the fixture's own helper by the name the code knows
        string url_in_message(const net::url& u) { return u.to_string(); }
        string url_in_message(const string& text) { return text; }
        // a helper of an error's name that hands its parameter to url_in_message on one path only (D3 of the review)
        fixture_error half_helped_error(const string& target, bool x) {
            if (x) return fixture_error(11, url_in_message(target));
            return fixture_error(12, target);
        }
        // a helper of another name that hands its parameter raw to an error (the review's probe)
        fixture_error helped_half(const string& target, bool x) {
            if (x) return fixture_error(13, url_in_message(target));
            return fixture_error(14, target);
        }
        // a function of the unit building the error, the parameter through url_in_message (net's status_error)
        fixture_error helped_error(const string& target) { return fixture_error(9, url_in_message(target)); }
        // a helper of another name handing the text only to helped_error (net/http's async_download, download and
        // status_error): helped one level down, none
        fixture_error nested_send(const string& target) { return helped_error(target); }
        // the text decides only the code: none reaches the message (R1 of the re-review)
        fixture_error coded(const string& s) { return fixture_error(s.empty() ? 23 : 24, string_view("fixed")); }
        // the text through a local copy into the message (R1 of the re-review)
        fixture_error copied(const string& s) {
            string t = s;
            return fixture_error(26, t);
        }
        // a callee returning literals alone: the text of its argument goes nowhere (R2 of the re-review; pkcs11's
        // parse_uri)
        const char* reason(string_view uri) { return uri.empty() ? "empty" : "bad"; }
    }
    fixture_error::fixture_error(int c, string_view text)
    : code(c) {
        (void)text;
    }
    fixture_error k5_text(const net::url& u) {
        return fixture_error(1, u.to_string());   // expect: K5: a url's text
    }
    fixture_error k5_concat(const net::url& u) {
        return fixture_error(2, string::concat("connect ", u.to_string()));   // expect: K5: through a concatenation
    }
    fixture_error k5_named(string_view base_url) {
        return fixture_error(3, base_url);   // expect: K5: undecided, a text named as a URL
    }
    fixture_error k5_local(const net::url& u) {
        string shown = u.to_string();
        return fixture_error(4, shown);   // expect: K5: through a local
    }
    fixture_error k5_helper(const net::url& u) {
        return fixture_error(5, url_in_message(u));
    }
    fixture_error k5_host(const net::url& u) {
        return fixture_error(6, u.host());
    }
    fixture_error k5_other(string_view name) {
        return fixture_error(7, name);
    }
    namespace {
        fixture_error fixture_url_error(string_view text) { return fixture_error(8, text); }
    }
    fixture_error k5_function(const net::url& u) {
        return fixture_url_error(u.to_string());   // expect: K5: a function named as an error
    }
    fixture_error k5_half(const net::url& u) {
        return half_helped_error(u.to_string(), false);   // expect: K5: one path of the helper is raw
    }
    fixture_error k5_hidden(const net::url& u) {
        return helped_half(u.to_string(), false);   // expect: K5: followed one call deep
    }
    fixture_error k5_nested(const net::url& u) {
        return nested_send(u.to_string());
    }
    fixture_error k5_coded(const net::url& u) {
        return coded(u.to_string());
    }
    fixture_error k5_copied(const net::url& u) {
        return copied(u.to_string());   // expect: K5: through a local copy in the helper
    }
    fixture_error k5_reason(string_view base_url) {
        return fixture_error(1, string("x: ") + reason(base_url));
    }
    // a text named as a URL handed to the helper above: none
    fixture_error k5_helped(string_view base_url) {
        return helped_error(string(base_url));
    }
}
