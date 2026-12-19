//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// A node container of std's (a list, a forward_list, a set, a map and their
// unordered kinds) read through a view's value form (review O6, package
// 1560): the value form is the program's code, which may erase the element
// std's iteration stands on, and that iteration holds nothing. The tools
// that call a value form of an element of such a container (debug_string,
// and diff_fields through debug_string's text and its pairs) copy the
// elements first (graph_walk_code's GraphWalk::gathered) and call it on
// the copies: what the container held when the walk began is given, an
// element erased meanwhile still is, one added is not. A string is copied
// into plain memory and given through one scratch string; a composite
// element (a list of vectors here) is copied whole into a block.
// On 3af9c684d the walk went on from the erased element on std's own
// iteration: a read of freed memory, which the test makes visible by taking
// the freed node's block back and filling it before the new element is
// added. A list, a forward_list, a set and an unordered_set then crashed
// (signal 11); each case runs in a child process of its own. A std map was safe there already (core's walk
// in the keys' order found each entry again by its key): its cases hold the
// gathered walk, which copies a map's entries too since package 1576, to the
// same answers.
#include <tests/types.h>

#include <tests/common/memory_meter.h>

#include <sgcl/core/field_list.h>
#include <sgcl/core/mapper.h>
#include <sgcl/encoding/graph.h>
#include <src/encoding/detail/plain_copies.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <forward_list>
#include <functional>
#include <list>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <tuple>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

using namespace sgcl;
using namespace sgcl::encoding;

namespace graph_std_gathered {
    // plain data of the test's own
    struct state_t {
        void* c = nullptr;
        void (*act)(void*) = nullptr;   // erases "e3" and adds "e9" (a map: their entries)
        bool armed = false;
        int calls = 0;
    };
    state_t st;

    // freed blocks taken back and filled, so that a walk reading the erased
    // node reads a pointer of all ones (kept to the child's end)
    void* junk[256];

    void take_back_freed() {
        size_t k = 0;
        for (size_t size = 16; size <= 256; size += 16) {
            for (int i = 0; i < 16 && k < 256; ++i) {
                junk[k] = std::malloc(size);
                std::memset(junk[k], 0xff, size);
                ++k;
            }
        }
    }

    // The value form of a string: its size times 1000, its first letter's
    // place in the alphabet times 10, its last digit ("e5" gives 2045, "f5"
    // 2055); armed, the first "e3" read erases "e3" from the container and
    // adds "e9" (2049)
    int64_t form(const std::string& s) {
        ++st.calls;
        const int64_t v = int64_t(s.size()) * 1000 + (s[0] - 'a') * 10 + (s.back() - '0');
        if (st.armed && s == "e3") {
            st.armed = false;
            st.act(st.c);   // s may be the erased element: not read after this
        }
        return v;
    }

    template<class C>
    struct holder {
        C l;

        void describe(field_list& f) {
            f.add("l", l);
        }
    };

    template<class C>
    mapper_view<holder<C>> view() {
        const mapper_view<std::string> sv([](const std::string& s) { return form(s); });
        return mapper_view<holder<C>>({{"l", &holder<C>::l, sv}});
    }

    std::string text_of(int i, char first = 'e') {
        return std::string(1, first) + char('0' + i);
    }

    // An element of the container: a string, or (the composite kind, which
    // the gathered walk copies whole into a block) a vector of one string
    template<class E>
    E element(const std::string& s) {
        if constexpr (std::is_same_v<E, std::string>) {
            return s;
        } else {
            return E{s};
        }
    }

    template<class E>
    const std::string& text_in(const E& e) {
        if constexpr (std::is_same_v<E, std::string>) {
            return e;
        } else {
            return e[0];
        }
    }

    // the containers: "e0" … "e7" ("f5" in place of "e5" for diff_fields' after)
    template<class C>
    C make(bool after) {
        C c;
        for (int i = 7; i >= 0; --i) {
            const std::string s = text_of(i, after && i == 5 ? 'f' : 'e');
            if constexpr (requires { typename C::mapped_type; }) {
                c.emplace(text_of(i, 'k'), s);
            } else if constexpr (requires { c.push_front(element<typename C::value_type>(s)); }) {
                c.push_front(element<typename C::value_type>(s));
            } else {
                c.insert(s);
            }
        }
        return c;
    }

    template<class C>
    void act(void* p) {
        C& c = *static_cast<C*>(p);
        if constexpr (requires { typename C::mapped_type; }) {
            c.erase(std::string("k3"));
            take_back_freed();
            c.emplace(std::string("k9"), std::string("e9"));
        } else if constexpr (requires { c.push_front(element<typename C::value_type>("")); }) {
            c.remove_if([](const typename C::value_type& e) { return text_in(e) == "e3"; });
            take_back_freed();
            c.push_front(element<typename C::value_type>("e9"));
        } else {
            c.erase(std::string("e3"));
            take_back_freed();
            c.insert(std::string("e9"));
        }
    }

    template<class C>
    bool holds(const C& c, const std::string& s) {
        for (const auto& e : c) {
            if constexpr (requires { typename C::mapped_type; }) {
                if (e.second == s) {
                    return true;
                }
            } else if (text_in(e) == s) {
                return true;
            }
        }
        return false;
    }

    // The value forms a text gives, in its order: its numbers of four digits
    // (a map's keys "k0" … give none)
    std::vector<int> numbers(const std::string& text) {
        std::vector<int> r;
        for (size_t i = 0; i + 4 <= text.size(); ++i) {
            const bool four = std::isdigit((unsigned char)text[i]) && std::isdigit((unsigned char)text[i + 1]) && std::isdigit((unsigned char)text[i + 2])
                              && std::isdigit((unsigned char)text[i + 3]) && (i == 0 || !std::isdigit((unsigned char)text[i - 1]))
                              && (i + 4 == text.size() || !std::isdigit((unsigned char)text[i + 4]));
            if (four) {
                r.push_back(std::atoi(text.substr(i, 4).c_str()));
                i += 3;
            }
        }
        return r;
    }

    // Whether a text gives exactly the forms of "e0" … "e7" ("f5" for "e5"
    // where after), each once: in the container's order where it has one
    // (a list's, a set's of the strings), in any order for the unordered
    // kinds (their text in their own order); acted: "e9" in place of "e3",
    // the container as the value form left it
    template<class C>
    bool gives_all(const std::string& text, bool after, bool acted = false) {
        std::vector<int> got = numbers(text);
        std::vector<int> want;
        for (int i = 0; i < 8; ++i) {
            want.push_back(after && i == 5 ? 2055 : acted && i == 3 ? 2049 : 2040 + i);
        }
        if constexpr (requires { typename C::key_compare; }) {
            std::sort(want.begin(), want.end());   // a set's order: the strings', "f5" after "e7", as the forms' numbers
        }
        if constexpr (requires { typename C::hasher; }) {
            std::sort(got.begin(), got.end());
            std::sort(want.begin(), want.end());
        }
        return got == want;
    }

    // The child's case: exits 0 where the tool gave what the container held
    // when the walk began, 3 where it gave anything else
    template<class C>
    void run(int tool) {
        holder<C> a{make<C>(false)};
        st = state_t{&a.l, &act<C>, true, 0};
        bool ok = false;
        std::string seen;
        if (tool == 0) {
            seen = std::string(debug_string(a, view<C>()).as_string_view());
            ok = gives_all<C>(seen, false);
        } else {
            // a list or a map: their pairs, the one change at "e5"'s place; a
            // set: compared whole, the one change its two texts, each a walk
            // of its own after the comparison (package 1653: the comparison
            // calls the value form, which acts there), so before's text gives
            // what the set holds then
            const holder<C> b{make<C>(true)};
            const vector<field_change> d = diff_fields(a, b, view<C>());
            seen = std::to_string(d.size());
            if (d.size() == 1) {
                const std::string before(d[0].before.as_string_view());
                const std::string after(d[0].after.as_string_view());
                seen += " " + std::string(d[0].path.as_string_view()) + ": " + before + " -> " + after;
                if constexpr (requires { typename C::key_compare; } || requires { typename C::hasher; }) {
                    if constexpr (requires { typename C::mapped_type; }) {
                        ok = before == "2045" && after == "2055";
                    } else {
                        ok = gives_all<C>(before, false, true) && gives_all<C>(after, true);
                    }
                } else {
                    ok = before == "2045" && after == "2055";
                }
            }
        }
        ok = ok && !st.armed && !holds(a.l, "e3") && holds(a.l, "e9");
        std::fprintf(stderr, "tool %d: %s (calls %d)\n", tool, seen.c_str(), st.calls);
        std::_Exit(ok ? 0 : 3);
    }

    template<class C>
    void both_tools() {
        GTEST_FLAG_SET(death_test_style, "threadsafe");
        EXPECT_EXIT(run<C>(0), ::testing::ExitedWithCode(0), "") << "debug_string";
        EXPECT_EXIT(run<C>(1), ::testing::ExitedWithCode(0), "") << "diff_fields";
    }
}

using namespace graph_std_gathered;

TEST(GraphStdGathered, AListReadThroughAValueFormGivesWhatItHeld) {
    both_tools<std::list<std::string>>();
}

// The composite kind: each element a std::vector of one string, the view's
// value form read inside it; the gathered walk copies such elements whole
TEST(GraphStdGathered, AListOfVectorsReadThroughAValueFormGivesWhatItHeld) {
    both_tools<std::list<std::vector<std::string>>>();
}

TEST(GraphStdGathered, AForwardListReadThroughAValueFormGivesWhatItHeld) {
    both_tools<std::forward_list<std::string>>();
}

TEST(GraphStdGathered, ASetReadThroughAValueFormGivesWhatItHeld) {
    both_tools<std::set<std::string>>();
}

TEST(GraphStdGathered, AnUnorderedSetReadThroughAValueFormGivesWhatItHeld) {
    both_tools<std::unordered_set<std::string>>();
}

TEST(GraphStdGathered, AMapReadThroughAValueFormGivesWhatItHeld) {
    both_tools<std::map<std::string, std::string>>();
}

TEST(GraphStdGathered, AnUnorderedMapReadThroughAValueFormGivesWhatItHeld) {
    both_tools<std::unordered_map<std::string, std::string>>();
}

// The program's operations on a std set or map (review R1-D1): an order, a
// hash, an allocator of the test's own. They make the table's
// calls_program true (core counts the program's order or hash at inserts),
// which on 7247f9e44 sent the set to its own iteration before the gathered
// walk was asked: the sets below ended by signal 11 there, under both tools
// (the OLDCODE line of this package's fix round 2). A std map under the program's operations is copied first
// as every std map is (package 1576) and given in the order of its keys'
// texts: an entry erased meanwhile is still given, one added is not
namespace graph_std_gathered {
    struct programs_less {
        bool operator()(const std::string& a, const std::string& b) const noexcept {
            return a < b;
        }
    };

    // FNV-1a over the characters: the program's own hash
    struct programs_hash {
        size_t operator()(const std::string& s) const noexcept {
            uint64_t h = 14695981039346656037ull;
            for (const char c : s) {
                h = (h ^ uint64_t(uint8_t(c))) * 1099511628211ull;
            }
            return size_t(h);
        }
    };

    template<class T>
    struct programs_allocator {
        using value_type = T;

        programs_allocator() = default;

        template<class U>
        programs_allocator(const programs_allocator<U>&) noexcept {}

        T* allocate(size_t n) {
            return std::allocator<T>().allocate(n);
        }

        void deallocate(T* p, size_t n) noexcept {
            std::allocator<T>().deallocate(p, n);
        }

        friend bool operator==(const programs_allocator&, const programs_allocator&) noexcept {
            return true;
        }
    };
}

TEST(GraphStdGathered, ASetUnderTheProgramsOrderReadThroughAValueFormGivesWhatItHeld) {
    both_tools<std::set<std::string, programs_less>>();
}

TEST(GraphStdGathered, AnUnorderedSetUnderTheProgramsHashReadThroughAValueFormGivesWhatItHeld) {
    both_tools<std::unordered_set<std::string, programs_hash>>();
}

TEST(GraphStdGathered, ASetUnderTheProgramsAllocatorReadThroughAValueFormGivesWhatItHeld) {
    both_tools<std::set<std::string, std::less<std::string>, programs_allocator<std::string>>>();
}

TEST(GraphStdGathered, AMapUnderTheProgramsOrderReadThroughAValueFormGivesWhatItHeld) {
    both_tools<std::map<std::string, std::string, programs_less>>();
}

TEST(GraphStdGathered, AnUnorderedMapUnderTheProgramsHashReadThroughAValueFormGivesWhatItHeld) {
    both_tools<std::unordered_map<std::string, std::string, programs_hash>>();
}

// What catches the next kind (review R1-D1): the decision itself, over every
// node container of std's, under the library's and the program's
// operations, with a view of its element type in force: always gathered (a
// map's entries then copied first and given in the order of the keys'
// texts: graph_for_each_entry, package 1576). On 0f1c59b08 a map under
// the program's order or hash answered checked (package 1567: one decision
// for every kind, the writers' too)
namespace graph_std_gathered {
    // a container of one element (the decision reads its first element for
    // a pair's and a tuple's parts)
    template<class C>
    C one() {
        C c;
        if constexpr (requires { typename C::mapped_type; }) {
            c.emplace(std::string("k0"), std::string("e0"));
        } else if constexpr (requires { c.push_back(element<typename C::value_type>("")); }) {
            c.push_back(element<typename C::value_type>("e0"));
        } else if constexpr (requires { c.push_front(element<typename C::value_type>("")); }) {
            c.push_front(element<typename C::value_type>("e0"));
        } else {
            c.insert(std::string("e0"));
        }
        return c;
    }

    template<class C>
    sgcl::encoding::detail::GraphWalk decided(const C& c = one<C>()) {
        const mapper_view<std::string> sv([](const std::string& s) { return int64_t(s.size()); });
        const sgcl::detail::CallView call = sgcl::detail::MapperAccess::call(sv);
        const sgcl::detail::ViewLink link{call.of, call.table, nullptr};
        sgcl::encoding::detail::GraphViews gv;
        return sgcl::encoding::detail::graph_walk_code(gv, &c, sgcl::detail::value_ops<C>(), &link, false);
    }
}

TEST(GraphStdGathered, EveryStdNodeKindUnderAViewIsGatheredOrFoundAgain) {
    using sgcl::encoding::detail::GraphWalk;
    using alloc = programs_allocator<std::string>;
    EXPECT_EQ(decided<std::list<std::string>>(), GraphWalk::gathered);
    EXPECT_EQ((decided<std::list<std::string, alloc>>()), GraphWalk::gathered);
    EXPECT_EQ(decided<std::forward_list<std::string>>(), GraphWalk::gathered);
    EXPECT_EQ(decided<std::list<std::vector<std::string>>>(), GraphWalk::gathered);
    EXPECT_EQ(decided<std::set<std::string>>(), GraphWalk::gathered);
    EXPECT_EQ((decided<std::set<std::string, programs_less>>()), GraphWalk::gathered);
    EXPECT_EQ((decided<std::set<std::string, std::less<std::string>, alloc>>()), GraphWalk::gathered);
    EXPECT_EQ(decided<std::multiset<std::string>>(), GraphWalk::gathered);
    EXPECT_EQ((decided<std::multiset<std::string, programs_less>>()), GraphWalk::gathered);
    EXPECT_EQ(decided<std::unordered_set<std::string>>(), GraphWalk::gathered);
    EXPECT_EQ((decided<std::unordered_set<std::string, programs_hash>>()), GraphWalk::gathered);
    EXPECT_EQ((decided<std::unordered_multiset<std::string, programs_hash>>()), GraphWalk::gathered);
    // maps, under the library's operations and the program's alike
    EXPECT_EQ((decided<std::map<std::string, std::string>>()), GraphWalk::gathered);
    EXPECT_EQ((decided<std::unordered_map<std::string, std::string>>()), GraphWalk::gathered);
    EXPECT_EQ((decided<std::map<std::string, std::string, programs_less>>()), GraphWalk::gathered);
    EXPECT_EQ((decided<std::unordered_map<std::string, std::string, programs_hash>>()), GraphWalk::gathered);
    // the control: a vector of std's is walked by index, never gathered
    EXPECT_EQ(decided<std::vector<std::string>>(), GraphWalk::checked);
    // a composite element's parts are read from the first element: an empty
    // list reads none, is not gathered, and its answer is not kept for the
    // type (the next list of the call, not empty, decides again)
    using LV = std::list<std::vector<std::string>>;
    const mapper_view<std::string> sv([](const std::string& s) { return int64_t(s.size()); });
    const sgcl::detail::CallView call = sgcl::detail::MapperAccess::call(sv);
    const sgcl::detail::ViewLink link{call.of, call.table, nullptr};
    sgcl::encoding::detail::GraphViews gv;
    const LV empty;
    const LV full = one<LV>();
    EXPECT_NE(sgcl::encoding::detail::graph_walk_code(gv, &empty, sgcl::detail::value_ops<LV>(), &link, false), GraphWalk::gathered);
    EXPECT_EQ(sgcl::encoding::detail::graph_walk_code(gv, &full, sgcl::detail::value_ops<LV>(), &link, false), GraphWalk::gathered);
}

// A tuple's parts under the one decision (package 1567, the writers' bound):
// read through the first element, a LATER part's type under the view
// gathers the container (a decision that looked at the first part alone
// would walk it on std's iteration); a tuple with no part under the view
// is walked as its kind says, not copied (on 0f1c59b08 the graph tools
// gathered every tuple under any view)
TEST(GraphStdGathered, ATuplesLaterPartUnderTheViewIsGathered) {
    using sgcl::encoding::detail::GraphWalk;
    using later = std::tuple<int64_t, std::string>;
    using deeper = std::tuple<double, std::pair<int64_t, std::string>>;
    using none = std::tuple<int64_t, int64_t>;
    EXPECT_EQ(decided<std::list<later>>(std::list<later>{later{1, "e0"}}), GraphWalk::gathered);
    EXPECT_EQ(decided<std::list<deeper>>(std::list<deeper>{deeper{1.5, {2, "e0"}}}), GraphWalk::gathered);
    EXPECT_EQ((decided<std::map<std::string, later>>(std::map<std::string, later>{{"k0", later{1, "e0"}}})), GraphWalk::gathered);
    EXPECT_NE(decided<std::list<none>>(std::list<none>{none{1, 2}}), GraphWalk::gathered);
}

// The copies per element (review O6): debug_string of n short strings
// (2 characters, none past the 22 libc++ keeps inside the string) through
// the value form, a std::list's gathered against a std::vector's, which is
// walked by index and copies nothing: the control, measured in the same run,
// whose per unit is the rest of the walk's cost (the value forms' results in
// the walk's holds, the text). The list's plain bytes per element above the
// control's: the end of each string, 8 bytes in a vector reserved once, and
// its 2 characters in one string grown by doubling, whose blocks sum to at
// most 4 times what it holds (8): at most 16, with 2 of slack for the
// allocator's size classes 18; at least 8. Its managed bytes: the one
// scratch element, none an element (at most 1 of slack). What one walk
// leaves to the next cycle is that scratch element (managed, counted in
// Debug only); the plain form waits on core list C14
namespace graph_std_gathered {
    template<class C>
    holder<C> strings(size_t n) {
        holder<C> h;
        for (size_t i = 0; i < n; ++i) {
            h.l.push_back(text_of(int(i % 8)));
        }
        return h;
    }

    struct cost {
        double managed;
        double unmanaged;
    };

    // per unit: the least of three runs at n and at 4n, (B(4n) - B(n)) / 3n
    template<class C>
    cost per_unit(size_t n) {
        auto at = [](size_t k, bool managed) {
            const holder<C> h = strings<C>(k);
            size_t s = debug_string(h, view<C>()).size();   // what a process makes once
            size_t best = SIZE_MAX;
            for (int r = 0; r < 3; ++r) {
                memory_meter m;
                s += debug_string(h, view<C>()).size();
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

TEST(GraphStdGathered, TheCopiesGrowByTheElementsBytes) {
    if (!memory_meter::managed_counted || !memory_meter::bounds_checked) {
        GTEST_SKIP() << "managed bytes are counted in Debug builds only";
    }
    st = state_t{};
    const cost list = per_unit<std::list<std::string>>(1000);
    const cost control = per_unit<std::vector<std::string>>(1000);
    std::printf("per unit: the list's managed %.1f B, plain %.1f B; the vector's managed %.1f B, plain %.1f B\n", list.managed, list.unmanaged,
                control.managed, control.unmanaged);
    EXPECT_LE(list.unmanaged - control.unmanaged, 18.0);
    EXPECT_GE(list.unmanaged - control.unmanaged, 8.0);
    EXPECT_LE(list.managed - control.managed, 1.0);
    const double bound = control.managed + control.unmanaged + 19.0;
    EXPECT_MEMORY_LINEAR([](size_t n) { return strings<std::list<std::string>>(n); }, [](const holder<std::list<std::string>>& h) {
        return debug_string(h, view<std::list<std::string>>()).size();
    }, memory_linearity::Options{.peak_per_unit = bound, .allocated_per_unit = bound});
}

// The composite copies per element (package 1567: the one copier's
// copy_plain, the writers' too): debug_string of n vectors of one short
// string through the value form, a std::list's gathered against a
// std::vector's, walked by index with no copy: the control, in the same run.
// debug_string gathers such a list twice, one after the other: its count
// walk and its writing walk each ask graph_walk_code, which answers
// gathered for every walk of a std node container under such a view (the
// count walk runs no value form here: what it gives is a number, which
// leads to no object),
// each freeing its copies when it ends (the test counts the gatherings). The list's managed bytes per element above
// the control's: two blocks of n copies (core's stage, a
// std::vector<std::string> of 24 bytes each), which a size class or whole
// 64 KB pages round up by less than 2: at most 96, at least 48. Its plain
// bytes: each copy's own buffer of one std::string (24 bytes, a 32-byte
// block of the allocator; its 2 characters inside it), twice: at most 64
// with 4 of slack, 68, at least 48. Both are freed or left to the block's
// sweep when each walk returns (the copies put to their default value at
// its end)
namespace graph_std_gathered {
    template<class C>
    holder<C> vectors(size_t n) {
        holder<C> h;
        for (size_t i = 0; i < n; ++i) {
            h.l.push_back(std::vector<std::string>{text_of(int(i % 8))});
        }
        return h;
    }

    template<class C>
    cost vectors_per_unit(size_t n) {
        auto at = [](size_t k, bool managed) {
            const holder<C> h = vectors<C>(k);
            size_t s = debug_string(h, view<C>()).size();   // what a process makes once
            size_t best = SIZE_MAX;
            for (int r = 0; r < 3; ++r) {
                memory_meter m;
                s += debug_string(h, view<C>()).size();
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

TEST(GraphStdGathered, TheCompositeCopiesGrowByTheirElements) {
    if (!memory_meter::managed_counted || !memory_meter::bounds_checked) {
        GTEST_SKIP() << "managed bytes are counted in Debug builds only";
    }
    st = state_t{};
    using L = std::list<std::vector<std::string>>;
    using V = std::vector<std::vector<std::string>>;
    const cost list = vectors_per_unit<L>(1000);
    const cost control = vectors_per_unit<V>(1000);
    std::printf("per unit: the list's managed %.1f B, plain %.1f B; the vector's managed %.1f B, plain %.1f B\n", list.managed, list.unmanaged,
                control.managed, control.unmanaged);
    EXPECT_LE(list.managed - control.managed, 96.0);
    EXPECT_GE(list.managed - control.managed, 48.0);
    EXPECT_LE(list.unmanaged - control.unmanaged, 68.0);
    EXPECT_GE(list.unmanaged - control.unmanaged, 48.0);
    {
        const holder<L> h = vectors<L>(4);
        const uint64_t before = sgcl::encoding::detail::plain_copies_gathered.count.load(std::memory_order_relaxed);
        sgcl::encoding::detail::plain_copies_gathered.armed.store(true, std::memory_order_relaxed);   // the library's count armed for this write alone
        (void)debug_string(h, view<L>());
        sgcl::encoding::detail::plain_copies_gathered.armed.store(false, std::memory_order_relaxed);
        EXPECT_EQ(sgcl::encoding::detail::plain_copies_gathered.count.load(std::memory_order_relaxed) - before, 2u);   // the count walk, then the writing walk
    }
    const double bound = control.managed + control.unmanaged + 96.0 + 68.0;
    EXPECT_MEMORY_LINEAR([](size_t n) { return vectors<L>(n); }, [](const holder<L>& h) {
        return debug_string(h, view<L>()).size();
    }, memory_linearity::Options{.peak_per_unit = bound, .allocated_per_unit = bound});
}
