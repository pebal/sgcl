// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py): the unit that reads sgcl/fixture/text.hxx, whose
// lines say what the lint must find for V5-V7 at the declarations; the calls of V4 stand here. Each line with an
// "expect:" comment says what the lint must find on it; a line without one must give nothing.
#include "../sgcl/fixture/text.hxx"
#include <cstddef>
#include <cstring>
#include <typeinfo>
#include <utility>

namespace {
    // an error from outside the library: it reads the text into its message
    struct problem_error {
        explicit problem_error(const sgcl::string& message);
    };
}

namespace sgcl::fixture {
    namespace {
        struct Store {
            string kept;
            vector<string> all;
            function<void()> job;
            string_view seen;  // expect: V1
        };
        size_t helper_reads(const string& t) { return t.size(); }
        void helper_keeps(string t) { (void)t; }
        void helper_stores(const string& t);
    }
    tracked_ptr<Store> store_of();
    void outside(const string& t);
    namespace {
        void helper_stores(const string& t) { store_of()->kept = t; }
    }

    size_t count_spaces(const string& text) {
        size_t n = 0;
        for (size_t i = 0; i < text.size(); ++i)
            if (text[i] == ' ') ++n;
        return n;
    }
    bool has_prefix(const string& text, string_view prefix) { return text.as_string_view().starts_with(prefix); }
    size_t measured(const string& text) { return helper_reads(text) + 1; }
    size_t first_word(const string& text) {
        string_view v = text.as_string_view();
        size_t at = v.find(' ');
        return v.substr(0, at) == "word" ? at : 0;
    }
    size_t std_count(const std::string& text) { return text.size(); }
    void complain(const string& text) { (void)problem_error(text); }
    note_error make_note(const string& what) { return note_error(what, what); }
    read_error make_read(const string& what) { return read_error(what); }

    void remember(const string& text) { store_of()->kept = text; }
    void collect(const string& text) { store_of()->all.push_back(text); }
    void later(const string& text) {
        store_of()->job = [text] { (void)text.size(); };
    }
    void hand_on(const string& text) { helper_keeps(text); }
    void elsewhere(const string& text) { outside(text); }
    void passed_keeping(const string& text) { helper_stores(text); }
    const string& same(const string& text) { return text; }
    string_slice head(const string& text) { return text.substr(0, 1); }
    async::task<size_t> async_size(const string& text) { co_return text.size(); }
    void each_name(const function<void(const string&)>& f) { f(string("name")); }

    size_t length_of(string text) { return text.size(); }
    void store(string text) { store_of()->kept = std::move(text); }
    string forward_it(string text) { return text; }
    void hand_on_value(string text) { helper_keeps(std::move(text)); }
    async::task<size_t> async_length(string text) { co_return text.size(); }

    void keep_view(string_view text) { store_of()->kept = string(text); }
    void keep_in_list(string_view text) { store_of()->all.push_back(string(text)); }
    void keep_one_step(string_view text) { helper_keeps(string(text)); }
    string copy_out(string_view text) { return string(text); }
    void keep_view_itself(string_view text) { store_of()->seen = text; }
    size_t local_copy(string_view text) {
        string copy(text);
        return copy.size();
    }
    size_t view_reads(string_view text) { return text.find(' '); }
    size_t c_string(string_view text) {
        const std::string name(text);  // the view is not terminated
        return std::strlen(name.c_str());
    }
    namespace {
        optional<std::string> folded(string_view text) {
            std::string out(text);
            for (auto& c : out) c = char(c | 0x20);
            return out;
        }
    }
    size_t prepared(string_view text) {
        auto f = folded(text);
        return f ? f->size() : 0;
    }

    void calls() {
        take_view(0);                       // expect: V4: the literal 0
        take_view(nullptr);                 // expect: V4
        take_view(NULL);                    // expect: V4
        take_view(string_view(nullptr));    // expect: V4: spelled as a view
        take_view("");                      // expect: none: a text
        take_count(0);                      // expect: none: an int parameter
        named a(0);                         // expect: V4: a constructor's parameter
        (void)named(nullptr);               // expect: V4
        defaulted();                        // expect: none: the default is reported where it is written
        static_assert(requires { take_view(nullptr); });  // expect: none: nothing runs in a requires-expression
        (void)sizeof(named(nullptr));       // expect: none: nor in sizeof
        using result = decltype(take_view(0));  // expect: none: nor in a decltype
        (void)sizeof(result*);
        (void)typeid(count_view(0));        // expect: none: nor in typeid of a value that is no polymorphic glvalue
        (void)typeid(shape_of(nullptr));    // expect: V4: typeid of a polymorphic glvalue runs the call
        (void)a;
    }
    auto typed() -> decltype(count_view(nullptr)) { return 0; }  // expect: none: a decltype in a declaration
}
