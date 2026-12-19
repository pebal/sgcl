//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The stencil's walk over a value of the program (render through a view,
// DESIGN 1514, 1522): the program's own code run inside the walk changes the
// container, the optional or the variant holding the place the walk stands
// in. The walk throws logic_error before it reads such a place again, never
// gives the program's code a destroyed object, and writes what it wrote
// before for a value nothing changes (the digest taken on the base).
#include <tests/types.h>
#include <tests/txt/kept_places.h>
#include <tests/common/small_stack.h>
#include <sgcl/core/variant.h>
#include <sgcl/txt/stencil.h>

#include <cstdio>
#include <stdexcept>
#include <string>
#include <vector>

namespace stencil_kept {
    using namespace kept_places;

    struct outcome {
        int fired = 0;
        int seen_dead = 0;
        bool threw = false;
        std::string text;   // the render, or the logic_error's message
    };

    // Whether the open container's change stops the stencil's walk: a
    // vector's, a deque's or an optional's where the element is read again
    // after the code; a map of the library's has each entry's node held
    // (package 1559), the entries added not written, and goes on as a list's
    // or a sorted map's iteration does
    inline constexpr bool stencil_stops(kind c, bool read_after) {
        return !node_based(c) && c != kind::map && read_after;
    }

    // One render, inside a frame that never touched the value
    template<class F>
    SGCL_NOINLINE outcome run(F&& f) {
        outcome o;
        off_frame([&] { f(o); });
        return o;
    }

    template<class T, class V>
    void render_into(outcome& o, const char* source, const T& value, const V& view) {
        const txt::stencil t(string{source});
        try {
            o.text = std::string(t.render(value, view).as_string_view());
        } catch (const std::logic_error& e) {
            o.threw = true;
            o.text = e.what();
        }
        o.fired = st.fired;
        o.seen_dead = st.seen_dead;
        st.armed = false;
        st.parent = nullptr;
    }

    bool says_changed(const outcome& o) {
        return o.threw && o.text.find("the program's code changed the value while it was walked") != std::string::npos;
    }

    template<kind C, code K>
    std::string what(const char* change) {
        return std::string("a ") + name_of(C) + " of elements with a " + name_of(K) + ", " + change;
    }

    // The leaf's holder changed: the container lies in an element of an
    // outer vector the code grows (both rows hold an element of id 1; the
    // first row's fires)
    template<kind C, code K>
    outcome render_holder(bool armed) {
        using E = element_t<K>;
        using Cn = container_t<C, E>;
        return run([&](outcome& r) {
            outer<Cn> v;
            v.tag = 1;
            v.rows.push_back(holder<Cn>{1, filled<C, E>(), 7});
            v.rows.push_back(holder<Cn>{2, filled<C, E>(), 8});
            st = state_t{nullptr, &grow_rows<Cn>, armed, 1, fire_field_of(K)};
            render_into(r, "{{.}}", v, outer_view<C, K>());
        });
    }

    template<kind C, code K>
    void holder_cell(int& cells) {
        if constexpr (supported(C, K)) {
            ++cells;
            const auto o = render_holder<C, K>(true);
            const std::string w = what<C, K>("the holder's vector grown");
            EXPECT_EQ(o.fired, 1) << w;
            EXPECT_EQ(o.seen_dead, 0) << w;
            EXPECT_TRUE(says_changed(o)) << w << ": " << o.text.substr(0, 200);
        }
    }

    // The open container changed: the bag's own container grown (an
    // optional emptied)
    template<kind C, code K>
    outcome render_open(bool armed, bool grown_first) {
        using E = element_t<K>;
        using Cn = container_t<C, E>;
        return run([&](outcome& r) {
            bag<Cn> b;
            b.tag = 1;
            b.items = filled<C, E>();
            st = state_t{&b, open_act<C, Cn>(), armed, 1, fire_field_of(K)};
            if constexpr (C != kind::optional) {
                if (grown_first) {
                    grow_items<Cn>();
                }
            }
            render_into(r, "{{.}}", b, bag_view<C, K>());
        });
    }

    template<kind C, code K>
    void open_cell(int& cells) {
        if constexpr (changes(C)) {
            ++cells;
            const auto o = render_open<C, K>(true, false);
            const std::string w = what<C, K>(C == kind::optional ? "the optional emptied" : "the container grown");
            EXPECT_EQ(o.fired, 1) << w;
            EXPECT_EQ(o.seen_dead, 0) << w;
            if (stencil_stops(C, read_after(K))) {
                EXPECT_TRUE(says_changed(o)) << w << ": " << o.text.substr(0, 200);
            } else {
                EXPECT_FALSE(o.threw) << w << ": " << o.text.substr(0, 200);
                if constexpr (C == kind::vector || C == kind::deque) {
                    // by index, the count read again: the grown container
                    EXPECT_EQ(o.text, (render_open<C, K>(false, true).text)) << w;
                }
            }
        }
    }

    template<kind C>
    void every_code(int& holder_cells, int& open_cells) {
        holder_cell<C, code::getter>(holder_cells);
        holder_cell<C, code::text_form>(holder_cells);
        holder_cell<C, code::describe>(holder_cells);
        holder_cell<C, code::value_form>(holder_cells);
        holder_cell<C, code::representation>(holder_cells);
        holder_cell<C, code::scalar_value_form>(holder_cells);
        open_cell<C, code::getter>(open_cells);
        open_cell<C, code::text_form>(open_cells);
        open_cell<C, code::describe>(open_cells);
        open_cell<C, code::value_form>(open_cells);
        open_cell<C, code::representation>(open_cells);
        open_cell<C, code::scalar_value_form>(open_cells);
    }

    template<kind... Cs>
    void every_kind(int& holder_cells, int& open_cells) {
        (every_code<Cs>(holder_cells, open_cells), ...);
    }

    // FNV-1a over the texts
    void digest_add(uint64_t& h, const std::string& s) {
        for (unsigned char c : s) {
            h = (h ^ c) * 0x100000001b3ull;
        }
        h = (h ^ 0xffu) * 0x100000001b3ull;
    }

    template<kind C, code K>
    void digest_cell(uint64_t& h, int& n) {
        if constexpr (supported(C, K)) {
            ++n;
            digest_add(h, render_holder<C, K>(false).text);
            if constexpr (changes(C)) {
                digest_add(h, render_open<C, K>(false, false).text);
                if constexpr (C != kind::optional) {
                    digest_add(h, render_open<C, K>(false, true).text);
                }
            }
        }
    }

    template<kind... Cs>
    void digest_kinds(uint64_t& h, int& n) {
        ((digest_cell<Cs, code::getter>(h, n), digest_cell<Cs, code::text_form>(h, n), digest_cell<Cs, code::describe>(h, n),
          digest_cell<Cs, code::value_form>(h, n), digest_cell<Cs, code::representation>(h, n), digest_cell<Cs, code::scalar_value_form>(h, n)),
         ...);
    }

    // A record of plain members, its sizes drawn from a fixed seed
    struct plain_rec {
        int32_t id = 0;
        string name;
        vector<int32_t> nums;
        vector<string> words;
        sorted_map<string, int32_t> counts;
        optional<double> ratio;
        std::tuple<int32_t, string, bool> trio;
        vector<vector<int32_t>> grid;
        void describe(field_list& f) {
            f.add("id", id);
            f.add("name", name);
            f.add("nums", nums);
            f.add("words", words);
            f.add("counts", counts);
            f.add("ratio", ratio);
            f.add("trio", trio);
            f.add("grid", grid);
        }
    };

    uint64_t next(uint64_t& s) {
        s ^= s << 13;
        s ^= s >> 7;
        s ^= s << 17;
        return s;
    }

    SGCL_NOINLINE std::string render_plain(uint64_t& s, const char* source) {
        std::string out;
        off_frame([&] {
            plain_rec r;
            r.id = int32_t(next(s) % 100000);
            r.name = string("n" + std::to_string(next(s) % 1000));
            const size_t n = size_t(next(s) % 40);
            for (size_t i = 0; i < n; ++i) {
                r.nums.push_back(int32_t(next(s) % 2001) - 1000);
                r.words.push_back(string("w" + std::to_string(next(s) % 97)));
                r.counts[string("c" + std::to_string(next(s) % 50))] = int32_t(i);
            }
            if (next(s) % 2) {
                r.ratio = double(next(s) % 1000) / 8.0;
            }
            r.trio = {int32_t(n), string("t"), (next(s) % 2) != 0};
            for (size_t i = 0; i < n % 7; ++i) {
                r.grid.push_back(vector<int32_t>{int32_t(i), int32_t(n)});
            }
            const txt::stencil t(string{source});
            out = std::string(t.render(r, mapper_view<plain_rec>()).as_string_view());
        });
        return out;
    }

    // The variant: the alternative's describe gives the variant another
    // alternative
    struct other {
        int32_t n = 0;
        void describe(field_list& f) {
            f.add("n", n);
        }
    };
    struct vbag {
        int32_t tag = 0;
        variant<vel, other> v;
        void describe(field_list& f) {
            f.add("tag", tag);
            f.add("v", v).tagged("kind", {"vel", "other"});
        }
    };
    void switch_alternative() {
        static_cast<vbag*>(st.parent)->v = other{9};
    }

    // An object behind a pointer: its getter lets go of the program's last
    // pointer to it and collects; the rest of its fields still owed
    struct pnode {
        int32_t id = 0;
        ptext a;
        int32_t tail = 0;
        tracked_ptr<pnode> next;
    };
    struct pbag {
        int32_t tag = 0;
        tracked_ptr<pnode> head;
    };
    void drop_head() {
        static_cast<pbag*>(st.parent)->head.reset();
    }
    // the node made in a frame of its own, so that no word of the test's
    // frame holds it
    SGCL_NOINLINE void put_head(pbag& b) {
        tracked_ptr<pnode> n = make_tracked<pnode>();
        n->id = 5;
        n->a = ptext(7);
        n->tail = 105;
        b.head = n;
    }

    template<class C>
    void erase_first() {
        auto& items = static_cast<bag<C>*>(st.parent)->items;
        items.erase(items.begin());
    }
    template<class C>
    void erase_others() {
        auto& items = static_cast<bag<C>*>(st.parent)->items;
        for (auto it = items.begin(); it != items.end();) {
            if (it->second.id != st.fire_id) {
                it = items.erase(it);
            } else {
                ++it;
            }
        }
    }
    template<class C>
    void erase_and_insert() {
        auto& items = static_cast<bag<C>*>(st.parent)->items;
        items.erase(items.begin());
        items.push_back(el(50, 150));
    }
}

using namespace stencil_kept;

// The product: every container kind with every kind of the program's code,
// the leaf's holder changed (always a throw) and the open container changed
// (a throw where a vector's, a deque's or an optional's element is read
// again; by index the grown container otherwise; a list's or a map's walk
// goes on, a map's added entries not written)
TEST(StencilKeptPlaces, EveryContainerWithEveryKindOfCode) {
    int holder_cells = 0;
    int open_cells = 0;
    every_kind<kind::vector, kind::deque, kind::array, kind::list, kind::map, kind::sorted_map, kind::tuple, kind::optional>(holder_cells, open_cells);
    // 8 kinds by 6 codes, a tuple's 4 viewed codes left out; 6 kinds that
    // change in place by 6 codes
    EXPECT_EQ(holder_cells, 44);
    EXPECT_EQ(open_cells, 36);
}

// A deque's element erased ahead of the walk by a text form, which reads the
// element no more: the walk goes on by index and passes over one element
TEST(StencilKeptPlaces, AnElementErasedAheadIsPassedOver) {
    using C = deque<ptext>;
    const auto o = run([](outcome& r) {
        bag<C> b;
        b.tag = 1;
        for (int32_t k = 0; k < 8; ++k) {
            b.items.push_back(ptext(k));
        }
        st = state_t{&b, &erase_first<C>, true, 2, 0};
        render_into(r, "{{ range items }}{{ . }},{{ end }}", b, bag_view<kind::deque, code::text_form>());
    });
    EXPECT_EQ(o.fired, 1);
    EXPECT_EQ(o.seen_dead, 0);
    EXPECT_FALSE(o.threw) << o.text;
    // 0, 1 and 2 read before the erase; index 3 then holds 4
    EXPECT_EQ(o.text, "0,1,2,4,5,6,7,");
}

// The limit: an erase and an insert that leave the count and the first
// element's place as they were are not seen; the element read on is alive
TEST(StencilKeptPlaces, AnEraseAndAnInsertKeepingCountAndPlaceAreNotSeen) {
    using C = vector<el>;
    const auto o = run([](outcome& r) {
        bag<C> b;
        b.tag = 1;
        b.items.reserve(8);
        for (int32_t k = 0; k < 4; ++k) {
            b.items.push_back(el(k, k + 100));
        }
        st = state_t{&b, &erase_and_insert<C>, true, 1, 0};
        render_into(r, "{{ range items }}{{ id }}/{{ tail }},{{ end }}", b, bag_view<kind::vector, code::getter>());
    });
    EXPECT_EQ(o.fired, 1);
    EXPECT_EQ(o.seen_dead, 0);
    EXPECT_FALSE(o.threw) << o.text;
}

// A variant's alternative replaced by its own describe
TEST(StencilKeptPlaces, AVariantGivenAnotherAlternativeByItsDescribe) {
    const auto o = run([](outcome& r) {
        vbag b;
        b.tag = 1;
        b.v = vel(4);
        st = state_t{&b, &switch_alternative, true, 4, 2};
        const txt::stencil t(string("{{.}}"));
        try {
            r.text = std::string(t.render(b, mapper_view<vbag>()).as_string_view());
        } catch (const std::logic_error& e) {
            r.threw = true;
            r.text = e.what();
        }
        r.fired = st.fired;
        r.seen_dead = st.seen_dead;
        st.armed = false;
        st.parent = nullptr;
    });
    EXPECT_EQ(o.fired, 1);
    EXPECT_EQ(o.seen_dead, 0);
    EXPECT_TRUE(says_changed(o)) << o.text;
}

// A map's other entries erased by a value's getter: each entry's node held
// (package 1559), the entries erased passed over, a hashed map's and a
// sorted map's alike; only the entry being read is written (on the tip of
// package 1559 the hashed map's changed count stopped the walk)
TEST(StencilKeptPlaces, AMapsOtherEntriesErasedByAValuesGetter) {
    for (int field : {0, 1}) {
        const auto m = run([&](outcome& r) {
            using M = map<string, el>;
            bag<M> b;
            b.tag = 1;
            for (int32_t k = 0; k < 64; ++k) {
                b.items[string("k" + std::to_string(k))] = el(k, k + 100);
            }
            st = state_t{&b, &erase_others<M>, true, 5, field};
            render_into(r, "{{.}}", b, bag_view<kind::map, code::getter>());
        });
        EXPECT_EQ(m.fired, 1);
        EXPECT_EQ(m.seen_dead, 0);
        EXPECT_FALSE(m.threw) << m.text.substr(0, 200);
        EXPECT_NE(m.text.find("\"k5\""), std::string::npos) << m.text.substr(0, 200);
        const auto s = run([&](outcome& r) {
            using M = sorted_map<string, el>;
            bag<M> b;
            b.tag = 1;
            for (int32_t k = 0; k < 64; ++k) {
                b.items[string("k" + std::to_string(k))] = el(k, k + 100);
            }
            st = state_t{&b, &erase_others<M>, true, 5, field};
            render_into(r, "{{.}}", b, bag_view<kind::sorted_map, code::getter>());
        });
        EXPECT_EQ(s.fired, 1);
        EXPECT_EQ(s.seen_dead, 0);
        EXPECT_FALSE(s.threw) << s.text.substr(0, 200);
        // k0, k1, k10 .. k19, k2 .. k49 and k5 in the order of the keys; k50 on erased
        EXPECT_NE(s.text.find("\"k5\""), std::string::npos) << s.text.substr(0, 200);
        EXPECT_EQ(s.text.find("\"k50\""), std::string::npos) << s.text.substr(0, 200);
        EXPECT_EQ(s.text.find("\"k6\""), std::string::npos) << s.text.substr(0, 200);
    }
}

// An object behind a pointer whose getter lets go of the program's last
// pointer to it: the walk's frames keep it, its fields still owed are alive
TEST(StencilKeptPlaces, APointedObjectStaysWhileWalked) {
    auto nview = mapper_view<pnode>({
        {"id",
         [](const pnode& n) {
             const int32_t r = n.id;
             act_now(r, 0);
             return r;
         }},
        {"a", &pnode::a},
        {"tail", &pnode::tail},
    });
    auto view = mapper_view<pbag>({{"tag", &pbag::tag}, {"head", &pbag::head, nview}});
    const auto o = run([&](outcome& r) {
        pbag b;
        b.tag = 1;
        put_head(b);
        collector::clear_stack();
        st = state_t{&b, &drop_head, true, 5, 0};
        render_into(r, "{{.}}", b, view);
    });
    EXPECT_EQ(o.fired, 1);
    EXPECT_EQ(o.seen_dead, 0);
    EXPECT_FALSE(o.threw) << o.text;
    EXPECT_EQ(o.text, R"({"tag": 1, "head": {"id": 5, "a": "7", "tail": 105}})");
}

// A map's key whose type has to_text and to_json (core's kind custom_json,
// its text still made through to_text before the entry): the program's code,
// which here grows the outer vector holding the map
TEST(StencilKeptPlaces, AKeysTextOfATypeWithToJson) {
    const auto o = run([](outcome& r) {
        outer<keyed_map> v;
        fill_keyed(v);
        st = state_t{nullptr, &grow_rows<keyed_map>, true, 1, 0};
        render_into(r, "{{.}}", v, keyed_view());
    });
    EXPECT_EQ(o.fired, 1);
    EXPECT_EQ(o.seen_dead, 0);
    EXPECT_TRUE(says_changed(o)) << o.text;
}

// A getter's value whose destructor grows the vector holding the record:
// it runs after the entry's emission returns, before the record's next field
// is read by its place
TEST(StencilKeptPlaces, AGettersValueWhoseDestructorActs) {
    const auto o = run([](outcome& r) {
        bag<vector<drow>> b;
        fill_drows(b);
        st = state_t{&b, &grow_items<vector<drow>>, true, 2, 4};
        render_into(r, "{{.}}", b, drow_view());
    });
    EXPECT_EQ(o.fired, 1);
    EXPECT_EQ(o.seen_dead, 0);
    EXPECT_TRUE(says_changed(o)) << o.text;
}

// The text of values nothing changes, as the base wrote it: every cell of
// the product unarmed (a hashed map's order is its hash's, which differs
// between processes: its cells are left out) and records of plain members
// drawn from a fixed seed, through two templates
TEST(StencilKeptPlaces, UnchangedValuesWriteTheBasesText) {
    uint64_t h = 0xcbf29ce484222325ull;
    int cells = 0;
    digest_kinds<kind::vector, kind::deque, kind::array, kind::list, kind::sorted_map, kind::tuple, kind::optional>(h, cells);
    EXPECT_EQ(cells, 38);
    uint64_t seed = 0x9e3779b97f4a7c15ull;
    for (int i = 0; i < 200; ++i) {
        digest_add(h, render_plain(seed, "{{.}}"));
        digest_add(h, render_plain(seed, "{{ id }}:{{ range nums }}{{ . }};{{ end }}|{{ range counts }}{{ .key }}={{ .value }};{{ end }}|{{ trio }}"));
    }
    std::printf("digest %016llx\n", static_cast<unsigned long long>(h));
    // printed by this test over the base (105704005, the seat's old-code run)
    EXPECT_EQ(h, 0xd4a383bdb7fcdbc6ull);
}

// A place the program's code hands out (the review of package 1522, D1): a
// getter returning a reference into a vector of the same record, whose
// element's id getter grows the vector; the element read from the walk's copy
TEST(StencilKeptPlaces, AGettersReferenceIntoItsOwnVector) {
    const auto o = run([](outcome& r) {
        rbag b;
        fill_rbag(b);
        st = state_t{nullptr, &grow_rbag, true, 0, 0};
        render_into(r, "{{.}}", b, rbag_view());
    });
    EXPECT_EQ(o.fired, 1);
    EXPECT_EQ(o.seen_dead, 0);
    EXPECT_FALSE(o.threw) << o.text;
    EXPECT_EQ(o.text, R"({"tag": 1, "first": {"id": 0, "tail": 100}})");
}

// The same through an optional member, which the element's getter empties
TEST(StencilKeptPlaces, AGettersReferenceIntoItsOwnOptional) {
    const auto o = run([](outcome& r) {
        obag b;
        b.tag = 1;
        b.one = el(0, 100);
        st = state_t{nullptr, &reset_obag, true, 0, 0};
        render_into(r, "{{.}}", b, obag_view());
    });
    EXPECT_EQ(o.fired, 1);
    EXPECT_EQ(o.seen_dead, 0);
    EXPECT_FALSE(o.threw) << o.text;
    EXPECT_EQ(o.text, R"({"tag": 1, "one": {"id": 0, "tail": 100}})");
}

// A scalar's value form returning a reference into the record's vector,
// whose first field's text form grows it
TEST(StencilKeptPlaces, AValueFormsReferenceIntoTheRecordsVector) {
    const auto o = run([](outcome& r) {
        dhold h;
        fill_dhold(h);
        st = state_t{nullptr, &grow_dels, true, 7, 0};
        render_into(r, "{{.}}", h, dhold_form_view());
    });
    EXPECT_EQ(o.fired, 1);
    EXPECT_EQ(o.seen_dead, 0);
    EXPECT_FALSE(o.threw) << o.text;
    EXPECT_EQ(o.text, R"({"tag": 1, "s": {"a": "7", "b": "8"}})");
}

// The same through a representation
TEST(StencilKeptPlaces, ARepresentationsReferenceIntoTheRecordsVector) {
    const auto o = run([](outcome& r) {
        dhold h;
        fill_dhold(h);
        st = state_t{nullptr, &grow_dels, true, 7, 0};
        render_into(r, "{{.}}", h, dhold_rep_view());
    });
    EXPECT_EQ(o.fired, 1);
    EXPECT_EQ(o.seen_dead, 0);
    EXPECT_FALSE(o.threw) << o.text;
    EXPECT_EQ(o.text, R"({"tag": 1, "s": {"d": {"a": "7", "b": "8"}}})");
}

// R11 (the re-review of package 1522, round 1; on the base too): a ring of
// records whose links are getters returning references, or pointer members.
// A record on the way down is put in the value as the mapping being made for
// it, so the value is put inside itself and the page writes "..." where the
// ring closes: the page equals the render of the same value built by hand,
// and the getters are called a bounded number of times (the base: 65 calls
// and 64 levels with one link, past the budget with two)
namespace stencil_kept {
    // The value the walk makes of the ring from record 1, built by hand: with
    // one link 1 -> 2 -> 3 -> back to 1; with two, each record's previous
    // link after its next, a record reached again on the way down the mapping
    // made for it there
    // (texts: the ids of a pring, written by their to_text)
    txt::value ring_by_hand(int links, bool texts = false) {
        auto id = [&](int n) { return texts ? txt::value(string(std::to_string(n))) : txt::value(n); };
        txt::object a, b, c;
        a.set(string("id"), id(1));
        a.set(string("next"), b);
        b.set(string("id"), id(2));
        b.set(string("next"), c);
        c.set(string("id"), id(3));
        c.set(string("next"), a);
        if (links == 2) {
            c.set(string("prev"), b);
            b.set(string("prev"), a);
            txt::object c2, b2;
            a.set(string("prev"), c2);
            c2.set(string("id"), id(3));
            c2.set(string("next"), a);
            c2.set(string("prev"), b2);
            b2.set(string("id"), id(2));
            b2.set(string("next"), c2);
            b2.set(string("prev"), a);
        }
        return a;
    }

    // The page of the ring of getters from its first record, or "" past the
    // budget
    std::string ring_page(int links, const char* source, bool& threw) {
        std::string page;
        off_frame([&] {
            ring r[3];
            link_ring(r);
            const txt::stencil t(string{source});
            try {
                page = std::string(t.render(r[0], ring_view(links)).as_string_view());
            } catch (const ring_budget&) {
                threw = true;
            }
        });
        return page;
    }

    // The page of the pring ring from its first record, or "" past the budget
    template<int Links>
    std::string pring_page(const char* source, bool& threw) {
        std::string page;
        off_frame([&] {
            const tracked_ptr<pring<Links>> r = make_pring<Links>();
            const txt::stencil t(string{source});
            try {
                page = std::string(t.render(*r, mapper_view<pring<Links>>()).as_string_view());
            } catch (const ring_budget&) {
                threw = true;
            }
        });
        return page;
    }
}

TEST(StencilKeptPlaces, ARingOfRecordsIsPutInsideItself) {
    for (bool by_pointer : {false, true}) {
        for (int links : {1, 2}) {
            for (const char* source : {"{{.}}", "{{.next.next.id}} {{.next.next.next.id}} {{with .next.next.next}}{{.next.id}}{{end}}"}) {
                ring_calls = 0;
                bool threw = false;
                std::string page;
                if (!by_pointer) {
                    page = ring_page(links, source, threw);
                } else if (links == 1) {
                    page = pring_page<1>(source, threw);
                } else {
                    page = pring_page<2>(source, threw);
                }
                const txt::stencil t(string{source});
                const std::string expected(t.render(ring_by_hand(links, by_pointer)).as_string_view());
                EXPECT_FALSE(threw) << links << " " << by_pointer;
                EXPECT_LT(ring_calls, 100) << links << " " << by_pointer;
                EXPECT_EQ(page, expected) << links << " " << by_pointer << " " << source;
            }
        }
    }
}

#if defined(NDEBUG)
constexpr size_t DeepStack = 128 * 1024;
#else
constexpr size_t DeepStack = 4 * 128 * 1024;   // a build with assertions keeps every local in a slot of its own
#endif

// R11 at depth: a chain of a hundred records linked by getters returning
// references (the last one's link itself), made on a thread of 128 KB (a
// build with assertions 512 KB, as tests/encoding/kept_places.cpp gives it)
// as on the main thread: the walk keeps the getter's call on its stack while
// it walks the value, and is cut at 64 levels
TEST(StencilKeptPlaces, DeepReferenceGettersOnASmallStack) {
    std::vector<ring> chain(100);   // plain data of the test: records of numbers and raw pointers
    for (size_t i = 0; i < chain.size(); ++i) {
        chain[i].id = int32_t(i + 1);
        chain[i].next_p = &chain[i + 1 < chain.size() ? i + 1 : i];
        chain[i].prev_p = &chain[i ? i - 1 : 0];
    }
    auto page = [&] {
        const txt::stencil t(string{"{{.}}"});
        return std::string(t.render(chain[0], ring_view(1)).as_string_view());
    };
    ring_calls = 0;
    const std::string main_thread = page();
    EXPECT_LT(ring_calls, 1000);
    std::string small;
    small_stack::on_stack([&] { small = page(); }, DeepStack);
    EXPECT_EQ(small, main_thread);
    EXPECT_NE(main_thread.find("\"id\": 64"), std::string::npos) << main_thread.substr(0, 200);
}
