//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The graph tools under a view's value form over a number or a text (DESIGN
// 1653): each tool takes a short way over values without parts (a number, a
// text, a container of them), and such a value under a form is none: what the
// form gives may be a record, a list or a pointer, and is what is written,
// compared, hashed and checked. The expected texts are the fields in their
// order, each value as the same tool writes what the form gave. On 5423c4ce3
// debug_string wrote the fields after a vector's opening bracket, the count
// of shared objects saw none a form reached, validate checked no record a
// form gave, diff_fields named a change whose two texts are the same, and
// deep_equal and deep_hash read the value under the form. Each case walks
// twice: inside the containers' own iterations, and by kept places, as past
// the thread's stack (the tests' hook).
#include <tests/common/memory_meter.h>
#include <tests/common/small_stack.h>
#include <tests/encoding/common.h>
#include <tests/types.h>
#include <sgcl/core/deque.h>
#include <sgcl/core/field_list.h>
#include <sgcl/core/list.h>
#include <sgcl/core/mapper.h>
#include <sgcl/core/sorted_map.h>
#include <sgcl/core/sorted_set.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/detail/graph.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <iterator>
#include <list>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

using namespace sgcl::encoding;

namespace graph_forms {
    using sgcl::mapper_view;
    using sgcl::vector;

    struct sub {
        int32_t s = 3;

        void describe(field_list& f) {
            f.add("s", s);
        }
    };

    // a field of the type with one after it
    template<class T>
    struct rec {
        T r{};
        sub also;

        void describe(field_list& f) {
            f.add("r", r);
            f.add("also", also);
        }
    };

    struct two {
        int32_t a = 0;
        int32_t b = 7;

        void describe(field_list& f) {
            f.add("a", a).max(5);
            f.add("b", b);
        }
    };

    std::string shown(const sgcl::string& s) {
        return std::string(s.as_string_view());
    }

    // The walks by kept places while one lives
    struct by_places {
        explicit by_places(bool on) {
            sgcl::encoding::detail::graph_walks_by_places = on;
        }
        ~by_places() {
            sgcl::encoding::detail::graph_walks_by_places = false;
        }
    };

    // v, same, whose values the form makes equal to v's, and other, whose
    // values it does not: the text, and what each tool answers
    template<class T, class V>
    void holds(const std::string& name, const V& view, const T& v, const T& same, const T& other, const std::string& text) {
        const rec<T> a{v, {}}, b{same, {}}, c{other, {}};
        for (bool places : {false, true}) {
            const by_places hook(places);
            const std::string at = name + (places ? ", by places" : "");
            EXPECT_EQ(shown(debug_string(a, view)), "{r: " + text + ", also: {s: 3}}") << at;
            EXPECT_TRUE(deep_equal(a, b, view)) << at;
            EXPECT_FALSE(deep_equal(a, c, view)) << at;
            EXPECT_EQ(deep_hash(a, view), deep_hash(b, view)) << at;
            EXPECT_NE(deep_hash(a, view), deep_hash(c, view)) << at;
            EXPECT_EQ(diff_fields(a, b, view).size(), 0u) << at;
            const auto d = diff_fields(a, c, view);
            EXPECT_GT(d.size(), 0u) << at;
            for (const auto& x : d) {
                EXPECT_NE(shown(x.before), shown(x.after)) << at;
                EXPECT_EQ(shown(x.path).substr(0, 2), "/r") << at;
            }
        }
    }

    // the same through the field's own view
    template<class T, class W>
    void holds_own(const std::string& name, const mapper_view<W>& own, const T& v, const T& same, const T& other, const std::string& text) {
        holds(name, mapper_view<rec<T>>({{"r", &rec<T>::r, own}, {"also", &rec<T>::also}}), v, same, other, text);
    }

    using S = std::string;
}

// A text whose form is its length: by the call's view over every text
TEST(GraphForms, ATextUnderACallsForm) {
    using namespace graph_forms;
    const mapper_view<S> length([](const S& s) { return int32_t(s.size()); });
    holds<S>("text", length, "1", "2", "33", "1");
    holds<std::vector<S>>("vector", length, {"1", "22"}, {"2", "33"}, {"333"}, "[1, 2]");
    holds<vector<S>>("sgcl vector", length, {"1", "22"}, {"2", "33"}, {"1", "2"}, "[1, 2]");
    holds<std::deque<S>>("deque", length, {"1", "22"}, {"2", "33"}, {"333"}, "[1, 2]");
    holds<std::array<S, 2>>("array", length, {"1", "22"}, {"2", "33"}, {"333", "4"}, "[1, 2]");
    holds<std::list<S>>("list", length, {"1", "22"}, {"2", "33"}, {"333"}, "[1, 2]");
    holds<sgcl::list<S>>("sgcl list", length, {"1", "22"}, {"2", "33"}, {"333"}, "[1, 2]");
    holds<std::set<S>>("set", length, {"1", "22"}, {"2", "33"}, {"1", "2"}, "[1, 2]");
    holds<sgcl::sorted_set<S>>("sgcl set", length, {"1", "22"}, {"2", "33"}, {"1", "2"}, "[1, 2]");
    holds<std::optional<S>>("optional", length, "1", "2", "33", "1");
    holds<std::map<S, S>>("map's value", length, {{"k", "1"}}, {{"k", "2"}}, {{"k", "33"}}, R"({"k": 1})");
    holds<sgcl::sorted_map<S, S>>("sgcl map's value", length, {{"k", "1"}}, {{"k", "2"}}, {{"k", "33"}}, R"({"k": 1})");
    holds<std::pair<S, int32_t>>("pair", length, {"1", 1}, {"2", 1}, {"33", 1}, "(1, 1)");
    holds<std::vector<std::vector<S>>>("vector of vectors", length, {{"1"}, {"22"}}, {{"2"}, {"33"}}, {{"333"}}, "[[1], [2]]");
    holds<std::vector<S>>("empty vector", length, {}, {}, {"333"}, "[]");
    // a map's key is no value a view stands over: its own text
    holds<std::map<S, int32_t>>("map's key", length, {{"k", 1}}, {{"k", 1}}, {{"l", 1}}, R"({"k": 1})");
}

// A number whose form is a record or a list: by the entry's own view
TEST(GraphForms, ANumberUnderAnEntrysForm) {
    using namespace graph_forms;
    const mapper_view<int32_t> record([](const int32_t& n) { return two{n / 10, 7}; });
    const mapper_view<int32_t> row([](const int32_t& n) { return std::vector<double>(size_t(n / 10), 0.5); });
    holds_own<int32_t>("number", record, 10, 11, 20, "{a: 1, b: 7}");
    holds_own<std::optional<int32_t>>("optional", record, 10, 11, 20, "{a: 1, b: 7}");
    holds_own<std::vector<int32_t>>("vector", record, {10, 20}, {11, 21}, {30}, "[{a: 1, b: 7}, {a: 2, b: 7}]");
    holds_own<std::array<int32_t, 2>>("array", record, {10, 20}, {11, 21}, {30, 20}, "[{a: 1, b: 7}, {a: 2, b: 7}]");
    holds_own<std::list<int32_t>>("list", record, {10, 20}, {11, 21}, {30}, "[{a: 1, b: 7}, {a: 2, b: 7}]");
    holds_own<sgcl::sorted_set<int32_t>>("set", record, {10, 20}, {11, 21}, {30}, "[{a: 1, b: 7}, {a: 2, b: 7}]");
    holds_own<std::map<S, int32_t>>("map", record, {{"k", 10}}, {{"k", 11}}, {{"k", 20}}, R"({"k": {a: 1, b: 7}})");
    holds_own<int32_t>("number as a list", row, 10, 11, 20, "[0.5]");
    holds_own<std::vector<int32_t>>("vector as lists", row, {10, 20}, {11, 21}, {30}, "[[0.5], [0.5, 0.5]]");
    const mapper_view<S> length([](const S& s) { return int32_t(s.size()); });
    holds_own<std::vector<S>>("vector of texts", length, {"1", "22"}, {"2", "33"}, {"333"}, "[1, 2]");
}

// A form over a byte stands before the bytes' own text, in every tool, in
// every container of bytes: two values equal under it are written alike
TEST(GraphForms, BytesUnderAForm) {
    using namespace graph_forms;
    using bytes = vector<byte>;
    const mapper_view<byte> tens([](const byte& b) { return int(b) / 10; });
    const bytes x = {byte(10), byte(20)}, same = {byte(11), byte(21)}, other = {byte(30)};
    holds_own<std::array<byte, 2>>("array", tens, {byte(10), byte(20)}, {byte(11), byte(21)}, {byte(30), byte(20)}, "[1, 2]");
    holds_own<std::list<byte>>("list", tens, {byte(10)}, {byte(11)}, {byte(30)}, "[1]");
    holds_own<std::set<byte>>("set", tens, {byte(10)}, {byte(11)}, {byte(30)}, "[1]");
    holds_own<byte>("byte", tens, byte(10), byte(11), byte(30), "1");
    holds_own<bytes>("no bytes", tens, {}, {}, other, "[]");
    holds_own<vector<bytes>>("lists of bytes", tens, {x, {}}, {same, {}}, {other}, "[[1, 2], []]");
    holds_own<bytes>("bytes", tens, x, same, other, "[1, 2]");
    // without the form: their own text
    EXPECT_EQ(debug_string(x), "h'0a14'");
    // where they differ under it, element by element, as numbers do
    const auto d = diff_fields(rec<bytes>{x, {}}, rec<bytes>{{byte(11), byte(30)}, {}}, mapper_view<rec<bytes>>({{"r", &rec<bytes>::r, tens}}));
    ASSERT_EQ(d.size(), 1u);
    EXPECT_EQ(d[0].path, "/r/1");
    EXPECT_EQ(d[0].before, "2");
    EXPECT_EQ(d[0].after, "3");
}

// A form that gives a pointer: an object two values lead to is one object,
// marked once, and a cycle through a form ends
TEST(GraphForms, AFormThatGivesAnObject) {
    using namespace graph_forms;
    tracked_ptr<sub> shared = make_tracked<sub>();
    const mapper_view<S> to_shared([&shared](const S&) { return shared; });
    const rec<std::vector<S>> r{{"a", "b"}, {}};
    const rec<S> one{"a", {}};
    for (bool places : {false, true}) {
        const by_places hook(places);
        EXPECT_EQ(shown(debug_string(r, to_shared)), "{r: [#1={s: 3}, #1#], also: {s: 3}}");
        EXPECT_EQ(shown(debug_string(one, to_shared)), "{r: {s: 3}, also: {s: 3}}");
    }
    tracked_ptr<rec<S>> loop = make_tracked<rec<S>>();
    const mapper_view<S> to_loop([&loop](const S&) { return loop; });
    EXPECT_EQ(shown(debug_string(*loop, to_loop)), "#1={r: #1#, also: {s: 3}}");
    (void)deep_hash(*loop, to_loop);   // nodiscard: that it ends is what is tested
    EXPECT_TRUE(deep_equal(*loop, *loop, to_loop));
    EXPECT_TRUE(diff_fields(*loop, *loop, to_loop).empty());
    EXPECT_TRUE(validate(*loop, to_loop).empty());
}

// The record a form gives is checked by its constraints (two's a: 5 at most)
TEST(GraphForms, ValidateChecksWhatAFormGives) {
    using namespace graph_forms;
    const mapper_view<int32_t> record([](const int32_t& n) { return two{n, 7}; });
    auto paths = [&](const auto& v) {
        using R = std::remove_cvref_t<decltype(v)>;
        const mapper_view<R> view({{"r", &R::r, record}, {"also", &R::also}});
        std::string s;
        for (const auto& e : validate(v, view)) {
            s += shown(e.path()) + " ";
        }
        return s;
    };
    for (bool places : {false, true}) {
        const by_places hook(places);
        EXPECT_EQ(paths(rec<int32_t>{6, {}}), "/r/a ");
        EXPECT_EQ(paths(rec<int32_t>{5, {}}), "");
        EXPECT_EQ(paths(rec<std::vector<int32_t>>{{1, 6, 9}, {}}), "/r/1/a /r/2/a ");
        EXPECT_EQ(paths(rec<std::list<int32_t>>{{1, 6}, {}}), "/r/1/a ");
        EXPECT_EQ(paths(rec<std::map<S, int32_t>>{{{"k", 6}}, {}}), "/r/k/a ");
        EXPECT_EQ(paths(rec<std::optional<int32_t>>{6, {}}), "/r/a ");
    }
}

// The value form's getter, the program's code, erases an element of what is
// walked, empties it or puts in more, at every one of its calls in turn, in
// the first value and in the second: the walk gives an answer or ends in
// std::logic_error, and no getter is given a text that is no longer there.
// What is taken out is kept to the run's end, so its place is no other
// text's and is told by its address
namespace graph_forms {
    enum class tool { debug_string, deep_hash, deep_equal, diff_fields, validate };
    constexpr const char* tool_names[] = {"debug_string", "deep_hash", "deep_equal", "diff_fields", "validate"};
    enum class op { erase, empty, grow };
    constexpr const char* op_names[] = {"erase", "empty", "grow"};

    struct acts {
        void* at = nullptr;
        void (*act)(void*, op) = nullptr;
        op what = op::erase;
        int when = 0;   // the call that acts, from 1
        int calls = 0;
        bool fired = false;
        int gone_read = 0;
        std::vector<const void*> gone;
    };
    acts now;

    int32_t acting(const S& s) {
        ++now.calls;
        if (std::find(now.gone.begin(), now.gone.end(), static_cast<const void*>(&s)) != now.gone.end()) {
            ++now.gone_read;
            return 0;   // its text not read: it may be destroyed
        }
        const int32_t r = int32_t(s.size());
        if (now.calls == now.when) {
            now.fired = true;
            now.act(now.at, now.what);
        }
        return r;
    }

    // The places of the texts a value holds
    template<class T>
    void places_of(const T& v, std::vector<const void*>& out) {
        if constexpr (std::is_same_v<T, S>) {
            out.push_back(&v);
        } else if constexpr (requires { v.first; v.second; }) {
            places_of(v.first, out);
            places_of(v.second, out);
        } else if constexpr (requires { v.has_value(); }) {
            if (v) {
                places_of(*v, out);
            }
        } else {
            for (const auto& e : v) {
                if constexpr (requires { typename T::mapped_type; }) {
                    places_of(e.second, out);   // a key is no value a form stands over
                } else {
                    places_of(e, out);
                }
            }
        }
    }

    // A value of n elements (texts past a string's own buffer, each of
    // another length)
    template<class T>
    T filled(int n) {
        T v{};
        auto text = [](int i) { return S(size_t(40 + i), 'a'); };
        if constexpr (requires { v.has_value(); }) {
            if (n) {
                v.emplace(text(0), text(1));
            }
        } else {
            for (int i = 0; i < n; ++i) {
                if constexpr (requires { typename T::mapped_type; }) {
                    if constexpr (std::is_same_v<typename T::mapped_type, S>) {
                        v.emplace(S(1, char('a' + i)), text(i));
                    } else {
                        v.emplace(S(1, char('a' + i)), typename T::mapped_type(text(i), text(i + 1)));
                    }
                } else if constexpr (requires { typename T::key_type; }) {
                    v.insert(text(i));
                } else if constexpr (std::is_same_v<typename T::value_type, S>) {
                    v.push_back(text(i));
                } else {
                    v.push_back(typename T::value_type(text(i), text(i + 1)));
                }
            }
        }
        return v;
    }

    // what the act took out, kept to the run's end: the run's own
    // container, which the act reaches while the run lasts
    template<class T>
    vector<T>* taken_out = nullptr;

    // A container of the library whose nodes core's walk holds
    template<class T>
    constexpr bool NodeHeld = false;
    template<class T>
    constexpr bool NodeHeld<sgcl::list<T>> = true;
    template<class T>
    constexpr bool NodeHeld<sgcl::sorted_set<T>> = true;
    template<class K, class T>
    constexpr bool NodeHeld<sgcl::sorted_map<K, T>> = true;

    constexpr int Held = 10;   // past the 8 elements a set is matched without hashing

    template<class T>
    void change(void* p, op what) {
        T& v = *static_cast<T*>(p);
        std::vector<const void*> before, after;
        places_of(v, before);
        if constexpr (NodeHeld<T>) {
            // in place: the nodes of a list moved elsewhere are elements
            // still (the walk holds each and gives it), an erased one is not
            if (what == op::empty) {
                v.clear();
            } else if (what == op::erase) {
                v.erase(std::prev(v.end()));
            } else {
                T more = filled<T>(Held + 20);
                for (auto i = std::next(more.begin(), Held); i != more.end(); ++i) {
                    v.insert(v.end(), *i);
                }
            }
        } else {
            taken_out<T>->push_back(std::move(v));
            v = filled<T>(what == op::erase ? Held - 1 : what == op::empty ? 0 : Held + 20);
        }
        places_of(v, after);
        for (const void* x : before) {
            if (std::find(after.begin(), after.end(), x) == after.end()) {
                now.gone.push_back(x);
            }
        }
    }

    struct checked_length {
        int32_t n = 0;

        void describe(field_list& f) {
            f.add("n", n).min(0);
        }
    };

    // One walk, the act at the call when; whether it fired
    template<class T>
    bool acted(const char* kind, tool t, op what, bool second, int when, bool places) {
        vector<T> out;
        taken_out<T> = &out;
        tracked_ptr<rec<T>> a = make_tracked<rec<T>>(rec<T>{filled<T>(Held), {}});
        tracked_ptr<rec<T>> b = make_tracked<rec<T>>(rec<T>{filled<T>(Held), {}});
        now = acts{second ? &b->r : &a->r, &change<T>, what, when, 0, false, 0, {}};
        const mapper_view<S> form(acting);
        const mapper_view<S> record([](const S& s) { return checked_length{acting(s)}; });
        const by_places hook(places);
        bool threw = false;
        bool same = true;
        try {
            switch (t) {
                case tool::debug_string:
                    same = !debug_string(*a, form).empty();
                    break;
                case tool::deep_hash:
                    (void)deep_hash(*a, form);
                    break;
                case tool::deep_equal:
                    same = deep_equal(*a, *b, form);
                    break;
                case tool::diff_fields:
                    same = diff_fields(*a, *b, form).empty();
                    break;
                case tool::validate:
                    same = validate(*a, record).empty();
                    break;
            }
        } catch (const std::logic_error&) {
            threw = true;
        }
        const bool fired = now.fired;
        const std::string at = std::string(kind) + " " + tool_names[int(t)] + " " + op_names[int(what)] + (second ? " in the second" : " in the first")
            + " at call " + std::to_string(when) + (places ? ", by places" : "");
        EXPECT_EQ(now.gone_read, 0) << at;
        EXPECT_GT(now.calls, 0) << at;
        EXPECT_TRUE(fired || (same && !threw)) << at;   // nothing changed: equal values
        now = acts{};
        taken_out<T> = nullptr;
        return fired;
    }

    template<class T>
    void acted_everywhere(const char* kind) {
        for (tool t : {tool::debug_string, tool::deep_hash, tool::deep_equal, tool::diff_fields, tool::validate}) {
            for (op what : {op::erase, op::empty, op::grow}) {
                for (bool second : {false, true}) {
                    if (second && t != tool::deep_equal && t != tool::diff_fields) {
                        continue;
                    }
                    for (bool places : {false, true}) {
                        int when = 1;
                        while (acted<T>(kind, t, what, second, when, places)) {
                            ++when;
                        }
                        EXPECT_GT(when, 1) << kind << " " << tool_names[int(t)];
                    }
                }
            }
        }
    }
}

TEST(GraphForms, AFormThatChangesWhatIsWalked) {
    using namespace graph_forms;
    using P = std::pair<S, S>;
    acted_everywhere<std::vector<S>>("vector");
    acted_everywhere<vector<S>>("sgcl vector");
    acted_everywhere<std::vector<P>>("vector of pairs");
    acted_everywhere<std::optional<P>>("optional pair");
    acted_everywhere<std::list<S>>("list");
    acted_everywhere<sgcl::list<S>>("sgcl list");
    acted_everywhere<std::set<S>>("set");
    acted_everywhere<sgcl::sorted_set<S>>("sgcl set");
    acted_everywhere<std::map<S, S>>("map");
    acted_everywhere<sgcl::sorted_map<S, S>>("sgcl map");
    acted_everywhere<std::map<S, P>>("map of pairs");
    acted_everywhere<sgcl::sorted_map<S, P>>("sgcl map of pairs");
}

// The same texts, the same form: what was wrong before the walks tested it
TEST(GraphForms, TheSecondValueGoneUnderTheFirstsForm) {
    using namespace graph_forms;
    for (bool places : {false, true}) {
        EXPECT_TRUE(acted<std::vector<S>>("vector", tool::deep_equal, op::empty, true, 1, places));
        EXPECT_TRUE(acted<std::vector<S>>("vector", tool::diff_fields, op::empty, true, 1, places));
        EXPECT_TRUE(acted<std::set<S>>("set", tool::deep_equal, op::empty, true, Held + 1, places));
    }
}

// A ring of objects each of which the form of a text of the one before
// gives, walked on a thread of 128 KB: the objects wait on the walk's own
// stack, none inside another's walk, and the ring ends where it closes
namespace graph_forms {
    struct ring_link {
        S next;
        int32_t n = 0;

        void describe(field_list& f) {
            f.add("next", next);
            f.add("n", n);
        }
    };
}

TEST(GraphForms, ARingOfFormsOnASmallStack) {
    using namespace graph_forms;
    constexpr int Links = 2000;
    vector<tracked_ptr<ring_link>> ring;
    vector<tracked_ptr<ring_link>> other;
    for (int i = 0; i < Links; ++i) {
        ring.push_back(make_tracked<ring_link>(ring_link{std::to_string((i + 1) % Links), i}));
        other.push_back(make_tracked<ring_link>(ring_link{std::to_string((i + 1) % Links), i}));
    }
    small_stack::on_stack([&] {
        int calls = 0;
        vector<tracked_ptr<ring_link>>* from = &ring;
        const mapper_view<S> to_next([&](const S& s) {
            ++calls;
            return (*from)[size_t(std::stoi(s))];
        });
        const std::string text = shown(debug_string(*ring[0], to_next));
        EXPECT_EQ(text.substr(0, 11), "#1={next: {");
        EXPECT_NE(text.find("next: #1#"), std::string::npos);
        EXPECT_EQ(calls, 2 * Links);   // once where the shared objects are counted, once where they are written
        calls = 0;
        (void)deep_hash(*ring[0], to_next);   // nodiscard: the count of calls is what is tested
        EXPECT_LE(calls, 5 * (Links + 1));   // the page's bound on a cycle's objects, the value among them
        calls = 0;
        EXPECT_TRUE(validate(*ring[0], to_next).empty());
        EXPECT_EQ(calls, Links);
        calls = 0;
        EXPECT_TRUE(deep_equal(*ring[0], *other[0], to_next));
        EXPECT_LE(calls, 2 * Links);
        calls = 0;
        EXPECT_TRUE(diff_fields(*ring[0], *other[0], to_next).empty());
        EXPECT_LE(calls, 2 * Links);
    }, 128 * 1024);
}

// What deep_equal holds for an element a form reads: a std::list's of the
// second value copied into a block (graph_copies: a std::string of 24 bytes,
// which a size class or whole 64 KB pages round up by less than 2) and its
// place kept (8 bytes in a list grown by doubling), the first's copied as
// text (its 2 characters and where they end, 8 bytes, in buffers of which
// one is grown by doubling); against a std::vector, walked by index with no
// copy: the control, in the same run. So at most 48 bytes of managed and
// 8 x 3 + 2 x 3 + 8 = 38 of plain memory an element above the control's,
// and no less than 12 managed, half the copy (the two sizes measured are
// rounded up differently)
namespace graph_forms {
    struct cost {
        double managed;
        double plain;
    };

    template<class C>
    cost equal_per_unit(size_t n) {
        const mapper_view<S> length([](const S& s) { return int32_t(s.size()); });
        auto at = [&](size_t k, bool managed) {
            const rec<C> a{C(k, "ab"), {}};
            const rec<C> b{C(k, "cd"), {}};
            size_t s = deep_equal(a, b, length);   // what a process makes once
            size_t best = SIZE_MAX;
            for (int r = 0; r < 3; ++r) {
                memory_meter m;
                s += deep_equal(a, b, length);
                m.stop();
                best = std::min(best, managed ? m.managed().allocated_bytes : m.unmanaged().allocated_bytes);
            }
            memory_linearity::keep(&s);
            return double(best);
        };
        const double units = double(3 * n);
        return cost{(at(4 * n, true) - at(n, true)) / units, (at(4 * n, false) - at(n, false)) / units};
    }
}

TEST(GraphForms, MemoryOfAWalkUnderAForm) {
    using namespace graph_forms;
    if (!memory_meter::managed_counted || !memory_meter::bounds_checked) {
        GTEST_SKIP() << "managed bytes are counted in Debug builds only";
    }
    const cost list = equal_per_unit<std::list<S>>(2000);
    const cost control = equal_per_unit<std::vector<S>>(2000);
    std::printf("deep_equal under a form, per element: the list's managed %.1f B, plain %.1f B; the vector's managed %.1f B, plain %.1f B\n", list.managed,
                list.plain, control.managed, control.plain);
    EXPECT_LE(list.managed - control.managed, 48.0);
    EXPECT_GE(list.managed - control.managed, 12.0);
    EXPECT_LE(list.plain - control.plain, 38.0);
    const double bound = control.managed + control.plain + 48.0 + 38.0;
    EXPECT_MEMORY_LINEAR([](size_t n) { return rec<std::list<S>>{std::list<S>(n, "ab"), {}}; }, [](const rec<std::list<S>>& r) {
        const mapper_view<S> length([](const S& s) { return int32_t(s.size()); });
        return size_t(deep_equal(r, r, length));
    }, memory_linearity::Options{.peak_per_unit = bound, .allocated_per_unit = bound});
}
