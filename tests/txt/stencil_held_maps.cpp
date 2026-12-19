//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The stencil's walk of a map of the program's value whose values run the
// program's code (package 1559, DESIGN 1511, 1514): a value's getter erases
// the entry being read, erases an entry ahead of the walk and one behind it,
// or grows the map, then collects twice; the value's next getter is given
// the value after it (a destroyed one counted, seen_dead). A map of the
// library's is walked in its own order with each entry's node held: an entry
// erased ahead is passed over, none added is written, and the entry being
// read erased by its own code throws logic_error before it is read again. A
// map of the program's own type is walked inside its own iteration, which is
// its code: what that iteration does is the type's. Each case is a test of
// its own, so that one that crashes on the old code is a result of its own.
#include <tests/types.h>
#include <tests/txt/kept_places.h>
#include <sgcl/txt/stencil.h>

#include <cstdio>
#include <stdexcept>
#include <string>
#include <vector>

namespace stencil_held {
    using namespace kept_places;

    // A map of the program's own type (its iteration its code)
    struct own_map {
        using key_type = string;
        using mapped_type = el;
        sorted_map<string, el> m;

        auto begin() const {
            return m.begin();
        }
        auto end() const {
            return m.end();
        }
        size_t size() const {
            return m.size();
        }
        auto find(const string& k) const {
            return m.find(k);
        }
        void insert_or_assign(string&& k, el&& v) {
            m.insert_or_assign(std::move(k), std::move(v));
        }
        el& operator[](const string& k) {
            return m[k];
        }
        void erase(const string& k) {
            m.erase(k);
        }
    };

    template<class M>
    mapper_view<bag<M>> view_of_bag() {
        return mapper_view<bag<M>>({
            {"tag",
             [](const bag<M>& b) {
                 st.parent = const_cast<bag<M>*>(&b);
                 return b.tag;
             }},
            {"items", &bag<M>::items, el_view()},
        });
    }

    struct outcome {
        int fired = 0;
        int seen_dead = 0;
        bool threw = false;
        std::string text;
        std::vector<std::string> keys;
    };

    std::string text_of(const outcome& o) {
        std::string keys;
        for (const auto& k : o.keys) {
            keys += (keys.empty() ? "" : " ") + k;
        }
        return "fired " + std::to_string(o.fired) + " seen_dead " + std::to_string(o.seen_dead) + " threw " + (o.threw ? "1" : "0") + " [" + keys +
               "]" + (o.threw ? " (" + o.text.substr(0, 160) + ")" : "");
    }

    // The map's keys (k.., z..) in the order written
    std::vector<std::string> keys_in(const std::string& text) {
        std::vector<std::string> keys;
        for (size_t at = text.find('"'); at != std::string::npos; at = text.find('"', at + 1)) {
            const size_t end = text.find('"', at + 1);
            if (end == std::string::npos) {
                break;
            }
            const std::string word = text.substr(at + 1, end - at - 1);
            if (word.size() >= 2 && (word[0] == 'k' || word[0] == 'z') && word[1] >= '0' && word[1] <= '9') {
                keys.push_back(word);
            }
            at = end;
        }
        return keys;
    }

    // The keys the act names, by the base's order (plain data of the test)
    std::string open_key, ahead_key, behind_key;

    template<class M>
    M& items() {
        return static_cast<bag<M>*>(st.parent)->items;
    }

    template<class M>
    void erase_open() {
        items<M>().erase(string(open_key));
    }

    template<class M>
    void erase_around() {
        items<M>().erase(string(ahead_key));
        items<M>().erase(string(behind_key));
    }

    template<class M>
    void grow_map() {
        auto& m = items<M>();
        for (int i = 0; i < 4096; ++i) {
            char key[8];
            std::snprintf(key, sizeof(key), "z%04d", i);
            m.insert_or_assign(string(std::string(key)), el(100000 + i, 0));
        }
    }

    // One render of a bag of 8 entries k0 .. k7 (el k, tail k + 100); the
    // act fires at the id getter of the value of id fire_id
    template<class M>
    SGCL_NOINLINE outcome render(void (*act)(), int32_t fire_id) {
        outcome o;
        off_frame([&] {
            bag<M> b;
            b.tag = 1;
            for (int32_t k = 0; k < 8; ++k) {
                b.items.insert_or_assign(string("k" + std::to_string(k)), el(k, k + 100));
            }
            st = state_t{&b, act, act != nullptr, fire_id, 0};
            const txt::stencil t(string("{{.}}"));
            try {
                o.text = std::string(t.render(b, view_of_bag<M>()).as_string_view());
            } catch (const std::logic_error& e) {
                o.threw = true;
                o.text = e.what();
            }
            o.fired = st.fired;
            o.seen_dead = st.seen_dead;
            st.armed = false;
            st.parent = nullptr;
        });
        if (!o.threw) {
            o.keys = keys_in(o.text);
        }
        return o;
    }

    // The base's order: the target its fourth key, ahead its sixth, behind
    // its second
    template<class M>
    std::vector<std::string> base_order() {
        const outcome base = render<M>(nullptr, -1);
        EXPECT_FALSE(base.threw);
        EXPECT_EQ(base.keys.size(), 8u) << base.text;
        if (base.keys.size() == 8) {
            open_key = base.keys[3];
            ahead_key = base.keys[5];
            behind_key = base.keys[1];
        }
        return base.keys;
    }

    int32_t id_of(const std::string& key) {
        return int32_t(std::stoi(key.substr(1)));
    }

    template<class M>
    void expect_open_erased_throws(const char* name) {
        const auto order = base_order<M>();
        ASSERT_EQ(order.size(), 8u);
        const outcome o = render<M>(&erase_open<M>, id_of(open_key));
        std::printf("%s, the entry being read erased by its getter: %s\n", name, text_of(o).c_str());
        EXPECT_EQ(o.fired, 1);
        EXPECT_EQ(o.seen_dead, 0) << text_of(o);
        EXPECT_TRUE(o.threw) << text_of(o);
        EXPECT_NE(o.text.find("the program's code changed the value while it was walked"), std::string::npos) << o.text;
    }

    template<class M>
    void expect_around_passed_over(const char* name) {
        auto order = base_order<M>();
        ASSERT_EQ(order.size(), 8u);
        const outcome o = render<M>(&erase_around<M>, id_of(open_key));
        std::printf("%s, an entry ahead and one behind erased: %s\n", name, text_of(o).c_str());
        order.erase(order.begin() + 5);   // the one ahead; the one behind was written before
        EXPECT_EQ(o.fired, 1);
        EXPECT_EQ(o.seen_dead, 0) << text_of(o);
        EXPECT_FALSE(o.threw) << text_of(o);
        EXPECT_EQ(o.keys, order) << text_of(o);
    }

    template<class M>
    void expect_growth_not_given(const char* name) {
        const auto order = base_order<M>();
        ASSERT_EQ(order.size(), 8u);
        const outcome o = render<M>(&grow_map<M>, id_of(open_key));
        std::printf("%s, grown by 4096 entries: %s\n", name, text_of(o).substr(0, 300).c_str());
        EXPECT_EQ(o.fired, 1);
        EXPECT_EQ(o.seen_dead, 0) << text_of(o).substr(0, 300);
        EXPECT_FALSE(o.threw) << text_of(o).substr(0, 300);
        EXPECT_EQ(o.keys, order) << text_of(o).substr(0, 300);
    }

    using lib_map = map<string, el>;
    using lib_sorted = sorted_map<string, el>;
}

using namespace stencil_held;

TEST(StencilHeldMaps, AHashedMapsEntryBeingReadErased) {
    expect_open_erased_throws<lib_map>("map");
}

TEST(StencilHeldMaps, AHashedMapsEntriesAroundErased) {
    expect_around_passed_over<lib_map>("map");
}

TEST(StencilHeldMaps, AHashedMapGrown) {
    expect_growth_not_given<lib_map>("map");
}

TEST(StencilHeldMaps, ASortedMapsEntryBeingReadErased) {
    expect_open_erased_throws<lib_sorted>("sorted_map");
}

TEST(StencilHeldMaps, ASortedMapsEntriesAroundErased) {
    expect_around_passed_over<lib_sorted>("sorted_map");
}

TEST(StencilHeldMaps, ASortedMapGrown) {
    expect_growth_not_given<lib_sorted>("sorted_map");
}

// A map of the program's own type: its own iteration (a sorted map inside),
// which steps on from the entry it stands in: an entry erased ahead is passed
// over, and the entries added after the open one (z0000 .. z4095, after k7 in
// the order of its keys) are walked as the iteration reaches them
TEST(StencilHeldMaps, AProgramsOwnMapsEntriesAroundErased) {
    expect_around_passed_over<own_map>("the program's own map");
}

TEST(StencilHeldMaps, AProgramsOwnMapGrown) {
    const auto order = base_order<own_map>();
    ASSERT_EQ(order.size(), 8u);
    const outcome o = render<own_map>(&grow_map<own_map>, id_of(open_key));
    std::printf("the program's own map, grown by 4096 entries: %s\n", text_of(o).substr(0, 300).c_str());
    EXPECT_EQ(o.fired, 1);
    EXPECT_EQ(o.seen_dead, 0) << text_of(o).substr(0, 300);
    EXPECT_FALSE(o.threw) << text_of(o).substr(0, 300);
    ASSERT_EQ(o.keys.size(), 8u + 4096u);
    EXPECT_EQ(std::vector<std::string>(o.keys.begin(), o.keys.begin() + 8), order);
    EXPECT_EQ(o.keys[8], "z0000");
    EXPECT_EQ(o.keys.back(), "z4095");
}

// A hashed map of integer keys, their texts made by the walk: its entries in
// the map's own order, each written once; the value of the key 3 erasing its
// own entry by its getter ends the walk, nothing destroyed read
TEST(StencilHeldMaps, AnIntegerKeyedMapsEntryBeingReadErased) {
    using M = map<int64_t, el>;
    auto render_ints = [](void (*act)()) {
        outcome o;
        off_frame([&] {
            bag<M> b;
            b.tag = 1;
            for (int32_t k = 0; k < 8; ++k) {
                b.items.insert_or_assign(int64_t(k), el(k, k + 100));
            }
            st = state_t{&b, act, act != nullptr, 3, 0};
            const txt::stencil t(string("{{.}}"));
            try {
                o.text = std::string(t.render(b, view_of_bag<M>()).as_string_view());
            } catch (const std::logic_error& e) {
                o.threw = true;
                o.text = e.what();
            }
            o.fired = st.fired;
            o.seen_dead = st.seen_dead;
            st.armed = false;
            st.parent = nullptr;
        });
        return o;
    };
    const outcome base = render_ints(nullptr);
    EXPECT_FALSE(base.threw) << base.text;
    for (int k = 0; k < 8; ++k) {
        const std::string key = "\"" + std::to_string(k) + "\":";
        const size_t at = base.text.find(key);
        EXPECT_NE(at, std::string::npos) << k << ": " << base.text;
        EXPECT_EQ(base.text.find(key, at + 1), std::string::npos) << k << ": " << base.text;
    }
    const outcome o = render_ints(+[] { items<M>().erase(int64_t(3)); });
    std::printf("a map of integer keys, the entry being read erased by its getter: %s\n", text_of(o).c_str());
    EXPECT_EQ(o.fired, 1);
    EXPECT_EQ(o.seen_dead, 0) << text_of(o);
    EXPECT_TRUE(o.threw) << text_of(o);
}

// ---- a node given another key: the review of round 0 (D1) ----
//
// The entry k3's getter takes the other entries' nodes out of the map
// (extract), gives each a new key through the node handle and puts it back:
// the same node, linked again, while its old key's characters have no holder
// left; two collections free them and 100 000 new keys of the same length
// take their slots. An entry whose key is no longer the one the walk gathered
// is passed over, as one erased and added again is, and none of the added is
// written: no freed key's characters, no key the map no longer holds. The
// walk goes in the map's own order: in a sorted map k0 .. k2 were written
// before the act and stand beside k3; in a hashed map the ones before k3 in
// its order stand. A map of integer keys is read again likewise (its text is
// a copy, which would be written stale).
namespace stencil_rekey {
    using namespace kept_places;
    using stencil_held::view_of_bag;

    // 48 characters: k3 then 46 times fill
    std::string long_key(int k, char fill) {
        return "k" + std::to_string(k) + std::string(46, fill);
    }

    template<class M>
    M& items() {
        return static_cast<bag<M>*>(st.parent)->items;
    }

    template<class M>
    void rekey_strings() {
        auto& m = items<M>();
        for (int k = 0; k < 8; ++k) {
            if (k == 3) {
                continue;
            }
            auto nh = m.extract(string(long_key(k, 'q')));
            if (nh.empty()) {
                continue;
            }
            nh.key() = string(long_key(k, 'r'));
            m.insert(std::move(nh));
        }
        collector::force_collect(true);
        collector::force_collect(true);
        for (int i = 0; i < 100000; ++i) {
            char b[8];
            std::snprintf(b, sizeof(b), "z%05d", i);
            m.insert_or_assign(string(std::string(b) + std::string(42, 'X')), el(100000 + i, 0));
        }
    }

    template<class M>
    void rekey_integers() {
        auto& m = items<M>();
        for (int64_t k = 0; k < 8; ++k) {
            if (k == 3) {
                continue;
            }
            auto nh = m.extract(k);
            if (nh.empty()) {
                continue;
            }
            nh.key() = k + 1000;
            m.insert(std::move(nh));
        }
        for (int64_t i = 0; i < 1000; ++i) {
            m.insert_or_assign(5000 + i, el(int32_t(5000 + i), 0));
        }
    }

    // What the walk wrote, or what it threw, of a bag of eight entries filled
    // by fill and acted on by act at k3's read
    template<class M, class Fill>
    SGCL_NOINLINE std::string render(Fill fill, void (*act)()) {
        std::string text;
        off_frame([&] {
            bag<M> b;
            b.tag = 1;
            fill(b);
            collector::clear_stack();   // fill's dead frame: no word of the old keys left there
            st = state_t{&b, act, true, 3, 0};
            const txt::stencil t(string("{{.}}"));
            try {
                text = std::string(t.render(b, view_of_bag<M>()).as_string_view());
            } catch (const std::logic_error& e) {
                text = std::string("threw: ") + e.what();
            }
            if (st.fired != 1 || st.seen_dead != 0) {
                text += " (fired " + std::to_string(st.fired) + ", seen_dead " + std::to_string(st.seen_dead) + ")";
            }
            st.armed = false;
            st.parent = nullptr;
        });
        return text;
    }

    std::vector<std::string> order;   // the map's own order of its keys when the walk began, plain text

    template<class M>
    std::string render_strings() {
        return render<M>(
            [](bag<M>& b) {
                for (int32_t k = 0; k < 8; ++k) {
                    b.items.insert_or_assign(string(long_key(k, 'q')), el(k, k + 100));
                }
                order.clear();
                for (const auto& kv : b.items) {
                    order.emplace_back(kv.first.as_string_view());
                }
            },
            &rekey_strings<M>);
    }

    // Whether the text holds key as a key written ("key":)
    bool holds_key(const std::string& text, const std::string& key) {
        return text.find("\"" + key + "\":") != std::string::npos;
    }
}

TEST(StencilHeldMaps, AHashedMapsNodeGivenAnotherKey) {
    using namespace stencil_rekey;
    const std::string out = render_strings<map<string, el>>();
    EXPECT_EQ(out.find("(fired"), std::string::npos) << out.substr(0, 1500);
    EXPECT_EQ(out.find("XXXX"), std::string::npos) << "a freed key's characters read: " << out.substr(0, 1500);
    EXPECT_EQ(out.find("rrrr"), std::string::npos) << "an entry given another key written: " << out.substr(0, 1500);
    // the entries before k3 in the map's own order were written before the
    // act; those after it were given another key: passed over
    bool before = true;
    for (const std::string& key : order) {
        EXPECT_EQ(holds_key(out, key), before) << key.substr(0, 3) << ": " << out.substr(0, 1500);
        if (key == long_key(3, 'q')) {
            before = false;
        }
    }
    EXPECT_EQ(order.size(), 8u);
}

TEST(StencilHeldMaps, ASortedMapsNodeGivenAnotherKey) {
    using namespace stencil_rekey;
    const std::string out = render_strings<sorted_map<string, el>>();
    EXPECT_EQ(out.find("(fired"), std::string::npos) << out.substr(0, 1500);
    EXPECT_EQ(out.find("XXXX"), std::string::npos) << "a freed key's characters read: " << out.substr(0, 1500);
    EXPECT_EQ(out.find("rrrr"), std::string::npos) << "an entry given another key written: " << out.substr(0, 1500);
    for (int k = 0; k < 8; ++k) {
        EXPECT_EQ(holds_key(out, long_key(k, 'q')), k <= 3) << k << ": " << out.substr(0, 1500);
    }
}

TEST(StencilHeldMaps, AnIntegerKeyedMapsNodeGivenAnotherKey) {
    using namespace stencil_rekey;
    using M = sorted_map<int64_t, el>;
    const std::string out = render<M>(
        [](bag<M>& b) {
            for (int32_t k = 0; k < 8; ++k) {
                b.items.insert_or_assign(int64_t(k), el(k, k + 100));
            }
        },
        &rekey_integers<M>);
    EXPECT_EQ(out.find("(fired"), std::string::npos) << out;
    for (int k = 0; k < 8; ++k) {
        EXPECT_EQ(holds_key(out, std::to_string(k)), k <= 3) << k << ": " << out;
        EXPECT_FALSE(holds_key(out, std::to_string(k + 1000))) << k << ": " << out;
    }
    EXPECT_FALSE(holds_key(out, "5000")) << out;
}
