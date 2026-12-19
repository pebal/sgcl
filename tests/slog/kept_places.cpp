//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// slog's writing of a value of the program (DESIGN 1514, 1522): the text
// form (Go's %+v), the JSON form (json.Marshal's) and the walk of a
// described type's fields as a group. The program's own code run inside
// them changes the container, the optional or the variant holding the place
// the walk stands in. Nothing destroyed is read; the line is written whole,
// nothing thrown, the changed value's whole text the error's (the owner's
// choice, DESIGN 1529), the attributes before and after it as they are;
// with()'s copy, a clone and a handler's reads carry the same text. Values
// nothing changes are written as the base wrote them (the digest taken on
// the base).
#include <tests/slog/common.h>
#include <tests/txt/kept_places.h>
#include <tests/common/small_stack.h>
#include <tests/common/stack_left.h>
#include <sgcl/core/thread.h>
#include <sgcl/encoding/json.h>

#include <cstdio>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace slog_kept {
    using namespace kept_places;

    struct outcome {
        int fired = 0;
        int seen_dead = 0;
        bool threw = false;
        std::string out;    // what the logger wrote
        std::string what;   // the logic_error's message
    };

    const char* form(bool json) {
        return json ? "JSON" : "text";
    }

    // One record of a value through the text logger or the JSON logger,
    // inside a frame that never touched the value
    template<class F>
    SGCL_NOINLINE outcome run(bool json, F&& make) {
        outcome o;
        off_frame([&] {
            io::buffer out;
            slog::logger lg(slog::options{.out = out, .level = slog::level(-100), .json = json, .utc = true});
            try {
                make(lg);
            } catch (const std::logic_error& e) {
                o.threw = true;
                o.what = e.what();
            }
            o.out = slog_test::text_of(out);
            o.fired = st.fired;
            o.seen_dead = st.seen_dead;
            st.armed = false;
            st.parent = nullptr;
        });
        return o;
    }

    constexpr const char* Changed = "the program's code changed the value while it was written";
    constexpr const char* ErrorText = "!ERROR:slog: the program's code changed the value while it was written";

    // A whole line: one, ended by its newline; a JSON one a document
    bool whole_line(const std::string& s, bool json) {
        if (s.empty() || s.back() != '\n' || s.find('\n') != s.size() - 1) {
            return false;
        }
        return !json || encoding::json::parse(string(s.substr(0, s.size() - 1))).has_value();
    }

    // The text where a value stands: a text line's quoted value, a JSON
    // line's string
    std::string as_value(bool json) {
        return std::string(json ? ":\"" : "=\"") + ErrorText + "\"";
    }

    // One whole line, nothing thrown; the error's text stands as a value
    // (the whole of it, from its key's = or : to the next attribute or the
    // group's end), once; the attributes logged before it (pre=11) and after
    // it (post=22) written as they are, before and after it
    bool says_changed(const outcome& o, bool json) {
        if (o.threw || !whole_line(o.out, json)) {
            return false;
        }
        const std::string v = as_value(json);
        const size_t at = o.out.find(v);
        if (at == std::string::npos || o.out.find(v, at + 1) != std::string::npos) {
            return false;
        }
        const char next = o.out[at + v.size()];
        if (json ? (next != ',' && next != '}') : (next != ' ' && next != '\n')) {
            return false;
        }
        const size_t pre = o.out.find(json ? "\"pre\":11," : " pre=11 ");
        const size_t post = o.out.find(json ? ",\"post\":22}\n" : " post=22\n");
        return pre != std::string::npos && pre < at && post != std::string::npos && post > at;
    }

    // The line without its time
    std::string without_time(const std::string& s, bool json) {
        if (json) {
            const size_t at = s.find("\"time\":\"");
            const size_t end = at == std::string::npos ? at : s.find("\",", at + 8);
            return at == std::string::npos || end == std::string::npos ? s : s.substr(0, at) + s.substr(end + 2);
        }
        const size_t at = s.find("time=");
        const size_t end = at == std::string::npos ? at : s.find(' ', at);
        return at == std::string::npos || end == std::string::npos ? s : s.substr(0, at) + s.substr(end + 1);
    }

    // The line of a record whose attribute b's member `field` the program's
    // code changed, the time left out: the member's whole value the error's
    // text, b's tag before it, pre and post around b
    std::string changed_line(bool json, const char* field) {
        if (json) {
            return std::string("{\"level\":\"INFO\",\"msg\":\"m\",\"pre\":11,\"b\":{\"tag\":1,\"") + field + "\":\"" + ErrorText
                 + "\"},\"post\":22}\n";
        }
        return std::string("level=INFO msg=m pre=11 b.tag=1 b.") + field + "=\"" + ErrorText + "\" post=22\n";
    }

    // What the writers read again after the code fires: a getter's next
    // field or result, a described object's fields, a representation's
    // result; a text form's, a value form's text is made and written whole
    constexpr bool read_after_slog(code k) {
        return k == code::getter || k == code::describe || k == code::representation;
    }

    // Whether the open container's change stops slog's walk: a vector's, a
    // deque's or an optional's where the element is read again after the
    // code; a list's and a map's, hashed or sorted, never: their elements
    // are held by their nodes (DESIGN 1544), an added one not given
    constexpr bool stops_slog(kind c, bool read_after) {
        return !node_based(c) && c != kind::map && read_after;   // node_based (tests/txt/kept_places.h) names no hashed map: txt walks it by its own iteration
    }

    template<kind C, code K>
    std::string what(bool json, const char* change) {
        return std::string(form(json)) + ": a " + name_of(C) + " of elements with a " + name_of(K) + ", " + change;
    }

    // The value between two attributes of the call (the armed runs), or
    // alone (the base's lines, the digest)
    template<class V>
    void log_value(slog::logger& lg, bool around, const V& v) {
        if (around) {
            lg.info("m", "pre", 11, "b", v, "post", 22);
        } else {
            lg.info("m", "b", v);
        }
    }

    template<kind C, code K>
    outcome log_holder(bool json, bool armed, bool around = true) {
        using E = element_t<K>;
        using Cn = container_t<C, E>;
        return run(json, [&](slog::logger& lg) {
            outer<Cn> v;
            v.tag = 1;
            v.rows.push_back(holder<Cn>{1, filled<C, E>(), 7});
            v.rows.push_back(holder<Cn>{2, filled<C, E>(), 8});
            st = state_t{nullptr, &grow_rows<Cn>, armed, 1, fire_field_of(K)};
            log_value(lg, around, slog::value(v, outer_view<C, K>()));
        });
    }

    template<kind C, code K>
    void holder_cell(int& cells) {
        if constexpr (supported(C, K)) {
            ++cells;
            for (bool json : {false, true}) {
                const auto o = log_holder<C, K>(json, true);
                const std::string w = what<C, K>(json, "the holder's vector grown");
                EXPECT_EQ(o.fired, 1) << w;
                EXPECT_EQ(o.seen_dead, 0) << w;
                EXPECT_TRUE(says_changed(o, json)) << w << ": " << o.what << o.out.substr(0, 300);
            }
        }
    }

    template<kind C, code K>
    outcome log_open(bool json, bool armed, bool grown_first, bool around = true) {
        using E = element_t<K>;
        using Cn = container_t<C, E>;
        return run(json, [&](slog::logger& lg) {
            bag<Cn> b;
            b.tag = 1;
            b.items = filled<C, E>();
            st = state_t{&b, open_act<C, Cn>(), armed, 1, fire_field_of(K)};
            if constexpr (C != kind::optional) {
                if (grown_first) {
                    grow_items<Cn>();
                }
            }
            log_value(lg, around, slog::value(b, bag_view<C, K>()));
        });
    }

    template<kind C, code K>
    void open_cell(int& cells) {
        if constexpr (changes(C)) {
            ++cells;
            for (bool json : {false, true}) {
                const auto o = log_open<C, K>(json, true, false);
                const std::string w = what<C, K>(json, C == kind::optional ? "the optional emptied" : "the container grown");
                EXPECT_EQ(o.fired, 1) << w;
                EXPECT_EQ(o.seen_dead, 0) << w;
                if (stops_slog(C, read_after_slog(K))) {
                    EXPECT_TRUE(says_changed(o, json)) << w << ": " << o.what << o.out.substr(0, 300);
                } else {
                    EXPECT_FALSE(o.threw) << w << ": " << o.what;
                    EXPECT_TRUE(whole_line(o.out, json)) << w << ": " << o.out.substr(0, 300);
                    EXPECT_EQ(o.out.find(Changed), std::string::npos) << w << ": " << o.out.substr(0, 300);
                    EXPECT_NE(o.out.find(json ? "\"pre\":11," : " pre=11 "), std::string::npos) << w;
                    EXPECT_NE(o.out.find(json ? ",\"post\":22}\n" : " post=22\n"), std::string::npos) << w;
                    if constexpr (C == kind::vector || C == kind::deque) {
                        // by index, the count read again: the grown container
                        EXPECT_EQ(without_time(o.out, json), without_time(log_open<C, K>(json, false, true).out, json)) << w;
                    }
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

    // FNV-1a over the lines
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
            for (bool json : {false, true}) {
                digest_add(h, without_time(log_holder<C, K>(json, false, false).out, json));
                if constexpr (changes(C)) {
                    digest_add(h, without_time(log_open<C, K>(json, false, false, false).out, json));
                    if constexpr (C != kind::optional) {
                        digest_add(h, without_time(log_open<C, K>(json, false, true, false).out, json));
                    }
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

    // A member whose emptiness test is its own empty(), which acts
    struct ebox {
        int32_t v = 0;
        bool empty() const {
            act_now(v, 3);
            return false;
        }
        void describe(field_list& f) {
            f.add("v", v);
        }
    };
    struct erec {
        int32_t id = 0;
        ebox m;
        ptext t;
        erec() = default;
        erec(int32_t i, int32_t) : id(i), m{i}, t(i + 1000) {}
        void describe(field_list& f) {
            f.add("id", id);
            f.add("m", m).omit_empty();
            f.add("t", t);
        }
    };

    // A described type through an optional, emptied by its member's own
    // empty()
    struct ebag {
        int32_t tag = 0;
        optional<erec> one;
    };
    mapper_view<ebag> ebag_view() {
        return mapper_view<ebag>({
            {"tag",
             [](const ebag& b) {
                 st.parent = const_cast<ebag*>(&b);
                 return b.tag;
             }},
            {"one", &ebag::one},
        });
    }
    void ebag_fill(ebag& b) {
        b.tag = 1;
        b.one = erec(5, 0);
        st = state_t{&b, [] { static_cast<ebag*>(st.parent)->one.reset(); }, false, 5, 3};
    }

    // The changed container two levels down: a vector of vectors whose
    // inner vector an element's getter grows
    struct nbag {
        int32_t tag = 0;
        vector<vector<el>> rows;
    };
    mapper_view<nbag> nbag_view() {
        return mapper_view<nbag>({
            {"tag",
             [](const nbag& b) {
                 st.parent = const_cast<nbag*>(&b);
                 return b.tag;
             }},
            {"rows", &nbag::rows, el_view()},
        });
    }
    void nbag_fill(nbag& b) {
        b.tag = 1;
        b.rows.clear();
        for (int32_t r = 0; r < 2; ++r) {
            vector<el> row;
            for (int32_t k = 0; k < 8; ++k) {
                row.push_back(el(r * 8 + k, r * 8 + k + 100));
            }
            b.rows.push_back(row);
        }
        st = state_t{&b,
                     [] {
                         auto& row = static_cast<nbag*>(st.parent)->rows[0];
                         for (int32_t k = 0; k < 64; ++k) {
                             row.push_back(el(1000 + k, 0));
                         }
                     },
                     false, 5, 0};
    }

    // What a handler of the program read of attribute b, each read with
    // the code armed again over a value filled again: text(), json(), the
    // member's text through as_group(), and the text of a clone's b
    struct reads_t {
        std::string text;
        std::string json;
        std::string member;
        std::string clone;
        int records = 0;
    };
    inline reads_t reads;            // plain data of the test
    inline void (*rearm)() = nullptr;
    inline const char* member_key = "";

    std::string std_of(const string& s) {
        return std::string(s.data(), s.size());
    }

    struct reader {
        using families = sgcl::families<slog::family::handler>;
        void handle(const slog::record& r) const {
            ++reads.records;
            for (slog::attr a : r) {
                if (a.key() != "b") {
                    continue;
                }
                rearm();
                reads.text = std_of(a.value().text());
                rearm();
                reads.json = std_of(a.value().json());
                rearm();
                for (slog::attr c : a.value().as_group()) {
                    if (c.key() == member_key) {
                        reads.member = std_of(c.value().text());
                    }
                }
            }
            rearm();
            const slog::record c = r.clone();
            for (slog::attr a : c) {
                if (a.key() == "b") {
                    reads.clone = std_of(a.value().text());
                }
            }
        }
    };

    // Optionals in optionals' records: the outer one emptied by a getter
    // under the inner one
    struct irec {
        int32_t n = 0;
        optional<el> inner;
    };
    struct orec {
        int32_t tag = 0;
        optional<irec> outer;
    };
    void reset_outer() {
        static_cast<orec*>(st.parent)->outer.reset();
    }

    // A container under an optional's record
    struct lrec {
        int32_t n = 0;
        vector<el> list;
    };
    struct lbag {
        int32_t tag = 0;
        optional<lrec> one;
    };
    void reset_one() {
        static_cast<lbag*>(st.parent)->one.reset();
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

    // An object behind a pointer: its getter lets go of the program's last
    // pointer to it and collects
    struct pnode {
        int32_t id = 0;
        ptext a;
        int32_t tail = 0;
    };
    struct pbag {
        int32_t tag = 0;
        tracked_ptr<pnode> head;
        vector<tracked_ptr<pnode>> list;
    };
    void drop_head() {
        auto* b = static_cast<pbag*>(st.parent);
        b->head.reset();
        b->list.clear();
    }
    SGCL_NOINLINE void put_head(pbag& b, bool in_list) {
        tracked_ptr<pnode> n = make_tracked<pnode>();
        n->id = 5;
        n->a = ptext(7);
        n->tail = 105;
        if (in_list) {
            b.list.push_back(n);
        } else {
            b.head = n;
        }
    }
}

using namespace slog_kept;

// The product: every container kind with every kind of the program's code,
// both writers; the leaf's holder changed (the record says so, or is not
// written) and the open container changed (said where the element is read
// again, or at a hashed map's growth; by index the grown container
// otherwise; a list's or a sorted map's iteration goes on)
TEST(SlogKeptPlaces, EveryContainerWithEveryKindOfCode) {
    int holder_cells = 0;
    int open_cells = 0;
    every_kind<kind::vector, kind::deque, kind::array, kind::list, kind::map, kind::sorted_map, kind::tuple, kind::optional>(holder_cells, open_cells);
    // 8 kinds by 6 codes, a tuple's 4 viewed codes left out; 6 kinds that
    // change in place by 6 codes; each in both writers
    EXPECT_EQ(holder_cells, 44);
    EXPECT_EQ(open_cells, 36);
}

// An omit_empty member whose own empty() grows the vector holding its
// record: JSON consults it (text writes no omit_empty in %+v)
TEST(SlogKeptPlaces, AnOwnEmptyGrowsTheVectorHoldingIt) {
    using C = vector<erec>;
    for (bool json : {false, true}) {
        const auto o = run(json, [](slog::logger& lg) {
            bag<C> b;
            b.tag = 1;
            for (int32_t k = 0; k < 8; ++k) {
                b.items.push_back(erec(k, 0));
            }
            st = state_t{&b, &grow_items<C>, true, 5, 3};
            auto view = mapper_view<bag<C>>({
                {"tag",
                 [](const bag<C>& x) {
                     st.parent = const_cast<bag<C>*>(&x);
                     return x.tag;
                 }},
                {"items", &bag<C>::items},
            });
            lg.info("m", "pre", 11, "b", slog::value(b, view), "post", 22);
        });
        EXPECT_EQ(o.seen_dead, 0) << form(json);
        if (json) {
            EXPECT_EQ(o.fired, 1);
            EXPECT_TRUE(says_changed(o, json)) << o.what << o.out.substr(0, 300);
        } else {
            EXPECT_EQ(o.fired, 0);
            EXPECT_TRUE(whole_line(o.out, json)) << o.out.substr(0, 300);
        }
    }
}

// The walk of a described type's fields through an optional: a member's own
// empty() empties the optional
TEST(SlogKeptPlaces, AnOptionalEmptiedByAMembersOwnEmpty) {
    for (bool json : {false, true}) {
        const auto o = run(json, [&](slog::logger& lg) {
            ebag b;
            ebag_fill(b);
            st.armed = true;
            lg.info("m", "pre", 11, "b", slog::value(b, ebag_view()), "post", 22);
        });
        EXPECT_EQ(o.fired, 1) << form(json);
        EXPECT_EQ(o.seen_dead, 0) << form(json);
        EXPECT_TRUE(says_changed(o, json)) << o.what << o.out.substr(0, 300);
        // the group through the optional: its whole value the text
        EXPECT_EQ(without_time(o.out, json), changed_line(json, "one"));
    }
}

// The changed container two levels down (an inner vector of a vector of
// vectors, grown by its element's getter): the text stands for the whole
// attribute, the outer vector's, in place of what was written of it
TEST(SlogKeptPlaces, AContainerTwoLevelsDown) {
    for (bool json : {false, true}) {
        const auto o = run(json, [&](slog::logger& lg) {
            nbag b;
            nbag_fill(b);
            st.armed = true;
            lg.info("m", "pre", 11, "b", slog::value(b, nbag_view()), "post", 22);
        });
        EXPECT_EQ(o.fired, 1) << form(json);
        EXPECT_EQ(o.seen_dead, 0) << form(json);
        EXPECT_TRUE(says_changed(o, json)) << o.out.substr(0, 300);
        EXPECT_EQ(without_time(o.out, json), changed_line(json, "rows"));
    }
}

// with() copies the value when it is called: the copy carries the text in
// the member's place, and every record of the logger writes it so
TEST(SlogKeptPlaces, WithsCopyCarriesTheText) {
    for (bool json : {false, true}) {
        for (bool nested : {false, true}) {
            const auto o = run(json, [&](slog::logger& lg) {
                ebag e;
                nbag n;
                if (nested) {
                    nbag_fill(n);
                } else {
                    ebag_fill(e);
                }
                st.armed = true;
                slog::logger with = nested ? lg.with("pre", 11, "b", slog::value(n, nbag_view()), "post", 22)
                                           : lg.with("pre", 11, "b", slog::value(e, ebag_view()), "post", 22);
                with.info("m");
            });
            EXPECT_EQ(o.fired, 1) << form(json);
            EXPECT_EQ(o.seen_dead, 0) << form(json);
            EXPECT_EQ(without_time(o.out, json), changed_line(json, nested ? "rows" : "one"));
        }
    }
}

// A handler of the program: the value's text(), json() and as_group(), and
// a clone of the record, each made with the code armed again, carry the
// text in the member's place
TEST(SlogKeptPlaces, AHandlersReadsAndACloneCarryTheText) {
    for (bool nested : {false, true}) {
        reads = reads_t{};
        off_frame([&] {
            ebag e;
            nbag n;
            if (nested) {
                nbag_fill(n);
                rearm = [] {
                    const state_t was = st;   // what fired and what was seen so far kept
                    nbag_fill(*static_cast<nbag*>(was.parent));
                    st.fired = was.fired;
                    st.seen_dead = was.seen_dead;
                    st.armed = true;
                };
            } else {
                ebag_fill(e);
                rearm = [] {
                    const state_t was = st;
                    ebag_fill(*static_cast<ebag*>(was.parent));
                    st.fired = was.fired;
                    st.seen_dead = was.seen_dead;
                    st.armed = true;
                };
            }
            member_key = nested ? "rows" : "one";
            slog::logger lg(slog::options{.handler = slog::handler(reader{}), .level = slog::level(-100)});
            if (nested) {
                lg.info("m", "pre", 11, "b", slog::value(n, nbag_view()), "post", 22);
            } else {
                lg.info("m", "pre", 11, "b", slog::value(e, ebag_view()), "post", 22);
            }
            EXPECT_EQ(st.fired, 4);   // once a read: text(), json(), as_group(), clone()
            EXPECT_EQ(st.seen_dead, 0);
            st.armed = false;
            st.parent = nullptr;
            rearm = nullptr;
        });
        const std::string field = nested ? "rows" : "one";
        EXPECT_EQ(reads.records, 1);
        EXPECT_EQ(reads.text, "[tag=1 " + field + "=" + ErrorText + "]");
        EXPECT_EQ(reads.json, "{\"tag\":1,\"" + field + "\":\"" + ErrorText + "\"}");
        EXPECT_EQ(reads.member, ErrorText);
        EXPECT_EQ(reads.clone, "[tag=1 " + field + "=" + ErrorText + "]");
    }
}

// Two optionals on the way (the thread's chain): the outer one emptied by
// the getter of a record under the inner one
TEST(SlogKeptPlaces, AnOuterOptionalEmptiedUnderAnInnerOne) {
    auto iview = mapper_view<irec>({{"n", &irec::n}, {"inner", &irec::inner, el_view()}});
    auto view = mapper_view<orec>({
        {"tag",
         [](const orec& b) {
             st.parent = const_cast<orec*>(&b);
             return b.tag;
         }},
        {"outer", &orec::outer, iview},
    });
    for (bool json : {false, true}) {
        const auto o = run(json, [&](slog::logger& lg) {
            orec b;
            b.tag = 1;
            b.outer = irec{};
            b.outer->n = 3;
            b.outer->inner = el(5, 105);
            st = state_t{&b, &reset_outer, true, 5, 0};
            lg.info("m", "pre", 11, "b", slog::value(b, view), "post", 22);
        });
        EXPECT_EQ(o.fired, 1) << form(json);
        EXPECT_EQ(o.seen_dead, 0) << form(json) << ": " << o.out;
        EXPECT_TRUE(says_changed(o, json)) << o.what << o.out.substr(0, 300);
        EXPECT_EQ(without_time(o.out, json), changed_line(json, "outer"));   // the outer optional's group, the inner's in it
    }
}

// A container under an optional's record, emptied by its element's getter:
// the container's walk looks at the optional on the thread's chain
TEST(SlogKeptPlaces, AContainerUnderAnOptionalEmptiedByItsElementsGetter) {
    auto lview = mapper_view<lrec>({{"n", &lrec::n}, {"list", &lrec::list, el_view()}});
    auto view = mapper_view<lbag>({
        {"tag",
         [](const lbag& b) {
             st.parent = const_cast<lbag*>(&b);
             return b.tag;
         }},
        {"one", &lbag::one, lview},
    });
    for (bool json : {false, true}) {
        const auto o = run(json, [&](slog::logger& lg) {
            lbag b;
            b.tag = 1;
            b.one = lrec{};
            for (int32_t k = 0; k < 8; ++k) {
                b.one->list.push_back(el(k, k + 100));
            }
            st = state_t{&b, &reset_one, true, 5, 0};
            lg.info("m", "pre", 11, "b", slog::value(b, view), "post", 22);
        });
        EXPECT_EQ(o.fired, 1) << form(json);
        EXPECT_EQ(o.seen_dead, 0) << form(json);
        EXPECT_TRUE(says_changed(o, json)) << o.what << o.out.substr(0, 300);
        // the optional's group, its n and the list's text written before the change seen taken back
        EXPECT_EQ(without_time(o.out, json), changed_line(json, "one"));
    }
}

// A getter that logs a value of its own (an optional's record, on the
// thread's chain above the outer walk's): both lines whole, nothing said
TEST(SlogKeptPlaces, ALogCallInsideAGetter) {
    static io::buffer* inner_out = nullptr;
    static const mapper_view<lbag>* inner_view = nullptr;
    auto lview = mapper_view<lrec>({{"n", &lrec::n}, {"list", &lrec::list, el_view()}});
    auto view = mapper_view<lbag>({
        {"tag",
         [](const lbag& b) {
             st.parent = const_cast<lbag*>(&b);
             return b.tag;
         }},
        {"one", &lbag::one, lview},
    });
    for (bool json : {false, true}) {
        std::string inner;
        const auto o = run(json, [&](slog::logger& lg) {
            io::buffer out;
            inner_out = &out;
            lbag b;
            b.tag = 1;
            b.one = lrec{};
            for (int32_t k = 0; k < 4; ++k) {
                b.one->list.push_back(el(k, k + 100));
            }
            inner_view = &view;
            st = state_t{&b,
                         [] {
                             // a record kept at an optional, its walk's
                             // node on the chain above the outer walk's
                             slog::logger in(slog::options{.out = *inner_out, .level = slog::level(-100), .utc = true});
                             lbag nb;
                             nb.tag = 9;
                             nb.one = lrec{};
                             nb.one->n = 4;
                             nb.one->list.push_back(el(70, 170));
                             in.info("inner", "b", slog::value(nb, *inner_view));
                         },
                         true, 2, 0};
            lg.info("m", "pre", 11, "b", slog::value(b, view), "post", 22);
            inner = slog_test::text_of(out);
            inner_out = nullptr;
            inner_view = nullptr;
        });
        EXPECT_EQ(o.fired, 1) << form(json);
        EXPECT_EQ(o.seen_dead, 0) << form(json);
        EXPECT_FALSE(o.threw) << o.what;
        EXPECT_TRUE(whole_line(o.out, json)) << o.out;
        EXPECT_EQ(o.out.find(Changed), std::string::npos) << o.out;
        EXPECT_TRUE(whole_line(inner, false)) << inner;
        EXPECT_NE(inner.find("msg=inner b.tag=9 b.one.n=4 b.one.list="), std::string::npos) << inner;
        EXPECT_EQ(inner.find(Changed), std::string::npos) << inner;
    }
}

// A record after one the program's code changed is written whole
TEST(SlogKeptPlaces, TheNextRecordIsWhole) {
    for (bool json : {false, true}) {
        outcome o = run(json, [&](slog::logger& lg) {
            using C = vector<el>;
            bag<C> b;
            b.tag = 1;
            for (int32_t k = 0; k < 4; ++k) {
                b.items.push_back(el(k, k + 100));
            }
            st = state_t{&b, &grow_items<C>, true, 1, 0};
            lg.info("m", "pre", 11, "b", slog::value(b, bag_view<kind::vector, code::getter>()), "post", 22);
            lg.info("next", "k", 5);
        });
        EXPECT_EQ(o.seen_dead, 0);
        const size_t at = o.out.rfind(json ? "{\"time\"" : "time=");
        ASSERT_NE(at, std::string::npos) << o.out;
        const std::string last = o.out.substr(at);
        EXPECT_TRUE(whole_line(last, json)) << last;
        EXPECT_EQ(without_time(last, json), json ? "{\"level\":\"INFO\",\"msg\":\"next\",\"k\":5}\n" : "level=INFO msg=next k=5\n");
    }
}

// A map's other entries erased by a value's getter: each entry is held by
// its node (DESIGN 1544), the erased ones not yet written passed over, the
// line whole with nothing said, in a hashed map as in a sorted one (the
// base ended a hashed map's value at its changed count)
TEST(SlogKeptPlaces, AMapsOtherEntriesErasedByAValuesGetter) {
    for (bool json : {false, true}) {
        for (int field : {0, 1}) {
            const auto m = run(json, [&](slog::logger& lg) {
                using M = map<string, el>;
                bag<M> b;
                b.tag = 1;
                for (int32_t k = 0; k < 64; ++k) {
                    b.items[string("k" + std::to_string(k))] = el(k, k + 100);
                }
                st = state_t{&b, &erase_others<M>, true, 5, field};
                lg.info("m", "pre", 11, "b", slog::value(b, bag_view<kind::map, code::getter>()), "post", 22);
            });
            EXPECT_EQ(m.fired, 1);
            EXPECT_EQ(m.seen_dead, 0) << form(json);
            EXPECT_FALSE(m.threw);
            EXPECT_TRUE(whole_line(m.out, json)) << m.out.substr(0, 300);
            EXPECT_EQ(m.out.find(Changed), std::string::npos) << m.out.substr(0, 300);
            EXPECT_EQ(m.out.find("106"), std::string::npos) << m.out.substr(0, 300);
            EXPECT_NE(m.out.find("105"), std::string::npos) << m.out.substr(0, 300);
            const auto s = run(json, [&](slog::logger& lg) {
                using M = sorted_map<string, el>;
                bag<M> b;
                b.tag = 1;
                for (int32_t k = 0; k < 64; ++k) {
                    b.items[string("k" + std::to_string(k))] = el(k, k + 100);
                }
                st = state_t{&b, &erase_others<M>, true, 5, field};
                lg.info("m", "pre", 11, "b", slog::value(b, bag_view<kind::sorted_map, code::getter>()), "post", 22);
            });
            EXPECT_EQ(s.fired, 1);
            EXPECT_EQ(s.seen_dead, 0) << form(json);
            EXPECT_FALSE(s.threw);
            EXPECT_TRUE(whole_line(s.out, json)) << s.out.substr(0, 300);
        }
    }
}

// An object behind a pointer whose getter lets go of the program's last
// pointer to it: the walk's frames keep it; as an element of a vector the
// getter clears, the vector's change ends the value
TEST(SlogKeptPlaces, APointedObjectStaysWhileWritten) {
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
    auto view = mapper_view<pbag>({{"tag", &pbag::tag}, {"head", &pbag::head, nview}, {"list", &pbag::list, nview}});
    for (bool in_list : {false, true}) {
        for (bool json : {false, true}) {
            const auto o = run(json, [&](slog::logger& lg) {
                pbag b;
                b.tag = 1;
                put_head(b, in_list);
                collector::clear_stack();
                st = state_t{&b, &drop_head, true, 5, 0};
                lg.info("m", "pre", 11, "b", slog::value(b, view), "post", 22);
            });
            EXPECT_EQ(o.fired, 1);
            EXPECT_EQ(o.seen_dead, 0) << form(json);
            if (in_list) {
                EXPECT_TRUE(says_changed(o, json)) << o.out;
            } else {
                EXPECT_FALSE(o.threw);
                EXPECT_TRUE(whole_line(o.out, json)) << o.out;
                EXPECT_NE(o.out.find(json ? "\"a\":\"7\"" : "b.head.a=7"), std::string::npos) << o.out;
            }
        }
    }
}

// A map's key whose type has to_text and to_json (core's kind custom_json,
// its text still made through to_text before the entry): the program's code,
// which here grows the outer vector holding the map; the text for the outer
// vector, the attribute's value
TEST(SlogKeptPlaces, AKeysTextOfATypeWithToJson) {
    for (bool json : {false, true}) {
        const auto o = run(json, [&](slog::logger& lg) {
            outer<keyed_map> v;
            fill_keyed(v);
            st = state_t{nullptr, &grow_rows<keyed_map>, true, 1, 0};
            lg.info("m", "pre", 11, "b", slog::value(v, keyed_view()), "post", 22);
        });
        EXPECT_EQ(o.fired, 1) << form(json);
        EXPECT_EQ(o.seen_dead, 0) << form(json);
        EXPECT_EQ(without_time(o.out, json), changed_line(json, "rows"));
    }
}

// A getter's value whose destructor grows the vector holding the record: it
// runs after the entry's emission returns, before the record's next field is
// read by its place
TEST(SlogKeptPlaces, AGettersValueWhoseDestructorActs) {
    for (bool json : {false, true}) {
        const auto o = run(json, [&](slog::logger& lg) {
            bag<vector<drow>> b;
            fill_drows(b);
            st = state_t{&b, &grow_items<vector<drow>>, true, 2, 4};
            lg.info("m", "pre", 11, "b", slog::value(b, drow_view()), "post", 22);
        });
        EXPECT_EQ(o.fired, 1) << form(json);
        EXPECT_EQ(o.seen_dead, 0) << form(json);
        EXPECT_EQ(without_time(o.out, json), changed_line(json, "items"));
    }
}

// The lines of values nothing changes, as the base wrote them: every cell
// of the product unarmed, both writers, the time left out
TEST(SlogKeptPlaces, UnchangedValuesWriteTheBasesLines) {
    uint64_t h = 0xcbf29ce484222325ull;
    int cells = 0;
    digest_kinds<kind::vector, kind::deque, kind::array, kind::list, kind::map, kind::sorted_map, kind::tuple, kind::optional>(h, cells);
    EXPECT_EQ(cells, 44);
    std::printf("digest %016llx\n", static_cast<unsigned long long>(h));
    // printed by this test over the base (105704005, the seat's old-code run)
    EXPECT_EQ(h, 0xe398e4358584c057ull);
}

// ---- Fix round 1 (the review of package 1522: D1 to D4, R10) ----
namespace slog_kept {
    // The line of a record whose attribute b is written whole, no error's
    // text in it, pre and post around it, nothing thrown
    bool written_whole(const outcome& o, bool json) {
        return !o.threw && whole_line(o.out, json) && o.out.find(Changed) == std::string::npos
            && o.out.find(json ? "\"pre\":11," : " pre=11 ") != std::string::npos
            && o.out.find(json ? ",\"post\":22}\n" : " post=22\n") != std::string::npos;
    }

    // The same record inside a vector: written by go_text, json_any
    struct rwrap {
        int32_t tag = 0;
        vector<rbag> rows;
    };
    mapper_view<rwrap> rwrap_view() {
        return mapper_view<rwrap>({{"tag", &rwrap::tag}, {"rows", &rwrap::rows, rbag_view()}});
    }

    // A group reached through an optional: its plain first field given to
    // the program's replace_attr hook, which empties the optional; its
    // second field a text type read by its place after it
    struct hin {
        int32_t a = 0;
        ptext b;
        void describe(field_list& f) {
            f.add("a", a);
            f.add("b", b);
        }
    };
    struct hout {
        int32_t tag = 0;
        optional<hin> in;
        void describe(field_list& f) {
            f.add("tag", tag);
            f.add("in", in);
        }
    };

    // The same with a member the hook reads the text of (a value of kind
    // any), whose element's getter empties the optional
    struct hin2 {
        int32_t a = 0;
        vector<el> items;
    };
    struct hout2 {
        int32_t tag = 0;
        optional<hin2> in;
    };
    void reset_in2() {
        static_cast<hout2*>(st.parent)->in.reset();
    }
    mapper_view<hout2> hout2_view() {
        mapper_view<hin2> iv({{"a", &hin2::a}, {"items", &hin2::items, el_view()}});
        return mapper_view<hout2>({{"tag", &hout2::tag}, {"in", &hout2::in, iv}});
    }

    // A map of records under a key of a text type, the last member of an
    // element of an outer vector: the first key's text (asked before the
    // walk chooses how it writes the map) grows the outer vector
    struct rkey {
        int32_t v = 0;
        string to_text() const {
            const int32_t x = v;
            act_now(x, 0);
            return string("k" + std::to_string(x));
        }
        static optional<rkey> from_text(const string& s) {
            return rkey{int32_t(std::stoi(std::string(s.as_string_view().substr(1))))};
        }
        friend bool operator==(const rkey&, const rkey&) = default;
        friend bool operator<(const rkey& a, const rkey& b) {
            return a.v < b.v;
        }
    };
    using kmap = sorted_map<rkey, el>;
    struct kholder {
        int32_t tag = 0;
        kmap inner;
    };
    struct kouter {
        int32_t tag = 0;
        vector<kholder> rows;
    };
    void grow_krows() {
        auto& rows = static_cast<kouter*>(st.parent)->rows;
        for (int i = 0; i < 4096; ++i) {
            rows.push_back(kholder());
        }
    }
    mapper_view<kouter> kouter_view() {
        mapper_view<kholder> hv({{"tag", &kholder::tag}, {"inner", &kholder::inner, el_view()}});
        return mapper_view<kouter>({
            {"tag",
             [](const kouter& o) {
                 st.parent = const_cast<kouter*>(&o);
                 return o.tag;
             }},
            {"rows", &kouter::rows, hv},
        });
    }

    // Values of the program a hundred levels deep (past MaxDepth, 64):
    // records in vectors (go_text, json_any) and records behind tracked
    // pointers (the Record walk, its copy)
    struct cnode {
        int32_t id = 0;
        vector<cnode> kids;
        void describe(field_list& f) {
            f.add("id", id);
            f.add("kids", kids);
        }
    };
    struct rnode {
        int32_t id = 0;
        tracked_ptr<rnode> next;
        void describe(field_list& f) {
            f.add("id", id);
            f.add("next", next);
        }
    };

    // What a handler of the program got: each top-level attribute's key and
    // the text of its value, and the text of b in a clone of the record
    struct got_t {
        std::string attrs;
        std::string clone;
    };
    inline got_t got;   // plain data of the test

    struct catcher {
        using families = sgcl::families<slog::family::handler>;
        void handle(const slog::record& r) const {
            for (slog::attr a : r) {
                got.attrs += std::string(a.key().data(), a.key().size()) + "=" + std_of(a.value().text()) + " ";
            }
            const slog::record c = r.clone();
            for (slog::attr a : c) {
                if (a.key() == "c") {
                    got.clone = std_of(a.value().text());
                }
            }
        }
    };

    // A record whose omit_empty field is there the first time its getter is
    // called and empty after (a counter of its calls): the scan of the
    // handler's redaction sees it, the copy does not
    inline int flag_calls = 0;
    struct gbag {
        int32_t tag = 0;
    };
    mapper_view<gbag> gbag_view() {
        return mapper_view<gbag>({
            {"tag", &gbag::tag},
            {"flag", [](const gbag&) { return ++flag_calls == 1 ? string("x") : string(); }, field_options{.omit_empty = true}},
        });
    }

    // The hook that masks the attribute card (a key off the redaction list)
    decision<slog::attr> mask_card(const slog::attr_path&, const slog::attr& a) {
        if (a.key() == "card") {
            return decision<slog::attr>::replace(slog::attr(string("card"), string("***")));
        }
        return decision<slog::attr>::allow();
    }
}

// D1: a getter returning a reference into a vector of the same record, whose
// element's getter grows that vector: the element read from the walk's copy
TEST(SlogKeptPlaces, AGroupGettersReferenceIntoItsOwnVector) {
    for (bool json : {false, true}) {
        const auto o = run(json, [&](slog::logger& lg) {
            rbag b;
            fill_rbag(b);
            st = state_t{nullptr, &grow_rbag, true, 0, 0};
            lg.info("m", "pre", 11, "b", slog::value(b, rbag_view()), "post", 22);
        });
        EXPECT_EQ(o.fired, 1) << form(json);
        EXPECT_EQ(o.seen_dead, 0) << form(json);
        EXPECT_EQ(without_time(o.out, json), json ? "{\"level\":\"INFO\",\"msg\":\"m\",\"pre\":11,\"b\":{\"tag\":1,\"first\":{\"id\":0,\"tail\":100}},\"post\":22}\n"
                                                  : "level=INFO msg=m pre=11 b.tag=1 b.first.id=0 b.first.tail=100 post=22\n");
    }
}

// The same record inside a vector (go_text, json_any)
TEST(SlogKeptPlaces, AnAnyGettersReferenceIntoItsOwnVector) {
    for (bool json : {false, true}) {
        const auto o = run(json, [&](slog::logger& lg) {
            rwrap w;
            w.tag = 1;
            rbag b;
            fill_rbag(b);
            w.rows.push_back(b);
            st = state_t{nullptr, &grow_rbag, true, 0, 0};
            lg.info("m", "pre", 11, "b", slog::value(w, rwrap_view()), "post", 22);
        });
        EXPECT_EQ(o.fired, 1) << form(json);
        EXPECT_EQ(o.seen_dead, 0) << form(json);
        EXPECT_TRUE(written_whole(o, json)) << o.out;
        EXPECT_NE(o.out.find(json ? "\"first\":{\"id\":0,\"tail\":100}" : "first:{id:0 tail:100}"), std::string::npos) << o.out;
    }
}

// A scalar's representation returning a reference into the record's vector
TEST(SlogKeptPlaces, ARepresentationsReferenceIntoTheRecordsVector) {
    for (bool json : {false, true}) {
        const auto o = run(json, [&](slog::logger& lg) {
            dhold h;
            fill_dhold(h);
            st = state_t{nullptr, &grow_dels, true, 7, 0};
            lg.info("m", "pre", 11, "b", slog::value(h, dhold_rep_view()), "post", 22);
        });
        EXPECT_EQ(o.fired, 1) << form(json);
        EXPECT_EQ(o.seen_dead, 0) << form(json);
        EXPECT_EQ(without_time(o.out, json), json ? "{\"level\":\"INFO\",\"msg\":\"m\",\"pre\":11,\"b\":{\"tag\":1,\"s\":{\"d\":{\"a\":\"7\",\"b\":\"8\"}}},\"post\":22}\n"
                                                  : "level=INFO msg=m pre=11 b.tag=1 b.s.d.a=7 b.s.d.b=8 post=22\n");
    }
}

// D2: the program's replace_attr hook, given a group's first field, empties
// the optional holding the group: the group's whole value the error's text
TEST(SlogKeptPlaces, AHookEmptiesTheOptionalHoldingTheGroup) {
    for (bool json : {false, true}) {
        int dead = 0;
        int hooked = 0;
        std::string line;
        off_frame([&] {
            io::buffer out;
            hout h;
            h.tag = 1;
            h.in = hin{};
            h.in->a = 3;
            h.in->b = ptext(5);
            st = state_t{};
            slog::logger lg(slog::options{.out = out, .level = slog::level(-100), .json = json, .utc = true,
                                          .replace_attr = [&h, &hooked](const slog::attr_path&, const slog::attr& a) {
                                              if (a.key() == "a" && h.in) {
                                                  ++hooked;
                                                  h.in.reset();
                                                  collector::force_collect(true);
                                              }
                                              return decision<slog::attr>::allow();
                                          }});
            lg.info("m", "pre", 11, "b", slog::value(h, mapper_view<hout>()), "post", 22);
            dead = st.seen_dead;
            line = slog_test::text_of(out);
        });
        EXPECT_EQ(hooked, 1) << form(json);
        EXPECT_EQ(dead, 0) << form(json);
        EXPECT_EQ(without_time(line, json), changed_line(json, "in"));
    }
}

// The hook reads the text of a member of kind any whose element's getter
// empties the optional holding the group: the hook gets the error's text,
// the member is never written from the destroyed record
TEST(SlogKeptPlaces, AHookReadsAMemberWhoseGetterEmptiesTheOptional) {
    for (bool json : {false, true}) {
        int dead = 0;
        std::string line;
        std::string seen;
        off_frame([&] {
            io::buffer out;
            hout2 h;
            h.tag = 1;
            h.in = hin2{};
            h.in->a = 3;
            for (int32_t k = 0; k < 4; ++k) {
                h.in->items.push_back(el(k, k + 100));
            }
            st = state_t{&h, &reset_in2, true, 0, 0};
            slog::logger lg(slog::options{.out = out, .level = slog::level(-100), .json = json, .utc = true,
                                          .replace_attr = [&seen](const slog::attr_path&, const slog::attr& a) {
                                              if (a.key() == "items") {
                                                  seen = std_of(a.value().text());
                                              }
                                              return decision<slog::attr>::allow();
                                          }});
            lg.info("m", "pre", 11, "b", slog::value(h, hout2_view()), "post", 22);
            dead = st.seen_dead;
            st.armed = false;
            st.parent = nullptr;
            line = slog_test::text_of(out);
        });
        EXPECT_EQ(dead, 0) << form(json);
        EXPECT_EQ(seen, ErrorText) << form(json);
        EXPECT_EQ(without_time(line, json), changed_line(json, "in"));
    }
}

// D3: a map of records under a key of a text type: its first key's text,
// made before the walk chooses the map's form, grows the outer vector
TEST(SlogKeptPlaces, AMapKeysTextBeforeTheMapsFormIsChosen) {
    for (bool json : {false, true}) {
        const auto o = run(json, [&](slog::logger& lg) {
            kouter v;
            v.tag = 1;
            for (int32_t r = 0; r < 2; ++r) {
                kholder h;
                h.tag = r + 1;
                for (int32_t k = 0; k < 2; ++k) {
                    h.inner[rkey{r * 10 + k}] = el(r * 10 + k, 100 + k);
                }
                v.rows.push_back(h);
            }
            st = state_t{nullptr, &grow_krows, true, 0, 0};
            lg.info("m", "pre", 11, "b", slog::value(v, kouter_view()), "post", 22);
        });
        EXPECT_EQ(o.fired, 1) << form(json);
        EXPECT_EQ(o.seen_dead, 0) << form(json);
        EXPECT_EQ(without_time(o.out, json), changed_line(json, "rows"));
    }
}

namespace slog_kept {
    // Built optimized and without a sanitizer: where a value MaxDepth (64)
    // levels deep fits 128 KB (the reason the tests of the net tell builds
    // apart as Avro.SmallStackRecursiveTypes does)
#if defined(NDEBUG)
    constexpr bool Optimized = small_stack::SanitizerFactor == 1;
#else
    constexpr bool Optimized = false;
#endif

    // A cnode chain of n levels below its root, and a chain of n rnodes
    // after its head
    cnode cnode_chain(int32_t n) {
        cnode root;
        cnode* at = &root;
        for (int32_t i = 0; i < n; ++i) {
            at->kids.push_back(cnode{i + 1, {}});
            at = &at->kids[0];
        }
        return root;
    }

    tracked_ptr<rnode> rnode_chain(int32_t n) {
        tracked_ptr<rnode> chain = make_tracked<rnode>();
        tracked_ptr<rnode> end = chain;
        for (int32_t i = 0; i < n; ++i) {
            tracked_ptr<rnode> next = make_tracked<rnode>();
            next->id = i + 1;
            end->next = next;
            end = next;
        }
        return chain;
    }

    // The forms of the deep tests, each a string of its own: the text and
    // the JSON line of records in vectors (go_text, json_any), of records
    // behind pointers (the Record walk) and of with()'s copy, the lines
    // without their time; then what a handler of the program got, the
    // attributes' text and a clone's
    std::vector<std::string> deep_lines(const cnode& root, const rnode& head) {
        std::vector<std::string> s;
        io::buffer out;
        for (bool json : {false, true}) {
            slog::logger lg(slog::options{.out = out, .json = json, .utc = true});
            auto take = [&] {
                s.push_back(without_time(slog_test::text_of(out), json));   // one line at a time: its time taken out
                out.clear();
            };
            lg.info("m", "c", slog::value(root, mapper_view<cnode>()));
            take();
            lg.info("m", "c", slog::value(head, mapper_view<rnode>()));
            take();
            lg.with("c", slog::value(head, mapper_view<rnode>())).info("m");
            take();
        }
        got = got_t{};
        slog::logger(slog::options{.handler = slog::handler(catcher{})}).info("m", "c", slog::value(head, mapper_view<rnode>()));
        s.push_back(got.attrs);
        s.push_back(got.clone);
        return s;
    }

    // Whether `small` is `whole` ended shorter by the net (DESIGN 1622): a
    // piece of `whole` between a prefix and a suffix both keep is left out,
    // "..." in its place (the text form of a value of the program) or
    // nothing (a described type left out of the Record walk, the closers
    // that follow it kept)
    bool cut_of(const std::string& small, const std::string& whole) {
        size_t p = 0;
        while (p < small.size() && p < whole.size() && small[p] == whole[p]) {
            ++p;
        }
        size_t q = 0;
        while (q < small.size() - p && q < whole.size() - p && small[small.size() - 1 - q] == whole[whole.size() - 1 - q]) {
            ++q;
        }
        const std::string_view mid(small.data() + p, small.size() - p - q);
        return whole.size() - p - q > 0 && (mid.empty() || mid == "...");
    }
}

// D4: values a hundred levels deep on a thread of 128 KB: text and JSON of
// records in vectors, the Record walk of records behind pointers, with()'s
// copy and a handler's clone, each as on the main thread where the build is
// optimized and has no sanitizer. A level of the JSON walk took about
// 3.8 KB a record in a vector without optimisation before DESIGN 1622
// (1.9 KB of each of slog's 64 levels: probe 1620-C), so such a build ran
// off the end of the 128 KB there
// (SIGBUS, the full tests of 2026-12-07); its walks now end the value where
// the stack left is under the library's reserve, as past MaxDepth ("..." in
// text, json.Marshal's cycle error in JSON, the described types left out of
// the Record walk), and nothing else: each form is the main thread's or
// that one ended shorter (cut_of). The test tells the two by the build
// (Optimized above): an optimized build without a sanitizer whose lines
// differ fails it
TEST(SlogKeptPlaces, DeepValuesOnASmallStack) {
    const cnode root = cnode_chain(100);
    const tracked_ptr<rnode> chain = rnode_chain(100);
    const rnode& head = *chain;
    const std::vector<std::string> main_thread = deep_lines(root, head);
    std::vector<std::string> small;
    small_stack::on_stack([&] { small = deep_lines(root, head); }, 128 * 1024);
    ASSERT_EQ(small.size(), main_thread.size());
    int cut = 0;
    for (size_t k = 0; k < small.size(); ++k) {
        if (Optimized) {
            EXPECT_EQ(small[k], main_thread[k]) << k;
        } else if (small[k] != main_thread[k]) {
            EXPECT_TRUE(cut_of(small[k], main_thread[k])) << k << ": " << small[k] << "\n" << main_thread[k];
            ++cut;
        }
    }
    // the levels of slog the text of records in vectors went before the
    // net ended it (two a record: the record and its vector), for the
    // page's figure (slog/README.md): 64 where the build fits
    const size_t at = small[0].find("...");
    const std::string_view written(small[0].data(), at == std::string::npos ? small[0].size() : at);
    size_t records = 0;
    for (size_t i = written.find("{id:"); i != std::string_view::npos; i = written.find("{id:", i + 1)) {
        ++records;
    }
    std::printf("SLOG-SMALL 128 KB: %d of %zu forms ended shorter by the net; records in vectors written %zu levels deep\n", cut, small.size(),
                2 * records);
    EXPECT_NE(main_thread[1].find("c.next.next.next.id=3"), std::string::npos);
    EXPECT_NE(main_thread[0].find("{id:1 kids:[{id:2"), std::string::npos);
}

// The net of the walks in every build (DESIGN 1622): on a thread whose stack
// is nearly used up, placed above the library's reserve by twice the least
// margin at which values two levels deep are written as on the main thread
// (stack_left.h), values 60 levels deep (inside MaxDepth: written whole on
// the main thread) are ended by the net as past MaxDepth, in every form:
// the text of records in vectors with "...", their JSON json.Marshal's
// cycle error (the line of a value past MaxDepth), the Record walk, with()'s
// copy and a handler's reads with the deeper described types left out;
// values two levels deep are still written there as on the main thread.
// Before 1622 the walks had no net and ran off the end of the stack there
// (SIGBUS)
TEST(SlogKeptPlaces, DeepValuesNearTheEndOfTheStack) {
    const cnode shallow_root = cnode_chain(2);
    const tracked_ptr<rnode> shallow_chain = rnode_chain(2);
    const cnode deep_root = cnode_chain(30);   // 60 of slog's levels: a record and its vector each
    const tracked_ptr<rnode> deep_chain = rnode_chain(60);
    const std::vector<std::string> shallow_main = deep_lines(shallow_root, *shallow_chain);
    const std::vector<std::string> deep_main = deep_lines(deep_root, *deep_chain);
    const std::vector<std::string> past_main = deep_lines(cnode_chain(40), *deep_chain);   // 80 levels: JSON's cycle error
    ASSERT_EQ(deep_main[0].find("..."), std::string::npos);   // written whole on the main thread
    ASSERT_NE(deep_main[1].find(".id=60"), std::string::npos);
    ASSERT_NE(past_main[3], deep_main[3]);
    size_t least = 0;
    int done = 0;
    std::vector<std::string> shallow_there, deep_there;
    small_stack::on_stack([&] {
        least = stack_left_test::least_margin([&] { return deep_lines(shallow_root, *shallow_chain) == shallow_main; });
        if (least == 0) {
            return;
        }
        stack_left_test::at_left(sgcl::detail::StackReserve + 2 * least, [&] {
            deep_there = deep_lines(deep_root, *deep_chain);
            shallow_there = deep_lines(shallow_root, *shallow_chain);
            ++done;
        });
    }, 128 * 1024);
    ASSERT_NE(least, 0u);
    std::printf("slog net: values two levels deep are written %zu B above the reserve of %zu B; 60 levels placed %zu B above it\n", least,
                sgcl::detail::StackReserve, 2 * least);
    ASSERT_EQ(done, 1);
    EXPECT_EQ(shallow_there, shallow_main);
    ASSERT_EQ(deep_there.size(), deep_main.size());
    // text of records in vectors: "..." where the net ended it
    EXPECT_NE(deep_there[0], deep_main[0]);
    EXPECT_NE(deep_there[0].find("..."), std::string::npos) << deep_there[0];
    EXPECT_TRUE(cut_of(deep_there[0], deep_main[0])) << deep_there[0];
    // JSON of records in vectors: the line of a value past MaxDepth
    EXPECT_EQ(deep_there[3], past_main[3]);
    // the Record walk, with()'s copy, the handler's reads: the deeper
    // described types left out
    for (size_t k : {size_t(1), size_t(2), size_t(4), size_t(5), size_t(6), size_t(7)}) {
        EXPECT_NE(deep_there[k], deep_main[k]) << k;
        EXPECT_TRUE(cut_of(deep_there[k], deep_main[k])) << k << ": " << deep_there[k];
    }
}

namespace slog_kept {
    // A credential at the bottom of a chain of described types (the review
    // of package 1622, D1)
    struct cred {
        string password;
        void describe(field_list& f) {
            f.add("password", password);
        }
    };
    struct snode {
        int32_t id = 0;
        tracked_ptr<snode> next;
        tracked_ptr<cred> extra;
        void describe(field_list& f) {
            f.add("id", id);
            f.add("next", next);
            f.add("extra", extra);
        }
    };

    // A record read plainly (a view of member pointers: reading it runs
    // none of the program's code, so a logger with a hook scans it in
    // place rather than in a copy)
    struct pinbag {
        string pin;
    };
    mapper_view<pinbag> pinbag_view() {
        return mapper_view<pinbag>({{"pin", &pinbag::pin}});
    }

    // What a handler read on a thread of its own inside its call (the
    // record is valid for the call): every leaf named password or pin, as
    // "key@<groups>=<text> "
    inline std::string read_there;   // plain data of the test

    void read_leaves(const slog::attrs& g, int depth) {
        for (slog::attr a : g) {
            const std::string key(a.key().data(), a.key().size());
            if (a.value().type() == slog::value::kind::group) {
                read_leaves(a.value().as_group(), depth + 1);
            } else if (key == "password" || key == "pin") {
                read_there += key + "@" + std::to_string(depth) + "=" + std_of(a.value().text()) + " ";
            }
        }
    }

    struct reader_elsewhere {
        using families = sgcl::families<slog::family::handler>;
        void handle(const slog::record& r) const {
            sgcl::thread t([&r] {
                for (slog::attr a : r) {
                    if (a.value().type() == slog::value::kind::group) {
                        read_leaves(a.value().as_group(), 1);
                    }
                }
            });
            t.join();
        }
    };

    // The chain logged to that handler under the default redaction
    std::string chain_read(const snode& head) {
        read_there.clear();
        slog::logger(slog::options{.handler = slog::handler(reader_elsewhere{})}).info("m", "c", head);
        return read_there;
    }

    // `inner` inside N more groups of the program's own
    template<int N, class G>
    void info_in_groups(const slog::logger& lg, const G& inner) {
        if constexpr (N == 0) {
            lg.info("m", inner);
        } else {
            info_in_groups<N - 1>(lg, slog::group("g", inner));
        }
    }

    // The plain record 31 groups deep logged to that handler, with a hook
    // that masks pin (a key off the redaction list); `hooked` counts the
    // hook's pins
    std::string pin_read(const pinbag& b, std::string& hooked) {
        read_there.clear();
        slog::options o{.handler = slog::handler(reader_elsewhere{})};
        o.replace_attr = [&hooked](const slog::attr_path&, const slog::attr& a) {
            if (a.key() == "pin") {
                hooked += "pin ";
                return decision<slog::attr>::replace(slog::attr(string("pin"), string("***")));
            }
            return decision<slog::attr>::allow();
        };
        slog::logger lg(o);
        info_in_groups<30>(lg, slog::group("g", "p", slog::value(b, pinbag_view())));
        return read_there;
    }
}

// D1 of the review of package 1622: the handler's scan (redact.cpp,
// RuleScan) stops where the logging thread's stack is low, while the
// handler may read the record on another stack, below that point. A
// password at the bottom of a chain of 50 described types (the default
// redaction), and a pin in a plain record 31 groups deep (the program's
// replace_attr hook masking it), logged on a thread placed at a series of
// margins above the library's reserve, to a handler that reads the record
// on a thread of its own: the password is never read in clear, and a pin
// the handler reads is the hook's, wherever the nets of the logging thread
// end the value; at the smallest margins they end it (nothing of the
// credential reaches the handler). With the scan's stack cut taken for
// nothing to change (1c612e194) the handler read both in clear at margins
// of 4 to 16 KB (the reviewer's probe, optimized)
TEST(SlogKeptPlaces, SecretsBelowTheNetReachNoHandlerUnjudged) {
    const tracked_ptr<snode> head = make_tracked<snode>();
    tracked_ptr<snode> end = head;
    for (int32_t i = 0; i < 49; ++i) {
        tracked_ptr<snode> n = make_tracked<snode>();
        n->id = i + 1;
        end->next = n;
        end = n;
    }
    end->extra = make_tracked<cred>();
    end->extra->password = string("hunter2");
    const pinbag bag{string("1234")};
    std::string hooked_main;
    const std::string chain_main = chain_read(*head);
    const std::string pin_main = pin_read(bag, hooked_main);
    ASSERT_EQ(chain_main, "password@51=[REDACTED] ");   // read whole on the main thread, redacted
    ASSERT_EQ(pin_main, "pin@32=*** ");
    ASSERT_EQ(hooked_main, "pin ");
    struct Seen {
        size_t margin = 0;
        std::string chain, pin, hooked;
    };
    std::vector<Seen> seen;
    small_stack::on_stack([&] {
        for (size_t m = 256; m <= sgcl::detail::StackReserve / 2; m += 1024) {
            Seen s;
            s.margin = m;
            stack_left_test::at_left(sgcl::detail::StackReserve + m, [&] {
                s.chain = chain_read(*head);
                s.pin = pin_read(bag, s.hooked);
            });
            seen.push_back(std::move(s));
        }
    }, 128 * 1024);
    ASSERT_FALSE(seen.empty());
    size_t chain_cut = 0, pin_cut = 0;
    for (const Seen& s : seen) {
        EXPECT_EQ(s.chain.find("hunter2"), std::string::npos) << s.margin << " B: " << s.chain;
        EXPECT_TRUE(s.chain.empty() || s.chain == chain_main) << s.margin << " B: " << s.chain;
        EXPECT_EQ(s.pin.find("1234"), std::string::npos) << s.margin << " B: " << s.pin;
        EXPECT_TRUE(s.pin.empty() || (s.pin == pin_main && s.hooked == hooked_main)) << s.margin << " B: " << s.pin << "/ " << s.hooked;
        chain_cut += s.chain.empty();
        pin_cut += s.pin.empty();
    }
    std::printf("SLOG-SECRETS: %zu placements from %zu B above the reserve: the credential left out at %zu, the pin at %zu, "
                "else redacted and hooked\n", seen.size(), seen[0].margin, chain_cut, pin_cut);
    EXPECT_GT(chain_cut, 0u);   // the nets reached: at the smallest margins the value is ended
    EXPECT_GT(pin_cut, 0u);
}

// R10: the handler's redaction, a group the program's code changes while it
// is scanned (the scan's leaves are b.tag, b.one.id, "!ERROR", card, post;
// the copy's b.tag, b.one, card, post): the hook's replacement of card
// reaches card, post goes on as it is, and b.one, a leaf the hook never saw
// in the scan, is given to the hook before the handler gets it
TEST(SlogKeptPlaces, AHooksDecisionReachesTheLeafItWasGivenAfterAChange) {
    got = got_t{};
    std::string keys;
    off_frame([&] {
        ebag e;
        ebag_fill(e);
        st.armed = true;
        slog::options o{.handler = slog::handler(catcher{}), .level = slog::level(-100)};
        o.replace_attr = [&keys](const slog::attr_path& p, const slog::attr& a) {
            std::string path;
            for (size_t i = 0; i < p.size(); ++i) {
                path += std::string(p[i]) + ".";
            }
            keys += path + std::string(a.key().data(), a.key().size()) + " ";
            return mask_card(p, a);
        };
        slog::logger lg(o);
        lg.info("m", "b", slog::value(e, ebag_view()), "card", string("secret"), "post", 1);
        EXPECT_EQ(st.fired, 1);
        EXPECT_EQ(st.seen_dead, 0);
        st.armed = false;
        st.parent = nullptr;
    });
    EXPECT_NE(got.attrs.find("card=*** "), std::string::npos) << got.attrs;
    EXPECT_NE(got.attrs.find("post=1 "), std::string::npos) << got.attrs;
    EXPECT_EQ(got.attrs.find("secret"), std::string::npos) << got.attrs;
    EXPECT_NE(keys.find("b.one "), std::string::npos) << keys;   // the copy's leaf, given to the hook
}

// R10, with no change of the value: an omit_empty field there in the scan
// and empty in the copy (its getter counts its calls) shifts every later
// leaf of the copy by one; the replacement still reaches card alone
TEST(SlogKeptPlaces, AHooksDecisionReachesTheLeafItWasGivenAfterAnOmittedField) {
    got = got_t{};
    flag_calls = 0;
    off_frame([&] {
        gbag g;
        g.tag = 1;
        slog::options o{.handler = slog::handler(catcher{}), .level = slog::level(-100)};
        o.replace_attr = &mask_card;
        slog::logger lg(o);
        lg.info("m", "g", slog::value(g, gbag_view()), "card", string("secret"), "post", 1);
    });
    EXPECT_GE(flag_calls, 2);   // the scan's call and the copy's
    EXPECT_NE(got.attrs.find("card=*** "), std::string::npos) << got.attrs;
    EXPECT_NE(got.attrs.find("post=1 "), std::string::npos) << got.attrs;
    EXPECT_EQ(got.attrs.find("secret"), std::string::npos) << got.attrs;
}

// ---- round 2 of package 1522: the re-review's N1, N2, N3 ----
namespace slog_kept {
    constexpr const char* JsonCycle = "\"!ERROR:json: unsupported value: encountered a cycle\"";

    // One record of the ring's first record through a view of links, the
    // getters' calls counted; a walk that misses the cycle ends at the
    // budget (threw)
    struct ring_outcome {
        bool threw = false;
        long calls = 0;
        std::string out;
    };
    template<class Log>
    SGCL_NOINLINE ring_outcome log_ring(bool json, Log&& log) {
        ring_outcome o;
        ring_calls = 0;
        off_frame([&] {
            ring r[3];
            link_ring(r);
            io::buffer out;
            slog::logger lg(slog::options{.out = out, .level = slog::level(-100), .json = json, .utc = true});
            try {
                log(lg, r);
            } catch (const ring_budget&) {
                o.threw = true;
            }
            o.out = slog_test::text_of(out);
        });
        o.calls = ring_calls;
        return o;
    }

    // The ring's group as the base wrote it (derived from the walk's rule: a
    // record on the way down is a cycle, "..." in text, json.Marshal's cycle
    // error in JSON): with one link 1 -> 2 -> 3 -> back to 1; with two, the
    // previous link of each record after its next, from 1 the way 1 -> 3 -> 2
    std::string ring_line(bool json, int links) {
        const std::string e = JsonCycle;
        if (json) {
            if (links == 1) {
                return "{\"level\":\"INFO\",\"msg\":\"m\",\"r\":{\"id\":1,\"next\":{\"id\":2,\"next\":{\"id\":3,\"next\":" + e + "}}}}\n";
            }
            return "{\"level\":\"INFO\",\"msg\":\"m\",\"r\":{\"id\":1,\"next\":{\"id\":2,\"next\":{\"id\":3,\"next\":" + e + ",\"prev\":" + e
                 + "},\"prev\":" + e + "},\"prev\":{\"id\":3,\"next\":" + e + ",\"prev\":{\"id\":2,\"next\":" + e + ",\"prev\":" + e + "}}}}\n";
        }
        if (links == 1) {
            return "level=INFO msg=m r.id=1 r.next.id=2 r.next.next.id=3 r.next.next.next=...\n";
        }
        return "level=INFO msg=m r.id=1 r.next.id=2 r.next.next.id=3 r.next.next.next=... r.next.next.prev=... r.next.prev=... r.prev.id=3 "
               "r.prev.next=... r.prev.prev.id=2 r.prev.prev.next=... r.prev.prev.prev=...\n";
    }

    // The ring in a container, written by go_text and json_any: a holder of
    // a vector of the ring's records, a copy of the first among them
    struct rhold {
        vector<ring> rings;
    };

    // N3a: two groups of one key at one level whose leaves differ between
    // the hook's scan and the handler's copy (the first group's omit_empty
    // flag there only at its getter's first call); the hook masks a flag by
    // its value, secret2, which the second group holds
    inline int dflag_calls = 0;   // plain data of the test
    struct dfirst {
        int32_t tag = 0;
    };
    struct dsecond {
        int32_t tag = 0;
    };
    mapper_view<dfirst> dfirst_view() {
        return mapper_view<dfirst>({
            {"tag", &dfirst::tag},
            {"flag", [](const dfirst&) { return ++dflag_calls == 1 ? string("x") : string(); }, field_options{.omit_empty = true}},
        });
    }
    mapper_view<dsecond> dsecond_view() {
        return mapper_view<dsecond>({
            {"tag", &dsecond::tag},
            {"flag", [](const dsecond&) { return string("secret2"); }},
        });
    }
    decision<slog::attr> mask_secret(const slog::attr_path&, const slog::attr& a) {
        if (a.key() == "flag" && std_of(a.value().text()) == "secret2") {
            return decision<slog::attr>::replace(slog::attr(string("flag"), string("***")));
        }
        return decision<slog::attr>::allow();
    }

    // N3b: an omit_empty card empty at the hook's scan and set after it
    inline int late_calls = 0;   // plain data of the test
    struct late {
        int32_t tag = 0;
    };
    mapper_view<late> late_view() {
        return mapper_view<late>({
            {"tag", &late::tag},
            {"card", [](const late&) { return ++late_calls == 1 ? string() : string("secret"); }, field_options{.omit_empty = true}},
        });
    }

    // N2: a record of a number and a vector of numbers, nothing of the
    // outer value
    struct prec {
        int32_t n = 0;
        vector<int32_t> list;
    };
}

// N1: a ring of records whose links are getters returning references,
// logged as a group: the place a getter returns is tested against the way
// down before the walk copies it, so the base's lines are written and the
// getters are called a bounded number of times (round 1's copy saw no cycle:
// 130 calls and 64 levels with one link, past the budget with two)
TEST(SlogKeptPlaces, ARingOfReferenceGettersAsAGroup) {
    for (int links : {1, 2}) {
        for (bool json : {false, true}) {
            const ring_outcome o = log_ring(json, [&](slog::logger& lg, ring (&r)[3]) {
                lg.info("m", "r", slog::value(r[0], ring_view(links)));
            });
            EXPECT_FALSE(o.threw) << links << " " << form(json);
            EXPECT_LT(o.calls, 100) << links << " " << form(json);
            EXPECT_EQ(without_time(o.out, json), ring_line(json, links)) << links;
        }
    }
}

// N1 in go_text and json_any (a base defect too: their walks put only a
// pointer's object on the way): the ring's records in a vector, written as
// the value of kind any; a cycle is "..." in text and the cycle's error for
// the whole value in JSON
TEST(SlogKeptPlaces, ARingOfReferenceGettersInAContainer) {
    for (int links : {1, 2}) {
        for (bool json : {false, true}) {
            const ring_outcome o = log_ring(json, [&](slog::logger& lg, ring (&r)[3]) {
                const auto view = mapper_view<rhold>({{"rings", &rhold::rings, ring_view(links)}});
                rhold h;
                h.rings.push_back(r[0]);
                lg.info("m", "h", slog::value(h, view));
            });
            EXPECT_FALSE(o.threw) << links << " " << form(json);
            EXPECT_LT(o.calls, 100) << links << " " << form(json);
            EXPECT_TRUE(whole_line(o.out, json)) << o.out;
            if (json) {
                EXPECT_NE(o.out.find(std::string("\"h\":{\"rings\":") + JsonCycle + "}"), std::string::npos) << o.out;
            } else if (links == 1) {
                // the copy of record 1 in the vector, then 2, 3 and 1 by the getters, 2 again the cycle
                EXPECT_NE(o.out.find("h.rings=\"[{id:1 next:{id:2 next:{id:3 next:{id:1 next:...}}}}]\""), std::string::npos) << o.out;
            }
        }
    }
}

// N2: a log call the program's code makes inside a kept walk, after it
// emptied the optional the outer walk stands in: the inner line's values
// are its own, never the error's text (round 1: r.list was the error's text)
TEST(SlogKeptPlaces, ANestedLogAfterAnEmptiedOptional) {
    static io::buffer* inner_out = nullptr;
    static bool inner_json = false;
    auto lview = mapper_view<lrec>({{"n", &lrec::n}, {"list", &lrec::list, el_view()}});
    auto view = mapper_view<lbag>({
        {"tag",
         [](const lbag& b) {
             st.parent = const_cast<lbag*>(&b);
             return b.tag;
         }},
        {"one", &lbag::one, lview},
    });
    for (bool json : {false, true}) {
        std::string inner;
        const auto o = run(json, [&](slog::logger& lg) {
            io::buffer out;
            inner_out = &out;
            inner_json = json;
            lbag b;
            b.tag = 1;
            b.one = lrec{};
            for (int32_t k = 0; k < 4; ++k) {
                b.one->list.push_back(el(k, k + 100));
            }
            st = state_t{&b,
                         [] {
                             static_cast<lbag*>(st.parent)->one.reset();
                             slog::logger in(slog::options{.out = *inner_out, .level = slog::level(-100), .json = inner_json, .utc = true});
                             prec p;
                             p.n = 4;
                             p.list.push_back(1);
                             p.list.push_back(2);
                             in.info("inner", "r", slog::value(p, mapper_view<prec>({{"n", &prec::n}, {"list", &prec::list}})));
                         },
                         true, 2, 0};
            lg.info("m", "pre", 11, "b", slog::value(b, view), "post", 22);
            inner = slog_test::text_of(out);
            inner_out = nullptr;
        });
        EXPECT_EQ(o.fired, 1) << form(json);
        EXPECT_EQ(o.seen_dead, 0) << form(json);
        EXPECT_TRUE(says_changed(o, json)) << o.out;   // the outer line says its own change
        EXPECT_EQ(without_time(inner, json), json ? std::string("{\"level\":\"INFO\",\"msg\":\"inner\",\"r\":{\"n\":4,\"list\":[1,2]}}\n")
                                                  : std::string("level=INFO msg=inner r.n=4 r.list=\"[1 2]\"\n"));
    }
}

// N2 for an inner record kept at an optional of its own (its walk looks at
// the thread's chain): the outer optional emptied first, the inner record
// written whole
TEST(SlogKeptPlaces, ANestedLogOfAnOptionalsRecordAfterAnEmptiedOptional) {
    static io::buffer* inner_out = nullptr;
    static const mapper_view<lbag>* inner_view = nullptr;
    auto lview = mapper_view<lrec>({{"n", &lrec::n}, {"list", &lrec::list, el_view()}});
    auto view = mapper_view<lbag>({
        {"tag",
         [](const lbag& b) {
             st.parent = const_cast<lbag*>(&b);
             return b.tag;
         }},
        {"one", &lbag::one, lview},
    });
    for (bool json : {false, true}) {
        std::string inner;
        const auto o = run(json, [&](slog::logger& lg) {
            io::buffer out;
            inner_out = &out;
            inner_view = &view;
            lbag b;
            b.tag = 1;
            b.one = lrec{};
            for (int32_t k = 0; k < 4; ++k) {
                b.one->list.push_back(el(k, k + 100));
            }
            st = state_t{&b,
                         [] {
                             static_cast<lbag*>(st.parent)->one.reset();
                             slog::logger in(slog::options{.out = *inner_out, .level = slog::level(-100), .utc = true});
                             lbag nb;
                             nb.tag = 9;
                             nb.one = lrec{};
                             nb.one->n = 4;
                             in.info("inner", "b", slog::value(nb, *inner_view));
                         },
                         true, 2, 0};
            lg.info("m", "pre", 11, "b", slog::value(b, view), "post", 22);
            inner = slog_test::text_of(out);
            inner_out = nullptr;
            inner_view = nullptr;
        });
        EXPECT_EQ(o.fired, 1) << form(json);
        EXPECT_EQ(o.seen_dead, 0) << form(json);
        EXPECT_TRUE(says_changed(o, json)) << o.out;
        EXPECT_TRUE(whole_line(inner, false)) << inner;
        EXPECT_NE(inner.find("msg=inner b.tag=9 b.one.n=4 b.one.list="), std::string::npos) << inner;
        EXPECT_EQ(inner.find(Changed), std::string::npos) << inner;
    }
}

// N3a: two groups of one key at one level take each their own decision (the
// record, whose getters are the program's code, copied before the hook's
// scan, so that the scan and the copy are one reading); with distinct keys
// the same
TEST(SlogKeptPlaces, TwoGroupsOfOneKeyTakeEachTheirOwnDecision) {
    for (bool dup : {true, false}) {
        got = got_t{};
        dflag_calls = 0;
        off_frame([&] {
            dfirst f;
            f.tag = 1;
            dsecond s;
            s.tag = 2;
            slog::options o{.handler = slog::handler(catcher{}), .level = slog::level(-100)};
            o.replace_attr = &mask_secret;
            slog::logger lg(o);
            lg.info("m", "g", slog::value(f, dfirst_view()), dup ? "g" : "h", slog::value(s, dsecond_view()), "post", 1);
        });
        EXPECT_GE(dflag_calls, 1) << dup;   // the copy's reading, which the scan reads too
        EXPECT_EQ(got.attrs.find("secret2"), std::string::npos) << dup << ": " << got.attrs;
        EXPECT_NE(got.attrs.find(dup ? "g=[tag=2 flag=***] " : "h=[tag=2 flag=***] "), std::string::npos) << dup << ": " << got.attrs;
    }
}

// N3b: with a hook set and a value whose reading runs the program's code,
// the handler gets what the scan read (the copy): a card empty at the scan
// and set after it never reaches the handler unseen by the hook
TEST(SlogKeptPlaces, ALeafTheScanOmittedNeverReachesTheHandlerUnseen) {
    got = got_t{};
    late_calls = 0;
    off_frame([&] {
        late g;
        g.tag = 1;
        slog::options o{.handler = slog::handler(catcher{}), .level = slog::level(-100)};
        o.replace_attr = &mask_card;
        slog::logger lg(o);
        lg.info("m", "g", slog::value(g, late_view()), "post", 1);
    });
    EXPECT_EQ(got.attrs.find("secret"), std::string::npos) << got.attrs;
    EXPECT_NE(got.attrs.find("post=1 "), std::string::npos) << got.attrs;
}

// N3b's copy where it is needed alone, decided by what the scan and core
// call (RULES 14, pitfall 35): with a hook, a record whose value runs none of
// the program's code — numbers, strings, fixed arrays of them and records of
// such fields, each read by its place, and the library's vector of them,
// which core marks as iterating by its own (own_iteration; DESIGN 1544) — is
// scanned where it lies and handed on as it is; a value whose reading runs
// the program's code is copied first, one row each: a getter (and its
// returned value's destructor), a value form, a type's own empty() asked by
// omit_empty, a map's key with to_text, a program's own range (its begin(),
// size(), iterator), a type's to_text
namespace slog_kept {
    struct hflat {
        int32_t n = 0;
        string s;
    };
    struct hnest {
        int32_t n = 0;
        std::array<int32_t, 2> a{};
        hflat inner;
    };
    struct hdesc {
        int32_t n = 0;
        string s;

        void describe(field_list& f) {
            f.add("n", n);
            f.add("s", s);
        }
    };
    struct hform {
        int32_t v = 0;
    };
    struct hempty {
        int32_t v = 0;

        bool empty() const {
            return v == 0;
        }
        void describe(field_list& f) {
            f.add("v", v);
        }
    };
    struct hkey {
        int32_t v = 0;

        string to_text() const {
            return string(std::to_string(v));
        }
        static optional<hkey> from_text(const string& s) {
            return hkey{int32_t(std::stoi(std::string(s.as_string_view())))};
        }
        friend bool operator==(const hkey&, const hkey&) = default;
        friend bool operator<(const hkey& a, const hkey& b) {
            return a.v < b.v;
        }
    };
    struct htxt {
        int32_t v = 0;

        string to_text() const {
            return string(std::to_string(v));
        }
        static optional<htxt> from_text(const string& s) {
            return htxt{int32_t(std::stoi(std::string(s.as_string_view())))};
        }
    };
    // The program's own range of numbers
    struct hrange {
        using value_type = int32_t;
        std::array<int32_t, 4> a{};
        size_t n = 0;

        const int32_t* begin() const {
            return a.data();
        }
        const int32_t* end() const {
            return a.data() + n;
        }
        int32_t* begin() {
            return a.data();
        }
        int32_t* end() {
            return a.data() + n;
        }
        void push_back(int32_t v) {
            a[n++] = v;
        }
        void clear() {
            n = 0;
        }
    };
    struct hbag {
        int32_t n = 3;
        hflat flat{4, string("x")};
        hform form{5};
        hempty e{6};
        sorted_map<hkey, int32_t> keyed;
        hrange range;
        vector<int32_t> list;
        htxt text;
    };

    decision<slog::attr> allow_all(const slog::attr_path&, const slog::attr&) {
        return decision<slog::attr>::allow();
    }

    // The copies the handler's call made for the record log writes under an
    // allowing hook
    template<class Log>
    uint64_t copies_of(Log&& log) {
        uint64_t n = 0;
        off_frame([&] {
            got = got_t{};
            slog::options o{.handler = slog::handler(catcher{}), .level = slog::level(-100)};
            o.replace_attr = &allow_all;
            slog::logger lg(o);
            const uint64_t c0 = slog::detail::rules_copies.load();
            log(lg);
            n = slog::detail::rules_copies.load() - c0;
        });
        return n;
    }
}

TEST(SlogKeptPlaces, AHookCopiesFirstOnlyARecordWhoseReadingRunsTheProgramsCode) {
    const auto flat_view = mapper_view<hflat>({{"n", &hflat::n}, {"s", &hflat::s}});
    // scanned where it lies
    EXPECT_EQ(copies_of([&](slog::logger& lg) { lg.info("m", "x", slog::value(hflat{1, string("a")}, flat_view)); }), 0u) << "fields by place";
    EXPECT_EQ(copies_of([&](slog::logger& lg) {
                  hnest x;
                  x.a = {1, 2};
                  lg.info("m", "x", slog::value(x, mapper_view<hnest>({{"n", &hnest::n}, {"a", &hnest::a}, {"inner", &hnest::inner, flat_view}})));
              }),
              0u)
        << "a fixed array and a record of plain fields";
    EXPECT_EQ(copies_of([&](slog::logger& lg) { lg.info("m", "x", hdesc{1, string("a")}); }), 0u) << "described once";
    // copied first
    auto bag = [&](const mapper_view<hbag>& view) {
        return copies_of([&](slog::logger& lg) {
            hbag b;
            b.keyed[hkey{1}] = 2;
            b.range.push_back(7);
            b.list.push_back(8);
            lg.info("m", "x", slog::value(b, view));
        });
    };
    EXPECT_EQ(bag(mapper_view<hbag>({{"n", &hbag::n}, {"s", [](const hbag&) { return string("got"); }}})), 1u) << "a getter";
    EXPECT_EQ(bag(mapper_view<hbag>({{"n", &hbag::n}, {"form", &hbag::form, mapper_view<hform>([](const hform& f) { return f.v; })}})), 1u)
        << "a value form";
    EXPECT_EQ(bag(mapper_view<hbag>({{"n", &hbag::n}, {"e", &hbag::e, field_options{.omit_empty = true}}})), 1u) << "a type's own empty()";
    EXPECT_EQ(bag(mapper_view<hbag>({{"n", &hbag::n}, {"keyed", &hbag::keyed}})), 1u) << "a map's key with to_text";
    EXPECT_EQ(bag(mapper_view<hbag>({{"n", &hbag::n}, {"range", &hbag::range}})), 1u) << "a program's own range";
    EXPECT_EQ(bag(mapper_view<hbag>({{"n", &hbag::n}, {"text", &hbag::text}})), 1u) << "a type's to_text";
    // core's marks (DESIGN 1511, 1544): the library's vector of plain
    // elements iterates by its own (own_iteration), scanned where it lies
    EXPECT_EQ(bag(mapper_view<hbag>({{"n", &hbag::n}, {"list", &hbag::list}})), 0u) << "a vector of the library's, its own iteration";
    EXPECT_NE(got.attrs.find("x="), std::string::npos) << got.attrs;
}

// N5 (the re-review of round 2) read an enum's emptiness as the program's
// code: core compared it with T{} by ==, which found an operator== the
// program declares for its enum, so a record with an omit_empty enum was
// copied first, lest a field that operator== writes while the value is read
// reach the handler unseen by the hook. Core reads an enum's underlying
// value now and calls no operator of the program there (omit_empty's page,
// DESIGN 1650 #64), and slog marks the test plain: the record itself, a
// fixed array of such records and a record whose enum omit_empty does not
// ask are scanned where they lie (no copy), the operator, which would write
// the card, never called, the card never "secret". The count of calls
// guards the mark: it holds only while core calls no operator there
namespace slog_kept {
    enum class henum : int32_t { a = 0, b = 1 };
    struct herec {
        string card;
        henum e = henum::a;

        void describe(field_list& f) {
            f.add("card", card).omit_empty();
            f.add("e", e).omit_empty();
        }
    };
    struct hkeep {
        string card;
        henum e = henum::a;

        void describe(field_list& f) {
            f.add("card", card).omit_empty();
            f.add("e", e);
        }
    };
    struct harr {
        std::array<herec, 1> items{};

        void describe(field_list& f) {
            f.add("items", items);
        }
    };
    string* henum_card = nullptr;   // the field the program's operator== writes, on the test's frame
    int henum_calls = 0;

    bool operator==(henum x, henum y) {
        if (++henum_calls == 1 && henum_card) {
            *henum_card = string("secret");
        }
        return int32_t(x) == int32_t(y);
    }

    // The copies of one log call of v under mask_card, the program's
    // operator== calls
    struct EnumRun {
        uint64_t copies = 0;
        int calls = 0;
    };
    template<class T>
    EnumRun enum_run(T& v, string& card) {
        EnumRun run;
        got = got_t{};
        slog::options o{.handler = slog::handler(catcher{}), .level = slog::level(-100)};
        o.replace_attr = &mask_card;
        slog::logger lg(o);
        henum_card = &card;
        henum_calls = 0;
        const uint64_t c0 = slog::detail::rules_copies.load();
        lg.info("m", "r", v, "post", 1);
        run.copies = slog::detail::rules_copies.load() - c0;
        run.calls = henum_calls;
        henum_card = nullptr;
        return run;
    }
}

TEST(SlogKeptPlaces, AnEnumsOwnEqualityIsNeverAskedByOmitEmpty) {
    EnumRun one, set, many, kept;
    std::string one_attrs, set_attrs, many_attrs, kept_attrs;
    off_frame([&] {
        herec r;
        one = enum_run(r, r.card);
        one_attrs = got.attrs;
        herec b;
        b.e = henum::b;
        set = enum_run(b, b.card);
        set_attrs = got.attrs;
        harr a;
        many = enum_run(a, a.items[0].card);
        many_attrs = got.attrs;
        hkeep k;
        kept = enum_run(k, k.card);
        kept_attrs = got.attrs;
    });
    for (const EnumRun* x : {&one, &set, &many, &kept}) {
        EXPECT_EQ(x->calls, 0) << "the program's operator== asked";
        EXPECT_EQ(x->copies, 0u) << "a record scanned where it lies";
    }
    for (const std::string* t : {&one_attrs, &set_attrs, &many_attrs, &kept_attrs}) {
        EXPECT_EQ(t->find("secret"), std::string::npos) << *t;
        EXPECT_NE(t->find("post=1"), std::string::npos) << *t;
    }
    EXPECT_EQ(one_attrs.find("e="), std::string::npos) << "an enum of value 0 left out: " << one_attrs;
    EXPECT_NE(set_attrs.find("e=1"), std::string::npos) << set_attrs;
    EXPECT_EQ(many_attrs.find("e="), std::string::npos) << many_attrs;
    EXPECT_NE(kept_attrs.find("e=0"), std::string::npos) << "not omit_empty: written: " << kept_attrs;
}

#if defined(NDEBUG)
constexpr size_t DeepStack = 128 * 1024;
#else
constexpr size_t DeepStack = 4 * 128 * 1024;   // a build with assertions keeps every local in a slot of its own
#endif

// N1 at depth: a chain of a hundred records linked by getters returning
// references (the last one's link itself), as a group and in a container,
// text and JSON, on a thread of 128 KB (a build with assertions 512 KB, as
// tests/encoding/kept_places.cpp gives it) as on the main thread: the walks
// keep the getter's call on their stack while they write its value
TEST(SlogKeptPlaces, DeepReferenceGettersOnASmallStack) {
    std::vector<ring> chain(100);   // plain data of the test: records of numbers and raw pointers
    for (size_t i = 0; i < chain.size(); ++i) {
        chain[i].id = int32_t(i + 1);
        chain[i].next_p = &chain[i + 1 < chain.size() ? i + 1 : i];
        chain[i].prev_p = &chain[i ? i - 1 : 0];
    }
    auto lines = [&] {
        std::string s;
        io::buffer out;
        const auto view = mapper_view<rhold>({{"rings", &rhold::rings, ring_view(1)}});
        rhold h;
        h.rings.push_back(chain[0]);
        for (bool json : {false, true}) {
            slog::logger lg(slog::options{.out = out, .json = json, .utc = true});
            lg.info("m", "r", slog::value(chain[0], ring_view(1)));
            s += without_time(slog_test::text_of(out), json);
            out.clear();
            lg.info("m", "h", slog::value(h, view));
            s += without_time(slog_test::text_of(out), json);
            out.clear();
        }
        return s;
    };
    ring_calls = 0;
    const std::string main_thread = lines();
    EXPECT_LT(ring_calls, 4000);
    std::string small;
    small_stack::on_stack([&] { small = lines(); }, DeepStack);
    EXPECT_EQ(small, main_thread);
    EXPECT_NE(main_thread.find(".id=64 "), std::string::npos) << main_thread.substr(0, 300);
}
