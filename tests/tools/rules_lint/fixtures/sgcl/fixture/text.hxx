// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py), a public header of the fixture tree: the forms of
// RULES 4 "Text in" and "Literals construct" (DESIGN 962). V4, a literal 0 or nullptr reaching a string_view
// parameter (a gate code); V5, a const string& or a string by value its function only reads (its form string_view);
// V6, a string by value its function keeps, V7, a string_view parameter its function copies into a string it keeps
// (both kept text, whose form is const string&) (information).
// The bodies lie in src/text.cxx, the unit that reads this header, and the findings stand at the declarations here;
// a few bodies are inline. Each line with an "expect:" comment says what the lint must find on it; a line without
// one must give nothing.
#pragma once
#include <sgcl/async/coroutine.h>
#include <sgcl/core/core.h>
#include <string>

namespace sgcl::fixture {
    // V5: only read
    size_t count_spaces(const string& text);                     // expect: S2, V5: its size and its characters
    bool has_prefix(const string& text, string_view prefix);     // expect: S2, V5: viewed, then a bool
    size_t measured(const string& text);                         // expect: S2, V5: passed on to a callee that reads
    size_t first_word(const string& text);                       // expect: S2, V5: a local view, a piece compared
    size_t std_count(const std::string& text);                   // expect: S1, V5: std's string, only read
    void complain(const string& text);                           // expect: S2, V5: into an outside error's message
    // the library's own errors are followed like any callee
    struct note_error {
        note_error(const string& op, const string& path) : op(op), path(path) {}  // expect: S2: kept in members
        string op;
        string path;
    };
    struct read_error {
        explicit read_error(const string& what) : size(what.size()) {}  // expect: S2, V5: only its size
        size_t size;
    };
    note_error make_note(const string& what);                    // expect: S2: into a library error that keeps it
    read_error make_read(const string& what);                    // expect: S2, V5: into a library error that reads it
    size_t inline_size(const string& text) { return text.size() + 1; }  // expect: S2, V5: an inline body
    // V5: not only read
    void remember(const string& text);                           // expect: S2: assigned to a field
    void collect(const string& text);                            // expect: S2: inserted into a container
    void later(const string& text);                              // expect: S2: captured by a lambda
    void hand_on(const string& text);                            // expect: S2: to a callee taking string by value
    void elsewhere(const string& text);                          // expect: S2: to a callee outside the unit
    void passed_keeping(const string& text);                     // expect: S2: to a callee of the unit that keeps
    const string& same(const string& text);                      // expect: S2: the same object returned
    string_slice head(const string& text);                       // expect: S2: the result points into it
    async::task<size_t> async_size(const string& text);          // expect: A2, S2: a coroutine's frame keeps it
    void each_name(const function<void(const string&)>& f);      // expect: none: a callback type, no parameter
    // the library's containers, followed into their bodies: a lookup reads, an insert keeps
    struct registry {
        bool known(const string& name) const { return named.contains(name); }    // expect: S2, V5: a lookup
        bool listed(const string& name) const { return sorted.contains(name); }  // expect: S2, V5: a lookup
        void add(const string& name, int v) { named.insert_or_assign(name, v); }  // expect: S2: an insert keeps it
        void note(const string& name) { sorted.insert(name); }                    // expect: S2: an insert keeps it
        void put(const string& name, int v) { named[name] = v; }                  // expect: S2: operator[] inserts it
        char first(const string& name) const { return name[0]; }                 // expect: S2, V5: the text indexed
        ordered_map<string, int> named;
        sorted_set<string> sorted;
    };
    struct sink {
        virtual void put(const string& text) { (void)text.size(); }  // expect: S2: a virtual's form is the base's
        virtual ~sink() = default;
    };
    // a string by value: only read (V5) or kept (V6)
    size_t length_of(string text);                               // expect: V5: only read
    void store(string text);                                     // expect: V6: moved into a field
    string forward_it(string text);                              // expect: V6: returned
    void hand_on_value(string text);                             // expect: V6: to a callee that keeps it
    async::task<size_t> async_length(string text);               // expect: none: a coroutine keeps it by value
    // V7
    void keep_view(string_view text);                            // expect: V7: a string copy assigned to a field
    void keep_in_list(string_view text);                         // expect: V7: a string copy inserted into a container
    void keep_one_step(string_view text);                        // expect: V7: a copy for a callee taking string
    string copy_out(string_view text);                           // expect: V7: a copy returned
    void keep_view_itself(string_view text);                     // expect: none: the view, never a string (V1's)
    size_t local_copy(string_view text);                         // expect: none: a local copy that dies
    size_t view_reads(string_view text);                         // expect: none: only reads
    size_t c_string(string_view text);                           // expect: none: a std::string for a call of libc
    size_t prepared(string_view text);                           // expect: none: a callee's own copy, only read here
    // V4
    void take_view(string_view text);
    void take_count(int n);
    size_t count_view(string_view text);
    struct shape {
        virtual ~shape() = default;
    };
    shape& shape_of(string_view text);
    struct named {
        explicit named(string_view text);
        int n = 0;
    };
    void defaulted(string_view text = nullptr);                  // expect: V4: a default no call should get
    void defaulted_text(string_view text = "");                  // expect: none
}
