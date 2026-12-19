//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The places avro's typed walks keep inside the program's value across the
// program's own code (package 1521, DESIGN 1502, 1514): a getter, a type's
// to_text, a describe run object by object and a map key's to_text that
// grow, erase or insert into the container the walk stands in, empty the
// optional it is inside, let go of the pointer that leads to the object it
// writes, or change the record's own members. Each case either throws
// std::logic_error (the open element of a vector, a deque or a fixed array's
// holder moved or was erased, an optional being written emptied) or writes
// what the page says, and no code of the program is ever given a destroyed
// object: a destructor marks its object by a volatile store, and every piece
// of the program's code checks the mark of the object it was given. The
// bytes of the cases that write are those of the same value changed before
// the write; the blocks whose count the program's code changed are read back
// by the library's decoder and by fastavro (the oracle at
// tests/encoding/oracle/avro_oracle.py, run, never read).
#include <sgcl/core/collector.h>
#include <sgcl/core/list.h>
#include <sgcl/core/map.h>
#include <sgcl/core/mapper.h>
#include <sgcl/core/sorted_map.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/avro.h>
#include <sgcl/encoding/json.h>
#include <tests/common/small_stack.h>
#include <tests/common/temp_dir.h>
#include <tests/encoding/moving_range.h>
#include <tests/expected_access.h>
#include <tests/source_root.h>
#include <tests/types.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <ranges>
#include <stdexcept>
#include <string>

namespace avro_kept {
    using namespace sgcl;
    using namespace sgcl::encoding;

    constexpr uint64_t Alive = 0xA11CEull;
    constexpr uint64_t Dead = 0xDEADull;

    // What runs the program's code at the site
    enum class code : uint8_t { getter, to_text, describe, key_text };

    // The state of one case, plain data of the test's own
    struct state_t {
        bool armed = false;
        code kind = code::getter;
        int64_t at = -1;              // the id whose code fires; -1: the first in [lo, hi]
        int64_t lo = 0;
        int64_t hi = 0;
        void (*act)() = nullptr;      // the change the code makes
        bool fired = false;
        int64_t fired_id = 0;
        int seen_dead = 0;            // the program's code given a destroyed object
        int victims_at_fire = -1;     // the pointer chain: victims dead when it fired
    };
    state_t st;
    std::atomic<int> victims_dead{0};

    void check(uint64_t magic) noexcept {
        if (magic != Alive) {
            ++st.seen_dead;
        }
    }

    void fire(code k, int64_t id) {
        if (!st.armed || k != st.kind) {
            return;
        }
        if (st.at >= 0 ? id != st.at : (id < st.lo || id > st.hi)) {
            return;
        }
        st.armed = false;
        st.fired = true;
        st.fired_id = id;
        st.act();
        collector::force_collect(true);
        collector::force_collect(true);
    }

    // A text type: its to_text, the program's code, takes its text first
    // and then fires
    struct tag {
        int64_t id = 0;
        uint64_t magic = Alive;

        tag() = default;
        explicit tag(int64_t i) noexcept
        : id(i) {
        }
        tag(const tag&) = default;
        tag& operator=(const tag&) = default;
        ~tag() {
            *static_cast<volatile uint64_t*>(&magic) = Dead;
        }

        string to_text() const {
            check(magic);
            const int64_t i = id;
            string s(std::to_string(i));
            fire(code::to_text, i);
            fire(code::key_text, i);
            return s;
        }

        static optional<tag> from_text(const string& s) {
            int64_t v = 0;
            const std::string_view t = s.as_string_view();
            std::from_chars(t.data(), t.data() + t.size(), v);
            return tag(v);
        }

        friend bool operator<(const tag& a, const tag& b) noexcept {
            return a.id < b.id;
        }
        friend bool operator==(const tag& a, const tag& b) noexcept {
            return a.id == b.id;
        }
    };

    // A record with no code of its own but its text's: a fixed array's,
    // an optional's, a map's and a list's element
    struct cell {
        tag t;
        int64_t tail = 0;
        uint64_t magic = Alive;

        cell() = default;
        cell(int64_t i, int64_t tl) noexcept
        : t(i), tail(tl) {
        }
        cell(const cell&) = default;
        cell& operator=(const cell&) = default;
        ~cell() {
            *static_cast<volatile int64_t*>(&tail) = -777;
            *static_cast<volatile uint64_t*>(&magic) = Dead;
        }

        void describe(field_list& f) {
            f.add("t", t);
            f.add("tail", tail);
        }
    };

    // A record described object by object (it has a virtual function): its
    // describe, the program's code, runs on each object before its fields
    // are read, and fires after it listed them
    struct poly {
        int64_t id = 0;
        int64_t tail = 0;
        uint64_t magic = Alive;

        poly() = default;
        poly(int64_t i, int64_t tl) noexcept
        : id(i), tail(tl) {
        }
        poly(const poly&) = default;
        poly& operator=(const poly&) = default;
        virtual ~poly() {
            *static_cast<volatile int64_t*>(&tail) = -777;
            *static_cast<volatile uint64_t*>(&magic) = Dead;
        }

        void describe(field_list& f) {
            check(magic);
            f.add("id", id);
            f.add("tail", tail);
            fire(code::describe, id);
        }
    };

    enum class hue : uint8_t { red, green, blue };

    // The record written through a view: its id by a getter (the program's
    // code), everything else in place
    struct node {
        int64_t id = 0;
        tag t;
        hue en = hue::red;
        std::array<cell, 2> cells;
        sgcl::optional<cell> opt;
        sgcl::optional<tag> ot;
        sgcl::sorted_map<string, cell> m;
        sgcl::map<string, cell> hm;
        sgcl::list<cell> lst;
        sgcl::sorted_map<tag, int64_t> km;
        sgcl::vector<poly> polys;
        sgcl::vector<node> kids;
        sgcl::vector<tracked_ptr<node>> refs;
        tracked_ptr<node> next;
        int64_t tail = 0;
        bool watched = false;
        uint64_t magic = Alive;

        node() = default;
        node(const node&) = default;
        node& operator=(const node&) = default;
        ~node() {
            if (watched) {
                victims_dead.fetch_add(1, std::memory_order_relaxed);
            }
            *static_cast<volatile int64_t*>(&id) = -1;
            *static_cast<volatile int64_t*>(&tail) = -777;
            *static_cast<volatile uint64_t*>(&magic) = Dead;
        }
    };

    mapper_view<node> view() {
        return mapper_view<node>({
            {"id", [](const node& n) {
                 check(n.magic);
                 const int64_t v = n.id;
                 fire(code::getter, v);
                 return v;
             }},
            {"t", &node::t},
            {"en", &node::en},
            {"cells", &node::cells},
            {"opt", &node::opt},
            {"ot", &node::ot},
            {"m", &node::m},
            {"hm", &node::hm},
            {"lst", &node::lst},
            {"km", &node::km},
            {"polys", &node::polys},
            {"kids", &node::kids},
            {"refs", &node::refs},
            {"next", &node::next},
            {"tail", &node::tail},
        });
    }

    const char* const SchemaText = R"({"type":"record","name":"node","fields":[
        {"name":"id","type":"long"},
        {"name":"t","type":"string"},
        {"name":"en","type":{"type":"enum","name":"hue","symbols":["red","green","blue"]}},
        {"name":"cells","type":{"type":"array","items":{"type":"record","name":"cell","fields":[{"name":"t","type":"string"},{"name":"tail","type":"long"}]}}},
        {"name":"opt","type":["null","cell"]},
        {"name":"ot","type":["null","string"]},
        {"name":"m","type":{"type":"map","values":"cell"}},
        {"name":"hm","type":{"type":"map","values":"cell"}},
        {"name":"lst","type":{"type":"array","items":"cell"}},
        {"name":"km","type":{"type":"map","values":"long"}},
        {"name":"polys","type":{"type":"array","items":{"type":"record","name":"poly","fields":[{"name":"id","type":"long"},{"name":"tail","type":"long"}]}}},
        {"name":"kids","type":{"type":"array","items":"node"}},
        {"name":"refs","type":{"type":"array","items":["null","node"]}},
        {"name":"next","type":["null","node"]},
        {"name":"tail","type":"long"}]})";

    avro_schema schema() {
        return value_of(avro_schema::parse(string(SchemaText)));
    }

    // The tree every case starts from: the root (id 1) and eight kids by
    // value (100 to 107), every container of a kid filled, the root's polys
    // and refs; ids of the program's code apart by their ranges
    node kid(int64_t k) {
        node n;
        n.id = 100 + k;
        n.t = tag(100 + k);
        n.en = hue::green;
        n.cells[0] = cell(11000 + k * 10, 1);
        n.cells[1] = cell(11000 + k * 10 + 1, 2);
        n.opt = cell(20000 + k, 3);
        n.m.insert_or_assign(string("a"), cell(30000 + k * 10 + 1, 4));
        n.m.insert_or_assign(string("b"), cell(30000 + k * 10 + 2, 5));
        n.m.insert_or_assign(string("c"), cell(30000 + k * 10 + 3, 6));
        for (int64_t j = 0; j < 4; ++j) {
            n.hm.insert_or_assign(string(std::string(1, char('a' + j))), cell(35000 + k * 10 + j, 7));
        }
        for (int64_t j = 0; j < 3; ++j) {
            n.lst.push_back(cell(37000 + k * 10 + j, 8));
        }
        n.km.insert_or_assign(tag(40000 + k * 10 + 1), 1);
        n.km.insert_or_assign(tag(40000 + k * 10 + 2), 2);
        if (k == 4) {
            node g;
            g.id = 400;
            g.tail = 4000;
            n.kids.push_back(g);
            g.id = 401;
            g.tail = 4001;
            n.kids.push_back(g);
        }
        n.tail = 2000 + k;
        return n;
    }

    void fill(node& root) {
        root.id = 1;
        root.t = tag(1);
        root.en = hue::blue;
        root.cells[0] = cell(10010, 9);
        root.cells[1] = cell(10011, 9);
        root.ot = tag(60001);
        for (int64_t j = 0; j < 4; ++j) {
            root.polys.push_back(poly(50000 + j, 5100 + j));
        }
        for (int64_t k = 0; k < 8; ++k) {
            root.kids.push_back(kid(k));
        }
        for (int64_t j = 0; j < 8; ++j) {
            tracked_ptr<node> r = make_tracked<node>();
            r->id = 300 + j;
            r->tail = 3000 + j;
            root.refs.push_back(r);
        }
        root.tail = 9001;
    }

    // The root the changes act on (a raw place: the test's frame holds it)
    node* g_root = nullptr;
    node* g_chain_parent = nullptr;

    node filler(int64_t id) {
        node n;
        n.id = id;
        return n;
    }

    // The changes
    void grow_kids() {
        for (int k = 0; k < 4096; ++k) {
            g_root->kids.push_back(filler(9));
        }
    }
    void erase_first_kid() {
        g_root->kids.erase(g_root->kids.begin());
    }
    void insert_first_kid() {
        g_root->kids.insert(g_root->kids.begin(), filler(8));
    }
    void grow_polys() {
        for (int k = 0; k < 4096; ++k) {
            g_root->polys.push_back(poly(9, 9));
        }
    }
    void erase_first_poly() {
        g_root->polys.erase(g_root->polys.begin());
    }
    void insert_first_poly() {
        g_root->polys.insert(g_root->polys.begin(), poly(8, 8));
    }
    void assign_kid2_cell1() {
        g_root->kids[2].cells[1] = cell(999, 999);
    }
    void erase_kid1_m_c() {
        g_root->kids[1].m.erase(string("c"));
    }
    void insert_kid1_m_z() {
        g_root->kids[1].m.insert_or_assign(string("z"), cell(39999, 77));
    }
    void erase_kid1_hm_others() {
        sgcl::vector<string> others;
        for (const auto& [k, v] : g_root->kids[1].hm) {
            if (v.t.id != st.fired_id) {
                others.push_back(k);
            }
        }
        for (const string& k : others) {
            g_root->kids[1].hm.erase(k);
        }
    }
    void erase_kid1_lst_third() {
        auto it = g_root->kids[1].lst.begin();
        ++it;
        ++it;
        g_root->kids[1].lst.erase(it);
    }
    void push_kid1_lst() {
        g_root->kids[1].lst.push_back(cell(37999, 88));
    }
    void assign_kid4_tail() {
        g_root->kids[4].tail = 4444;
    }
    void clear_kid4_kids() {
        g_root->kids[4].kids.clear();
    }
    void reset_kid6_opt() {
        g_root->kids[6].opt.reset();
    }
    void reset_root_ot() {
        g_root->ot.reset();
    }
    void push_refs() {
        for (int64_t j = 0; j < 3; ++j) {
            tracked_ptr<node> r = make_tracked<node>();
            r->id = 390 + j;
            g_root->refs.push_back(r);
        }
    }
    void erase_ref5() {
        g_root->refs.erase(g_root->refs.begin() + 5);
    }
    void erase_first_ref() {
        g_root->refs.erase(g_root->refs.begin());
    }
    void cut_chain() {
        g_chain_parent->next.reset();
        collector::force_collect(true);
        st.victims_at_fire = victims_dead.load();
    }

    // One case: what fires where, the change, and whether it throws
    // What a case does: throws, writes the value as the change left it
    // (the bytes of the same value changed before the write), or writes it
    // as it stood (the text a leaf's code took before it changed its holder)
    enum class then : uint8_t { throws, changed, stood };

    // The site the code runs at
    enum class site : uint8_t { vector, fixed, map, list, record, optional, pointers };

    struct one {
        const char* name;         // the case's name in the suite: letters and digits
        site where;
        code kind;
        int64_t at;               // -1: the first in [lo, hi]
        int64_t lo;
        int64_t hi;
        void (*act)();
        then result;
    };

    std::string text_of(const sgcl::vector<std::byte>& b) {
        return std::string(reinterpret_cast<const char*>(b.data()), b.size());
    }

    struct outcome {
        bool threw = false;
        std::string what;          // the logic_error's words
        std::string bytes;         // written, when it did not throw
        std::string expected;      // the value changed before the write, written
        bool fired = false;
        int seen_dead = 0;
    };

    // One case run: the tree made, the code armed, the tree written; then
    // the same tree changed before the write and written, in frames of
    // their own
    SGCL_NOINLINE outcome run(const one& c) {
        outcome o;
        const avro_schema s = schema();
        const mapper_view<node> v = view();
        off_frame([&] {
            node root;
            fill(root);
            g_root = &root;
            st = state_t{};
            st.kind = c.kind;
            st.at = c.at;
            st.lo = c.lo;
            st.hi = c.hi;
            st.act = c.act;
            st.armed = true;
            try {
                o.bytes = text_of(avro::encode(root, s, v));
            } catch (const std::logic_error& e) {
                o.threw = true;
                o.what = e.what();
            }
            st.armed = false;
            o.fired = st.fired;
            o.seen_dead = st.seen_dead;
            g_root = nullptr;
        });
        collector::force_collect(true);
        if (!o.threw) {
            off_frame([&] {
                node root;
                fill(root);
                g_root = &root;
                if (c.result != then::stood) {
                    c.act();
                }
                o.expected = text_of(avro::encode(root, s, v));
                g_root = nullptr;
            });
        }
        return o;
    }

    // One case run and checked
    void check_one(const one& c) {
        outcome o = run(c);
        EXPECT_TRUE(o.fired) << c.name << ": the program's code did not run";
        EXPECT_EQ(o.seen_dead, 0) << c.name << ": the program's code was given a destroyed object";
        if (c.result == then::throws) {
            EXPECT_TRUE(o.threw) << c.name << ": wrote " << o.bytes.size() << " bytes";
            if (o.threw) {
                EXPECT_NE(o.what.find("changed by the program's code while it was written"), std::string::npos) << c.name << ": " << o.what;
            }
        } else {
            EXPECT_FALSE(o.threw) << c.name << ": " << o.what;
            EXPECT_TRUE(o.bytes == o.expected) << c.name << (c.result == then::stood ? ": the bytes differ from the value as it stood" : ": the bytes differ from the value changed before the write");
        }
    }

    // The product: the encoder's sites by what the program's code changes
    // (the open container, the leaf's own holder, the record's own member)
    // and the kinds of code at each (a getter, a to_text, a describe run
    // object by object, a map key's to_text)
    const one Cases[] = {
        // a vector by value (the root's kids, its polys): the open container
        {"VectorGetterGrows", site::vector, code::getter, 100, 0, 0, &grow_kids, then::throws},
        {"VectorGetterErasesTheFirst", site::vector, code::getter, 107, 0, 0, &erase_first_kid, then::throws},
        {"VectorGetterInsertsInFront", site::vector, code::getter, 103, 0, 0, &insert_first_kid, then::throws},
        {"VectorToTextGrows", site::vector, code::to_text, 100, 0, 0, &grow_kids, then::throws},
        {"VectorToTextErasesTheFirst", site::vector, code::to_text, 105, 0, 0, &erase_first_kid, then::throws},
        {"VectorToTextInsertsInFront", site::vector, code::to_text, 102, 0, 0, &insert_first_kid, then::throws},
        {"VectorDescribeGrows", site::vector, code::describe, 50000, 0, 0, &grow_polys, then::throws},
        {"VectorDescribeErasesTheFirst", site::vector, code::describe, 50003, 0, 0, &erase_first_poly, then::throws},
        {"VectorDescribeInsertsInFront", site::vector, code::describe, 50001, 0, 0, &insert_first_poly, then::throws},
        // a fixed array inside a kid: the kids moved under it; its other cell assigned
        {"FixedToTextGrowsTheKids", site::fixed, code::to_text, 11020, 0, 0, &grow_kids, then::throws},
        {"FixedToTextErasesTheFirstKid", site::fixed, code::to_text, 11021, 0, 0, &erase_first_kid, then::throws},
        {"FixedToTextAssignsTheOtherCell", site::fixed, code::to_text, 11020, 0, 0, &assign_kid2_cell1, then::changed},
        // a map inside a kid, written inside its iteration
        {"MapValueToTextGrowsTheKids", site::map, code::to_text, 30012, 0, 0, &grow_kids, then::throws},
        {"MapKeyToTextGrowsTheKids", site::map, code::key_text, 40011, 0, 0, &grow_kids, then::throws},
        {"MapValueToTextErasesAhead", site::map, code::to_text, 30011, 0, 0, &erase_kid1_m_c, then::changed},
        // the map held entry by entry (DESIGN 1558): an entry its value's
        // code added is not given, the block as the map stood
        {"MapValueToTextAddsAhead", site::map, code::to_text, 30011, 0, 0, &insert_kid1_m_z, then::stood},
        {"HashedMapFirstEntryErasesTheOthers", site::map, code::to_text, -1, 35010, 35013, &erase_kid1_hm_others, then::changed},
        // a list inside a kid, written over its held nodes (package 1576;
        // inside its iteration before, which wrote the element added at the
        // end): an element erased ahead passed over, one added not written
        {"ListToTextErasesAhead", site::list, code::to_text, 37010, 0, 0, &erase_kid1_lst_third, then::changed},
        {"ListToTextAddsAtTheEnd", site::list, code::to_text, 37010, 0, 0, &push_kid1_lst, then::stood},
        // the record's own members, no element of them open
        {"RecordGetterAssignsItsTail", site::record, code::getter, 104, 0, 0, &assign_kid4_tail, then::changed},
        {"RecordGetterClearsItsKids", site::record, code::getter, 104, 0, 0, &clear_kid4_kids, then::changed},
        {"RecordGetterGrowsItsKidsBeforeThem", site::record, code::getter, 1, 0, 0, &grow_kids, then::changed},
        // an optional being written; a leaf's own optional
        {"OptionalToTextEmptiesIt", site::optional, code::to_text, 20006, 0, 0, &reset_kid6_opt, then::throws},
        {"OptionalToTextGrowsTheKids", site::optional, code::to_text, 20006, 0, 0, &grow_kids, then::throws},
        {"LeafToTextEmptiesItsOwnOptional", site::optional, code::to_text, 60001, 0, 0, &reset_root_ot, then::stood},
        // a vector of pointers: the target's code changes the vector
        {"PointersGetterAppends", site::pointers, code::getter, 300, 0, 0, &push_refs, then::throws},
        {"PointersGetterErasesAhead", site::pointers, code::getter, 302, 0, 0, &erase_ref5, then::throws},
        {"PointersGetterErasesTheFirst", site::pointers, code::getter, 305, 0, 0, &erase_first_ref, then::throws},
    };

    // ---- the oracle

    namespace fs = std::filesystem;

    std::string python() {
        const char* home = std::getenv("HOME");
        std::string p = home ? std::string(home) + "/Programming/oracles/venv-g14/bin/python3" : std::string();
        return !p.empty() && fs::exists(p) ? p : std::string();
    }

    std::string hex_of(const std::string& bytes) {
        std::string hex;
        char b[3];
        for (unsigned char x : bytes) {
            std::snprintf(b, sizeof b, "%02x", unsigned(x));
            hex += b;
        }
        return hex;
    }

    // The bytes read by fastavro and written again by it, hex (the oracle's
    // "again": its JSON writer recurses without end over the recursive
    // schema, its binary reader and writer do not)
    std::string fastavro_again(const std::string& bytes) {
        sgcl_test::TempDir dir("avro_kept");
        const fs::path sp = dir.path() / "s.json";
        const fs::path hp = dir.path() / "d.hex";
        std::ofstream(sp, std::ios::binary) << SchemaText;
        std::ofstream(hp, std::ios::binary) << hex_of(bytes);
        std::string cmd = "'" + python() + "' -I '" + std::string(source_root_text()) + "/tests/encoding/oracle/avro_oracle.py' again '" + sp.string() + "' '" + hp.string() + "' 2>&1";
        std::string out;
        if (FILE* f = ::popen(cmd.c_str(), "r")) {
            char buf[4096];
            size_t k;
            while ((k = std::fread(buf, 1, sizeof buf, f)) > 0) {
                out.append(buf, k);
            }
            ::pclose(f);
        }
        while (!out.empty() && (out.back() == '\n' || out.back() == '\r')) {
            out.pop_back();
        }
        return out;
    }

    // The JSON of the bytes by the library's decoder, "refused: ..." when it refuses
    std::string ours(const std::string& bytes) {
        sgcl::vector<std::byte> b(reinterpret_cast<const std::byte*>(bytes.data()), reinterpret_cast<const std::byte*>(bytes.data()) + bytes.size());
        auto j = avro::decode_json(b, schema());
        return j ? std::string(j->to_string().as_string_view()) : "refused: " + std::string(j.error().message().as_string_view());
    }
}

using namespace avro_kept;

// Each case of the product: the program's code at its site changes what the
// walk stands in, and the encoding throws std::logic_error (the open element
// of a vector, a deque or a fixed array's holder moved, erased or shifted, an
// optional being written emptied) or writes what the page says, the program's
// code never given a destroyed object
class AvroKeptPlacesCase : public ::testing::TestWithParam<one> {};

TEST_P(AvroKeptPlacesCase, ThrowsOrWritesWhatThePageSays) {
    check_one(GetParam());
}

INSTANTIATE_TEST_SUITE_P(Product, AvroKeptPlacesCase, ::testing::ValuesIn(Cases), [](const ::testing::TestParamInfo<one>& i) { return std::string(i.param.name); });

// The product's size: 28 cases of the encoder's sites by the change and the
// kind of code (the pointer chain, held, below)
TEST(AvroKeptPlaces, TheProductsSize) {
    int per[7] = {};
    int throws = 0;
    for (const one& c : Cases) {
        ++per[int(c.where)];
        throws += c.result == then::throws;
    }
    EXPECT_EQ(std::size(Cases), 28u);
    EXPECT_EQ(per[int(site::vector)], 9);
    EXPECT_EQ(per[int(site::fixed)], 3);
    EXPECT_EQ(per[int(site::map)], 5);
    EXPECT_EQ(per[int(site::list)], 2);
    EXPECT_EQ(per[int(site::record)], 3);
    EXPECT_EQ(per[int(site::optional)], 3);
    EXPECT_EQ(per[int(site::pointers)], 3);
    EXPECT_EQ(throws, 18);
}

// An object a pointer leads to is held while its fields are written: a
// chain of 64 under the root, the getter of link 1056 lets go of the
// pointer that leads to link 1052 (its fields still owed) and collects; the
// link is alive then, the bytes are those of the chain as it stood, and it
// dies once the write ended
TEST(AvroKeptPlaces, AnObjectAPointerLeadsToIsHeld) {
    const avro_schema s = schema();
    const mapper_view<node> v = view();
    std::string unchanged;
    std::string written;
    bool fired = false;
    int at_fire = -1;
    int before = 0;
    off_frame([&] {
        node root;
        root.id = 1;
        tracked_ptr<node> head;
        for (int64_t i = 64; i-- > 0;) {
            tracked_ptr<node> l = make_tracked<node>();
            l->id = 1000 + i;
            l->tail = 5000 + i;
            l->watched = i == 52;
            l->next = head;
            head = l;
            if (i == 51) {
                g_chain_parent = l.get();
            }
        }
        root.next = head;
        head = nullptr;
        collector::clear_stack();
        unchanged = text_of(avro::encode(root, s, v));
        before = victims_dead.load();
        st = state_t{};
        st.kind = code::getter;
        st.at = 1056;
        st.act = &cut_chain;
        st.armed = true;
        written = text_of(avro::encode(root, s, v));
        st.armed = false;
        fired = st.fired;
        at_fire = st.victims_at_fire - before;
        EXPECT_EQ(st.seen_dead, 0);
        g_chain_parent = nullptr;
    });
    // the walk's dead frames cleared whole first: without optimisation the
    // 64 levels go some 66 KB deep, below the reach of settle_heap's
    // clearing (64 KB), and the collection's own frames, laid there, keep
    // the walk's words of link 1052 (seen at 64.5 KB below the test's
    // frame in a build with assertions)
    collector::clear_stack(SIZE_MAX);
    settle_heap();
    EXPECT_TRUE(fired);
    EXPECT_EQ(at_fire, 0) << "the link whose fields were owed died while it was written";
    EXPECT_TRUE(written == unchanged);
    EXPECT_EQ(victims_dead.load() - before, 1);
}

// Every case of the product that writes (10) is read by the library's
// decoder, to the value changed before the write (or as it stood), and by
// fastavro, which writes it again to the same bytes: the blocks whose count
// the program's code changed among them (a list's item erased ahead, a
// map's entry erased ahead, a hashed map's others erased; an entry added to
// a map is not given, DESIGN 1558, nor an item added to a list, package
// 1576)
TEST(AvroKeptPlaces, WrittenCasesReadByTheOracle) {
    if (python().empty()) {
        GTEST_SKIP() << "no ~/Programming/oracles/venv-g14 (fastavro)";
    }
    int read = 0;
    for (const one& c : Cases) {
        if (c.result == then::throws) {
            continue;
        }
        ++read;
        outcome o = run(c);
        ASSERT_FALSE(o.threw) << c.name << ": " << o.what;
        const std::string mine = ours(o.bytes);
        EXPECT_EQ(mine.rfind("refused", 0), std::string::npos) << c.name << ": " << mine;
        EXPECT_EQ(mine, ours(o.expected)) << c.name;
        const std::string theirs = fastavro_again(o.bytes);
        EXPECT_EQ(theirs, hex_of(o.bytes)) << c.name << ": fastavro: " << theirs.substr(theirs.size() > 600 ? theirs.size() - 600 : 0);
    }
    EXPECT_EQ(read, 10);
}

namespace avro_kept_reading {
    // The reader's places across the program's setters: a setter of a
    // record being filled that empties the optional holding it, or lets go
    // of the pointer that leads to it, through a place of its holder the
    // program kept (the test's raw place)
    using namespace sgcl;
    using namespace sgcl::encoding;
    using avro_kept::Alive;
    using avro_kept::Dead;

    struct rnode {
        int64_t id = 0;
        int64_t tail = 0;
        bool watched = false;
        uint64_t magic = Alive;

        rnode() = default;
        rnode(const rnode&) = default;
        rnode& operator=(const rnode&) = default;
        ~rnode() {
            if (watched) {
                avro_kept::victims_dead.fetch_add(1, std::memory_order_relaxed);
            }
            *static_cast<volatile uint64_t*>(&magic) = Dead;
        }
    };

    struct rholder {
        int64_t k = 0;
        sgcl::optional<rnode> o;
        tracked_ptr<rnode> p;
    };

    enum class lets_go : uint8_t { optional, pointer };
    lets_go what = lets_go::optional;
    bool armed = false;
    rholder* kept = nullptr;
    int seen_dead = 0;
    int victims_at_fire = -1;

    mapper<rholder> holder_mapper() {
        auto node_mapper = mapper<rnode>({
            {"id",
             [](rnode& n, int64_t v) {
                 if (n.magic != Alive) {
                     ++seen_dead;
                 }
                 n.id = v;
                 n.watched = v == 8;
                 if (!armed || (what == lets_go::optional ? v != 7 : v != 8)) {
                     return;
                 }
                 armed = false;
                 if (what == lets_go::optional) {
                     kept->o.reset();
                 } else {
                     kept->p.reset();
                 }
                 collector::force_collect(true);
                 collector::force_collect(true);
                 victims_at_fire = avro_kept::victims_dead.load();
             },
             [](const rnode& n) { return n.id; }},
            {"tail",
             [](rnode& n, int64_t v) {
                 if (n.magic != Alive) {
                     ++seen_dead;
                 }
                 n.tail = v;
             },
             [](const rnode& n) { return n.tail; }},
        });
        return mapper<rholder>({
            // the holder's place, kept by the program (the reader fills a
            // value of its own and returns it)
            {"k", [](rholder& h, int64_t v) {
                 kept = &h;
                 h.k = v;
             },
             [](const rholder& h) { return h.k; }},
            {"o", &rholder::o, &rholder::o, node_mapper},
            {"p", &rholder::p, &rholder::p, node_mapper},
        });
    }

    const char* const ReadSchema = R"({"type":"record","name":"rholder","fields":[
        {"name":"k","type":"long"},
        {"name":"o","type":["null",{"type":"record","name":"rnode","fields":[{"name":"id","type":"long"},{"name":"tail","type":"long"}]}]},
        {"name":"p","type":["null","rnode"]}]})";
}

namespace avro_kept_reading {
    struct read_outcome {
        bool threw = false;
        std::string what;
        bool ok = false;
        bool p_null = false;
        int at_fire = -1;      // records whose fields were owed dead when the setter collected
        int dead_after = -1;
    };

    // One reading with the setter armed, in a frame of its own
    SGCL_NOINLINE read_outcome read_with(lets_go w) {
        const avro_schema s = value_of(avro_schema::parse(string(ReadSchema)));
        const auto datum = json::parse(string(R"({"k":0,"o":{"rnode":{"id":7,"tail":9}},"p":{"rnode":{"id":8,"tail":10}}})"));
        const auto bytes = avro::encode_json(value_of(datum), s);
        const mapper<rholder> m = holder_mapper();
        read_outcome o;
        int before = 0;
        off_frame([&] {
            kept = nullptr;
            what = w;
            seen_dead = 0;
            victims_at_fire = -1;
            before = avro_kept::victims_dead.load();
            armed = true;
            try {
                auto r = avro::decode<rholder>(value_of(bytes), s, m);
                o.ok = r.has_value();
                o.p_null = r && !r->p;
            } catch (const std::logic_error& e) {
                o.threw = true;
                o.what = e.what();
            }
            armed = false;
            kept = nullptr;
        });
        settle_heap();
        o.at_fire = victims_at_fire < 0 ? -1 : victims_at_fire - before;
        o.dead_after = avro_kept::victims_dead.load() - before;
        return o;
    }
}

// The reader's record being filled in an optional: its id's setter empties
// that optional through the holder's place the program kept; the reading
// throws (DESIGN 1514) and the later setter (its tail's) is never given the
// destroyed record
TEST(AvroKeptPlaces, TheReaderRefusesAnOptionalItsSetterEmptied) {
    using namespace avro_kept_reading;
    read_outcome o = read_with(lets_go::optional);
    EXPECT_EQ(seen_dead, 0) << "a setter was given a destroyed record";
    EXPECT_TRUE(o.threw);
    EXPECT_NE(o.what.find("changed by the program's code while it was read"), std::string::npos) << o.what;
}

// The reader's new object a pointer is set to: its id's setter lets go of
// that pointer and collects; the object is held until its fields are read
// (alive when the setter collected, no later setter given it destroyed), the
// pointer null in the value read, the object dead once the reading ended
TEST(AvroKeptPlaces, TheReaderHoldsAnObjectItsSetterLetsGoOf) {
    using namespace avro_kept_reading;
    read_outcome o = read_with(lets_go::pointer);
    EXPECT_EQ(seen_dead, 0) << "a setter was given a destroyed record";
    EXPECT_FALSE(o.threw) << o.what;
    EXPECT_TRUE(o.ok);
    EXPECT_TRUE(o.p_null);
    EXPECT_EQ(o.at_fire, 0) << "the record whose fields were owed died while it was read";
    EXPECT_EQ(o.dead_after, 1);
}

// Values nobody changes keep their bytes: 400 trees of every kind the
// walks handle (no hashed map, whose order is the process's), each read
// back by the json walk and written again by it to the same bytes; the
// digest of all their bytes printed, for the differential against the base
TEST(AvroKeptPlaces, UnchangedValuesKeepTheirBytes) {
    const avro_schema s = schema();
    const mapper_view<node> v = view();
    uint64_t digest = 0xcbf29ce484222325ull;
    size_t total = 0;
    uint64_t r = 0x9E3779B97F4A7C15ull;
    auto next = [&r](uint64_t n) {
        r ^= r << 13;
        r ^= r >> 7;
        r ^= r << 17;
        return n ? r % n : 0;
    };
    for (int round = 0; round < 400; ++round) {
        std::string bytes;
        off_frame([&] {
            node root;
            root.id = int64_t(next(1000000));
            root.t = tag(int64_t(next(100)));
            root.en = hue(next(3));
            root.cells[0] = cell(int64_t(next(50)), int64_t(next(9)));
            if (next(2)) {
                root.opt = cell(int64_t(next(50)), -int64_t(next(70000)));
            }
            if (next(2)) {
                root.ot = tag(int64_t(next(7)));
            }
            for (uint64_t j = next(5); j-- > 0;) {
                root.m.insert_or_assign(string(std::to_string(next(40))), cell(int64_t(j), int64_t(next(300))));
            }
            for (uint64_t j = next(4); j-- > 0;) {
                root.lst.push_back(cell(int64_t(next(9)), int64_t(j)));
            }
            for (uint64_t j = next(4); j-- > 0;) {
                root.km.insert_or_assign(tag(int64_t(next(1000))), int64_t(next(1u << 30)));
            }
            for (uint64_t j = next(4); j-- > 0;) {
                root.polys.push_back(poly(int64_t(next(99)), int64_t(j)));
            }
            for (uint64_t k = next(6); k-- > 0;) {
                node n = kid(int64_t(next(8)));
                n.hm = sgcl::map<string, cell>();
                n.kids.clear();
                root.kids.push_back(n);
            }
            for (uint64_t j = next(4); j-- > 0;) {
                tracked_ptr<node> p = next(4) ? make_tracked<node>() : tracked_ptr<node>();
                if (p) {
                    p->id = int64_t(next(77));
                }
                root.refs.push_back(p);
            }
            tracked_ptr<node>* at = &root.next;
            for (uint64_t d = next(20); d-- > 0;) {
                *at = make_tracked<node>();
                (*at)->id = int64_t(d);
                (*at)->tail = int64_t(next(1u << 20));
                at = &(*at)->next;
            }
            root.tail = int64_t(next(uint64_t(1) << 40)) - (int64_t(1) << 39);
            bytes = text_of(avro::encode(root, s, v));
        });
        sgcl::vector<std::byte> b(reinterpret_cast<const std::byte*>(bytes.data()), reinterpret_cast<const std::byte*>(bytes.data()) + bytes.size());
        auto j = avro::decode_json(b, s);
        ASSERT_TRUE(j) << round << ": " << j.error().message();
        auto again = avro::encode_json(*j, s);
        ASSERT_TRUE(again) << round;
        EXPECT_TRUE(*again == b) << round;
        for (unsigned char c : bytes) {
            digest = (digest ^ c) * 0x100000001b3ull;
        }
        total += bytes.size();
    }
    std::printf("AVRO-BYTES digest %016llx bytes %zu\n", static_cast<unsigned long long>(digest), total);
}

namespace avro_kept_stack {
    // The stack the typed walks take at their limit, on the small thread
    // (128 KB in Release, four times that otherwise): the region below the
    // caller's frame painted, the bytes a walk wrote counted (the figures of
    // avro/README.md's How it works)
    using namespace sgcl;
    using namespace sgcl::encoding;

#if defined(NDEBUG)
    constexpr size_t Small = 128 * 1024;
#else
    constexpr size_t Small = 4 * 128 * 1024;
#endif
    constexpr size_t Painted = Small - 28 * 1024;

    SGCL_NOINLINE uintptr_t paint() {
        auto* b = static_cast<volatile unsigned char*>(__builtin_alloca(Painted));
        for (size_t i = 0; i < Painted; ++i) {
            b[i] = 0xA5;
        }
        return uintptr_t(b);
    }

#if defined(__has_feature)
#if __has_feature(address_sanitizer)
#define AVRO_KEPT_NO_ASAN __attribute__((no_sanitize("address")))
#endif
#endif
#ifndef AVRO_KEPT_NO_ASAN
#define AVRO_KEPT_NO_ASAN
#endif

    AVRO_KEPT_NO_ASAN size_t untouched(uintptr_t low) {
        const auto* b = reinterpret_cast<const volatile unsigned char*>(low);
        size_t i = 0;
        while (i < Painted && b[i] == 0xA5) {
            ++i;
        }
        return i;
    }

    template<class F>
    SGCL_NOINLINE size_t stack_used(F&& f) {
        volatile char here = 0;
        const uintptr_t low = paint();
        f();
        return size_t(uintptr_t(&here) - (low + untouched(low)));
    }

    struct tree_node {
        sgcl::vector<tree_node> kids;
        void describe(field_list& f) {
            f.add("kids", kids);
        }
    };

    struct list_node {
        tracked_ptr<list_node> next;
        void describe(field_list& f) {
            f.add("next", next);
        }
    };

    struct map_node {
        sgcl::map<string, map_node> m;
        void describe(field_list& f) {
            f.add("m", m);
        }
    };

    sgcl::vector<std::byte> bytes_of(const std::string& hex) {
        sgcl::vector<std::byte> v;
        for (size_t i = 0; i + 1 < hex.size(); i += 2) {
            v.push_back(std::byte(std::stoi(hex.substr(i, 2), nullptr, 16)));
        }
        return v;
    }

    std::string rep(const char* s, int n) {
        std::string o;
        for (int i = 0; i < n; ++i) {
            o += s;
        }
        return o;
    }

    template<class T>
    void measure(const char* name, const char* schema_text, const std::string& hex, int levels) {
        const avro_schema s = value_of(avro_schema::parse(string(schema_text)));
        const sgcl::vector<std::byte> data = bytes_of(hex);
        avro_options unbounded;
        unbounded.max_depth = size_t(1) << 30;
        size_t dec = 0;
        size_t enc = 0;
        bool same = false;
        small_stack::on_stack([&] {
            expected<T, error> r = unexpected<error>(error(errc::syntax, 0, string("not read")));
            dec = stack_used([&] { r = avro::decode<T>(data, s, mapper<T>(), unbounded); });
            ASSERT_TRUE(r) << name << ": " << r.error().message();
            sgcl::vector<std::byte> back;
            enc = stack_used([&] { back = avro::encode(*r, s); });
            same = back == data;
        }, Small);
        EXPECT_TRUE(same) << name;
        std::printf("AVRO-STACK %s levels %d decode %zu B (%.0f B a level) encode %zu B (%.0f B a level)\n", name, levels, dec, double(dec) / levels, enc,
                    double(enc) / levels);
    }
}

// The typed walks at their limit (127 levels) on the small thread: the
// stack each takes, printed; a list's levels go through a pointer, which the
// encoder holds and the decoder holds once made (a frame of their own)
TEST(AvroKeptPlaces, TheWalksStackAtTheirLimit) {
    using namespace avro_kept_stack;
    measure<tree_node>("tree", R"({"type":"record","name":"T","fields":[{"name":"kids","type":{"type":"array","items":"T"}}]})", rep("02", 63) + rep("00", 64), 127);
    measure<list_node>("list", R"({"type":"record","name":"L","fields":[{"name":"next","type":["null","L"]}]})", rep("02", 127) + "00", 127);
    measure<map_node>("map", R"({"type":"record","name":"M","fields":[{"name":"m","type":{"type":"map","values":"M"}}]})", rep("020261", 63) + rep("00", 64), 127);
}

// ---- Round 1 of DESIGN 1521: the sites inside core's operations (a map
// key's text forms, a program's own container) and a holder two levels up
namespace avro_kept_more {
    using namespace sgcl;
    using namespace sgcl::encoding;
    using avro_kept::Alive;
    using avro_kept::Dead;

    int dead_seen = 0;   // the program's code given a destroyed object
    int fires = 0;
    bool primed = false;
    bool by_key = false;   // the kids' case: a key's to_text fires, else a sequence's begin()

    void collect_twice() {
        collector::force_collect(true);
        collector::force_collect(true);
    }

    std::string bytes_text(const sgcl::vector<std::byte>& b) {
        return std::string(reinterpret_cast<const char*>(b.data()), b.size());
    }

    sgcl::vector<std::byte> datum(const char* schema_text, const char* json_text) {
        const avro_schema s = value_of(avro_schema::parse(string(schema_text)));
        return value_of(avro::encode_json(value_of(json::parse(string(json_text))), s));
    }

    struct turn {
        int fired = 0;
        int dead = 0;
        bool threw = false;
        bool ok = false;
        std::string what;
        std::string bytes;
    };

    // A map key whose type has a JSON form beside its text form (its
    // kind custom_json): core makes the key's text by its to_text all the
    // same. Key 21's to_text grows the kids vector the walk is inside
    struct kid_root;
    kid_root* g_kids = nullptr;
    void grow_kids();

    struct jkey {
        int64_t id = 0;
        uint64_t magic = Alive;
        jkey() = default;
        explicit jkey(int64_t i) noexcept
        : id(i) {
        }
        jkey(const jkey&) = default;
        jkey& operator=(const jkey&) = default;
        ~jkey() {
            *static_cast<volatile uint64_t*>(&magic) = Dead;
        }
        string to_text() const {
            if (magic != Alive) {
                ++dead_seen;
            }
            string s(std::to_string(id));
            if (primed && by_key && id == 21) {
                primed = false;
                ++fires;
                grow_kids();
                collect_twice();
            }
            return s;
        }
        static optional<jkey> from_text(const string& s) {
            int64_t v = 0;
            const std::string_view t = s.as_string_view();
            std::from_chars(t.data(), t.data() + t.size(), v);
            return jkey(v);
        }
        json to_json() const {
            return json(nullptr);
        }
        static optional<jkey> from_json(const json&) {
            return jkey(0);
        }
        friend bool operator<(const jkey& a, const jkey& b) noexcept {
            return a.id < b.id;
        }
        friend bool operator==(const jkey& a, const jkey& b) noexcept {
            return a.id == b.id;
        }
    };

    struct jkid {
        sgcl::sorted_map<jkey, int64_t> km;
        int64_t tail = 0;
        uint64_t magic = Alive;
        jkid() = default;
        jkid(const jkid&) = default;
        jkid& operator=(const jkid&) = default;
        ~jkid() {
            *static_cast<volatile uint64_t*>(&magic) = Dead;
        }
        void describe(field_list& f) {
            f.add("km", km);
            f.add("tail", tail);
        }
    };

    // A program's own sequence: its begin() is the program's code; on the
    // kid marked so, it grows the kids vector the walk is inside
    struct own_seq {
        sgcl::vector<int64_t> v;
        bool trigger = false;
        using value_type = int64_t;
        own_seq() = default;
        own_seq(const own_seq&) = default;
        own_seq& operator=(const own_seq&) = default;
        template<class It>
        own_seq(It b, It e) {
            for (; b != e; ++b) {
                v.push_back(*b);
            }
        }
        const int64_t* begin() const {
            if (primed && trigger) {
                primed = false;
                ++fires;
                grow_kids();
                collect_twice();
            }
            return v.data();
        }
        const int64_t* end() const {
            return v.data() + v.size();
        }
        size_t size() const {
            return v.size();
        }
        void push_back(int64_t x) {
            v.push_back(x);
        }
        void clear() {
            v.clear();
        }
    };

    struct skid {
        own_seq xs;
        int64_t tail = 0;
        uint64_t magic = Alive;
        skid() = default;
        skid(const skid&) = default;
        skid& operator=(const skid&) = default;
        ~skid() {
            *static_cast<volatile uint64_t*>(&magic) = Dead;
        }
        void describe(field_list& f) {
            f.add("xs", xs);
            f.add("tail", tail);
        }
    };

    struct kid_root {
        sgcl::vector<jkid> jkids;
        sgcl::vector<skid> skids;
        void describe(field_list& f) {
            f.add("jkids", jkids);
            f.add("skids", skids);
        }
    };

    void grow_kids() {
        for (int k = 0; k < 4096; ++k) {
            g_kids->jkids.push_back(jkid());
            g_kids->skids.push_back(skid());
        }
    }

    const char* const KidSchema = R"({"type":"record","name":"R","fields":[
        {"name":"jkids","type":{"type":"array","items":{"type":"record","name":"J","fields":[{"name":"km","type":{"type":"map","values":"long"}},{"name":"tail","type":"long"}]}}},
        {"name":"skids","type":{"type":"array","items":{"type":"record","name":"S","fields":[{"name":"xs","type":{"type":"array","items":"long"}},{"name":"tail","type":"long"}]}}}]})";

    // the kids written with the code armed: by a json key's to_text, or
    // by the begin() of the program's sequence on kid 1
    SGCL_NOINLINE turn write_kids(bool keyed, bool armed) {
        const avro_schema s = value_of(avro_schema::parse(string(KidSchema)));
        turn o;
        off_frame([&] {
            kid_root root;
            for (int64_t k = 0; k < 4; ++k) {
                jkid j;
                j.km.insert_or_assign(jkey(k * 10 + 1), k);
                j.km.insert_or_assign(jkey(k * 10 + 2), -k);
                j.tail = 100 + k;
                root.jkids.push_back(j);
                skid sk;
                sk.xs.push_back(k);
                sk.xs.push_back(k * 3);
                sk.xs.trigger = !keyed && k == 1;
                sk.tail = 200 + k;
                root.skids.push_back(sk);
            }
            g_kids = &root;
            dead_seen = 0;
            fires = 0;
            by_key = keyed;
            primed = armed;
            try {
                o.bytes = bytes_text(avro::encode(root, s));
                o.ok = true;
            } catch (const std::logic_error& e) {
                o.threw = true;
                o.what = e.what();
            }
            primed = false;
            g_kids = nullptr;
            o.fired = fires;
            o.dead = dead_seen;
        });
        return o;
    }

    // ---- The reader: a map key's from_text empties the optional that
    // holds the map's record (through the holder's place its first
    // setter kept)
    struct kholder;
    kholder* g_kholder = nullptr;

    struct dkey {
        int64_t id = 0;
        dkey() = default;
        explicit dkey(int64_t i) noexcept
        : id(i) {
        }
        string to_text() const {
            return string(std::to_string(id));
        }
        static optional<dkey> from_text(const string& s);
        friend bool operator<(const dkey& a, const dkey& b) noexcept {
            return a.id < b.id;
        }
        friend bool operator==(const dkey& a, const dkey& b) noexcept {
            return a.id == b.id;
        }
    };

    struct kinner {
        sgcl::sorted_map<dkey, int64_t> km;
        int64_t tail = 0;
        uint64_t magic = Alive;
        kinner() = default;
        kinner(const kinner&) = default;
        kinner& operator=(const kinner&) = default;
        ~kinner() {
            *static_cast<volatile uint64_t*>(&magic) = Dead;
        }
    };

    struct kholder {
        int64_t k = 0;
        sgcl::optional<kinner> oh;
    };

    optional<dkey> dkey::from_text(const string& s) {
        int64_t v = 0;
        const std::string_view t = s.as_string_view();
        std::from_chars(t.data(), t.data() + t.size(), v);
        if (primed && v == 7) {
            primed = false;
            ++fires;
            g_kholder->oh.reset();
            collect_twice();
        }
        return dkey(v);
    }

    mapper<kholder> kholder_mapper() {
        auto inner = mapper<kinner>({
            {"km", &kinner::km, &kinner::km},
            {"tail",
             [](kinner& n, int64_t v) {
                 if (n.magic != Alive) {
                     ++dead_seen;
                 }
                 n.tail = v;
             },
             [](const kinner& n) { return n.tail; }},
        });
        return mapper<kholder>({
            {"k",
             [](kholder& h, int64_t v) {
                 g_kholder = &h;
                 h.k = v;
             },
             [](const kholder& h) { return h.k; }},
            {"oh", &kholder::oh, &kholder::oh, inner},
        });
    }

    const char* const KholderSchema = R"({"type":"record","name":"H","fields":[{"name":"k","type":"long"},{"name":"oh","type":["null",{"type":"record","name":"I","fields":[{"name":"km","type":{"type":"map","values":"long"}},{"name":"tail","type":"long"}]}]}]})";

    // ---- The reader: a text value in an optional whose own from_text
    // empties that optional (a type of plain members: core's assignment
    // into the destroyed value, its limit, is no act on memory freed)
    struct tholder;
    tholder* g_tholder = nullptr;

    struct ttext {
        int64_t id = 0;
        ttext() = default;
        explicit ttext(int64_t i) noexcept
        : id(i) {
        }
        string to_text() const {
            return string(std::to_string(id));
        }
        static optional<ttext> from_text(const string& s);
    };

    struct tholder {
        int64_t k = 0;
        sgcl::optional<ttext> ot;
        int64_t tail = 0;
    };

    optional<ttext> ttext::from_text(const string& s) {
        int64_t v = 0;
        const std::string_view t = s.as_string_view();
        std::from_chars(t.data(), t.data() + t.size(), v);
        if (primed) {
            primed = false;
            ++fires;
            g_tholder->ot.reset();
        }
        return ttext(v);
    }

    mapper<tholder> tholder_mapper() {
        return mapper<tholder>({
            {"k",
             [](tholder& h, int64_t v) {
                 g_tholder = &h;
                 h.k = v;
             },
             [](const tholder& h) { return h.k; }},
            {"ot", &tholder::ot, &tholder::ot},
            {"tail",
             [](tholder& h, int64_t v) {
                 ++dead_seen;   // read after the optional's value was emptied: a field read into it after
                 h.tail = v;
             },
             [](const tholder& h) { return h.tail; }},
        });
    }

    const char* const TholderSchema = R"({"type":"record","name":"T","fields":[{"name":"k","type":"long"},{"name":"ot","type":["null","string"]},{"name":"tail","type":"long"}]})";

    // ---- A holder two levels up: an optional whose record holds a vector
    // and a map of items; an item's last field (its text's from_text
    // reading, its to_text writing) empties that optional. The items are
    // read through their describe: the reader gives a container's elements
    // no entry's mapper (the element's type's own view only)
    struct two_holder;
    two_holder* g_two = nullptr;
    int64_t g_fire_at = 0;

    struct btext {
        int64_t id = 0;
        btext() = default;
        explicit btext(int64_t i) noexcept
        : id(i) {
        }
        string to_text() const {
            return string(std::to_string(id));
        }
        static optional<btext> from_text(const string& s);
    };

    struct item {
        int64_t a = 0;
        btext b;
        uint64_t magic = Alive;
        item() = default;
        item(const item&) = default;
        item& operator=(const item&) = default;
        ~item() {
            *static_cast<volatile uint64_t*>(&magic) = Dead;
        }
        void describe(field_list& f) {
            f.add("a", a);
            f.add("b", b);
        }
    };

    struct two_inner {
        sgcl::vector<item> v;
        sgcl::sorted_map<string, item> m;
        int64_t tail = 0;
        uint64_t magic = Alive;
        two_inner() = default;
        two_inner(const two_inner&) = default;
        two_inner& operator=(const two_inner&) = default;
        ~two_inner() {
            *static_cast<volatile uint64_t*>(&magic) = Dead;
        }
    };

    struct two_holder {
        int64_t k = 0;
        sgcl::optional<two_inner> oi;
    };

    optional<btext> btext::from_text(const string& s) {
        int64_t v = 0;
        const std::string_view t = s.as_string_view();
        std::from_chars(t.data(), t.data() + t.size(), v);
        if (primed && v == g_fire_at) {
            primed = false;
            ++fires;
            g_two->oi.reset();
            collect_twice();
        }
        return btext(v);
    }

    mapper<two_holder> two_mapper() {
        auto inner = mapper<two_inner>({
            {"v", &two_inner::v, &two_inner::v},
            {"m", &two_inner::m, &two_inner::m},
            {"tail",
             [](two_inner& n, int64_t v) {
                 if (n.magic != Alive) {
                     ++dead_seen;
                 }
                 n.tail = v;
             },
             [](const two_inner& n) { return n.tail; }},
        });
        return mapper<two_holder>({
            {"k",
             [](two_holder& h, int64_t v) {
                 g_two = &h;
                 h.k = v;
             },
             [](const two_holder& h) { return h.k; }},
            {"oi", &two_holder::oi, &two_holder::oi, inner},
        });
    }

    const char* const TwoSchema = R"({"type":"record","name":"W","fields":[{"name":"k","type":"long"},
        {"name":"oi","type":["null",{"type":"record","name":"In","fields":[
            {"name":"v","type":{"type":"array","items":{"type":"record","name":"It","fields":[{"name":"a","type":"long"},{"name":"b","type":"string"}]}}},
            {"name":"m","type":{"type":"map","values":"It"}},
            {"name":"tail","type":"long"}]}]}]})";

    // vector items b = 11, 12, 13; map items b = 21, 22, 23 (keys x, y, z)
    const char* const TwoDatum = R"({"k":1,"oi":{"In":{"v":[{"a":1,"b":"11"},{"a":2,"b":"12"},{"a":3,"b":"13"}],"m":{"x":{"a":4,"b":"21"},"y":{"a":5,"b":"22"},"z":{"a":6,"b":"23"}},"tail":9}}})";

    SGCL_NOINLINE turn read_two(int64_t fire_at) {
        const avro_schema s = value_of(avro_schema::parse(string(TwoSchema)));
        const auto bytes = datum(TwoSchema, TwoDatum);
        const mapper<two_holder> m = two_mapper();
        turn o;
        off_frame([&] {
            dead_seen = 0;
            fires = 0;
            g_fire_at = fire_at;
            primed = true;
            try {
                auto r = avro::decode<two_holder>(bytes, s, m);
                o.ok = r.has_value();
                if (!r) {
                    o.what = std::string(r.error().message().as_string_view());
                }
            } catch (const std::logic_error& e) {
                o.threw = true;
                o.what = e.what();
            }
            primed = false;
            g_two = nullptr;
            o.fired = fires;
            o.dead = dead_seen;
        });
        return o;
    }

    // The writer's mirror: an item's text (its last field) empties the
    // optional of the root that holds the item's container
    struct wroot;
    wroot* g_wroot = nullptr;

    struct wtext {
        int64_t id = 0;
        uint64_t magic = Alive;
        wtext() = default;
        explicit wtext(int64_t i) noexcept
        : id(i) {
        }
        wtext(const wtext&) = default;
        wtext& operator=(const wtext&) = default;
        ~wtext() {
            *static_cast<volatile uint64_t*>(&magic) = Dead;
        }
        string to_text() const;
        static optional<wtext> from_text(const string& s) {
            int64_t v = 0;
            const std::string_view t = s.as_string_view();
            std::from_chars(t.data(), t.data() + t.size(), v);
            return wtext(v);
        }
    };

    struct witem {
        int64_t a = 0;
        wtext b;
        void describe(field_list& f) {
            f.add("a", a);
            f.add("b", b);
        }
    };

    struct winner {
        sgcl::vector<witem> v;
        sgcl::sorted_map<string, witem> m;
        int64_t tail = 0;
        void describe(field_list& f) {
            f.add("v", v);
            f.add("m", m);
            f.add("tail", tail);
        }
    };

    struct wroot {
        sgcl::optional<winner> oi;
        void describe(field_list& f) {
            f.add("oi", oi);
        }
    };

    string wtext::to_text() const {
        if (magic != Alive) {
            ++dead_seen;
        }
        string s(std::to_string(id));
        if (primed && id == g_fire_at) {
            primed = false;
            ++fires;
            g_wroot->oi.reset();
            collect_twice();
        }
        return s;
    }

    const char* const WSchema = R"({"type":"record","name":"WR","fields":[
        {"name":"oi","type":["null",{"type":"record","name":"WI","fields":[
            {"name":"v","type":{"type":"array","items":{"type":"record","name":"WT","fields":[{"name":"a","type":"long"},{"name":"b","type":"string"}]}}},
            {"name":"m","type":{"type":"map","values":"WT"}},
            {"name":"tail","type":"long"}]}]}]})";

    SGCL_NOINLINE turn write_two(int64_t fire_at) {
        const avro_schema s = value_of(avro_schema::parse(string(WSchema)));
        turn o;
        off_frame([&] {
            wroot root;
            winner in;
            for (int64_t k = 0; k < 3; ++k) {
                witem w;
                w.a = k;
                w.b = wtext(11 + k);
                in.v.push_back(w);
                witem x;
                x.a = 10 + k;
                x.b = wtext(21 + k);
                in.m.insert_or_assign(string(std::string(1, char('x' + k))), x);
            }
            in.tail = 9;
            root.oi = in;
            g_wroot = &root;
            dead_seen = 0;
            fires = 0;
            g_fire_at = fire_at;
            primed = true;
            try {
                o.bytes = bytes_text(avro::encode(root, s));
                o.ok = true;
            } catch (const std::logic_error& e) {
                o.threw = true;
                o.what = e.what();
            }
            primed = false;
            g_wroot = nullptr;
            o.fired = fires;
            o.dead = dead_seen;
        });
        return o;
    }
}

// A map key of a type with a JSON form beside its text form (its kind
// custom_json): core makes the key's text by the type's to_text all the
// same, the program's code, which grows the kids vector the walk is
// inside; the write throws and no destroyed kid is read (it crashed before)
TEST(AvroKeptPlaces, AMapKeyWithAJsonFormRunsItsToText) {
    using namespace avro_kept_more;
    const turn calm = write_kids(true, false);
    EXPECT_TRUE(calm.ok);
    const turn o = write_kids(true, true);
    EXPECT_EQ(o.fired, 1);
    EXPECT_EQ(o.dead, 0);
    EXPECT_TRUE(o.threw);
    EXPECT_NE(o.what.find("changed by the program's code"), std::string::npos) << o.what;
}

// A program's own sequence type: its begin(), size() and iterator are the
// program's code; a begin() that grows the kids vector the walk is inside
// throws, no destroyed kid read (it crashed before); unarmed, the
// sequence's bytes are those of its elements
TEST(AvroKeptPlaces, AProgramsOwnSequenceIsItsCode) {
    using namespace avro_kept_more;
    const turn calm = write_kids(false, false);
    ASSERT_TRUE(calm.ok);
    const avro_schema s = value_of(avro_schema::parse(string(KidSchema)));
    // skids[1].xs = [1, 3] at its place: the json walk's bytes of the same value
    const auto expect = datum(KidSchema, R"({"jkids":[{"km":{"1":0,"2":0},"tail":100},{"km":{"11":1,"12":-1},"tail":101},{"km":{"21":2,"22":-2},"tail":102},{"km":{"31":3,"32":-3},"tail":103}],)"
                                          R"("skids":[{"xs":[0,0],"tail":200},{"xs":[1,3],"tail":201},{"xs":[2,6],"tail":202},{"xs":[3,9],"tail":203}]})");
    EXPECT_TRUE(calm.bytes == bytes_text(expect));
    const turn o = write_kids(false, true);
    EXPECT_EQ(o.fired, 1);
    EXPECT_TRUE(o.threw);
    EXPECT_NE(o.what.find("changed by the program's code"), std::string::npos) << o.what;
}

// A program's own range whose begin() or end() (the program's code) moves the
// range itself: its holder, the second record of a vector, moved by that
// vector's growth and the old buffer swept (tests/encoding/moving_range.h).
// The writer takes such a range by core's checked iteration (DESIGN 1624),
// which tests after its begin() and after its end(): what holds the range is
// found gone before core calls end() on the destroyed range and before an
// element is read through it, as the page says ("a `begin()` that moves or
// destroys such a sequence or set itself (grows the vector it lies in) is
// found before its `end()` is called on it"): std::logic_error, no call made
// on the destroyed range (dead 0). A range of numbers walked by its own
// iteration alone, a range of records by its iteration with each element's
// index kept. Unarmed, the bytes are the value's
TEST(AvroKeptPlaces, AProgramsOwnRangeMovedByItsBeginOrEnd) {
    using namespace avro_kept_more;
    using moving_range::at;
    const char* const schema_text = R"({"type":"record","name":"Root","fields":[{"name":"hs","type":{"type":"array","items":{"type":"record","name":"H","fields":[)"
                                    R"({"name":"xs","type":{"type":"array","items":"long"}},)"
                                    R"({"name":"rs","type":{"type":"array","items":{"type":"record","name":"I","fields":[{"name":"n","type":"long"}]}}},)"
                                    R"({"name":"tail","type":"long"}]}}}]})";
    const avro_schema s = value_of(avro_schema::parse(string(schema_text)));
    std::string calm;
    off_frame([&] {
        moving_range::root r;
        moving_range::fill(r, false, false);
        calm = bytes_text(avro::encode(r, s));
    });
    const auto expect = datum(schema_text, R"({"hs":[{"xs":[0,0],"rs":[{"n":0},{"n":1}],"tail":100},{"xs":[1,3],"rs":[{"n":10},{"n":11}],"tail":101},)"
                                           R"({"xs":[2,6],"rs":[{"n":20},{"n":21}],"tail":102},{"xs":[3,9],"rs":[{"n":30},{"n":31}],"tail":103}]})");
    EXPECT_TRUE(calm == bytes_text(expect));
    for (const bool on_numbers : {true, false}) {
        for (const at which : {at::begin, at::end}) {
            turn o;
            off_frame([&] {
                moving_range::root r;
                moving_range::fill(r, on_numbers, !on_numbers);
                moving_range::grown = &r;
                moving_range::grow = &moving_range::grow_root;
                moving_range::dead_seen = 0;
                moving_range::fires = 0;
                moving_range::armed = which;
                try {
                    o.bytes = bytes_text(avro::encode(r, s));
                    o.ok = true;
                } catch (const std::logic_error& e) {
                    o.threw = true;
                    o.what = e.what();
                }
                moving_range::armed = at::none;
                moving_range::grown = nullptr;
                o.fired = moving_range::fires;
                o.dead = moving_range::dead_seen;
            });
            const std::string name = std::string(on_numbers ? "numbers " : "items ") + (which == at::begin ? "begin" : "end");
            EXPECT_EQ(o.fired, 1) << name;
            EXPECT_EQ(o.dead, 0) << name << ": a call on the destroyed range";
            EXPECT_TRUE(o.threw) << name;
            EXPECT_NE(o.what.find("changed by the program's code"), std::string::npos) << name << ": " << o.what;
        }
    }
}

namespace avro_moving_map {
    using namespace sgcl;
    using namespace avro_kept_more;
    using moving_range::at;

    constexpr const char* Schema = R"({"type":"record","name":"Root","fields":[{"name":"hs","type":{"type":"array","items":{"type":"record","name":"H","fields":[)"
                                   R"({"name":"m","type":{"type":"map","values":{"type":"record","name":"I","fields":[{"name":"n","type":"long"}]}}},)"
                                   R"({"name":"tail","type":"long"}]}}}]})";

    template<class M>
    void every(const std::string& name, std::initializer_list<at> ops) {
        const avro_schema s = value_of(avro_schema::parse(string(Schema)));
        std::string calm;
        off_frame([&] {
            moving_range::map_root<M> r;
            moving_range::fill_maps(r, 2, false);
            calm = bytes_text(avro::encode(r, s));
        });
        const auto expect = datum(Schema, R"({"hs":[{"m":{"b":{"n":1},"a":{"n":0}},"tail":100},{"m":{"b":{"n":11},"a":{"n":10}},"tail":101},)"
                                          R"({"m":{"b":{"n":21},"a":{"n":20}},"tail":102},{"m":{"b":{"n":31},"a":{"n":30}},"tail":103}]})");
        EXPECT_TRUE(calm == bytes_text(expect)) << name;
        for (const at which : ops) {
            turn o;
            off_frame([&] {
                moving_range::map_root<M> r;
                moving_range::fill_maps(r, 2, true);
                moving_range::grown_map<M> = &r;
                moving_range::grow = &moving_range::grow_map_root<M>;
                moving_range::dead_seen = 0;
                moving_range::fires = 0;
                moving_range::armed = which;
                try {
                    o.bytes = bytes_text(avro::encode(r, s));
                    o.ok = true;
                } catch (const std::logic_error& e) {
                    o.threw = true;
                    o.what = e.what();
                }
                moving_range::armed = at::none;
                moving_range::grown_map<M> = nullptr;
                o.fired = moving_range::fires;
                o.dead = moving_range::dead_seen;
            });
            const std::string what = name + " at " + std::to_string(int(which));
            EXPECT_EQ(o.fired, 1) << what;
            EXPECT_EQ(o.dead, 0) << what << ": the destroyed map or an entry of it touched";
            EXPECT_TRUE(o.threw) << what;
            EXPECT_NE(o.what.find("changed by the program's code"), std::string::npos) << what << ": " << o.what;
        }
    }
}

// The same of a program's own map (DESIGN 1650): its begin() or its end()
// moves the map; the writer takes it by core's checked walk in the map's own
// order, so what holds the map is found gone before its end() runs on the
// destroyed map and before an entry is read. Unarmed, the bytes are the
// value's
TEST(AvroKeptPlaces, AProgramsOwnMapMovedByItsIteration) {
    using namespace avro_moving_map;
    every<moving_range::entries<true, false>>("pointers", {at::begin, at::end});
    every<moving_range::entries<false, true>>("an iterator of its own", {at::begin, at::end});
}

// The reader: a map key's from_text (core runs it between the key's and
// the value's callbacks) empties the optional that holds the map's
// record; the reading throws before the value is read or the map set,
// and no setter is given the destroyed record (decode reported success
// over it before)
TEST(AvroKeptPlaces, TheReaderRefusesAnOptionalItsMapKeyEmptied) {
    using namespace avro_kept_more;
    const avro_schema s = value_of(avro_schema::parse(string(KholderSchema)));
    const auto bytes = datum(KholderSchema, R"({"k":0,"oh":{"I":{"km":{"7":1,"8":2},"tail":5}}})");
    const mapper<kholder> m = kholder_mapper();
    turn o;
    off_frame([&] {
        dead_seen = 0;
        fires = 0;
        primed = true;
        try {
            auto r = avro::decode<kholder>(bytes, s, m);
            o.ok = r.has_value();
        } catch (const std::logic_error& e) {
            o.threw = true;
            o.what = e.what();
        }
        primed = false;
        g_kholder = nullptr;
        o.fired = fires;
        o.dead = dead_seen;
    });
    EXPECT_EQ(o.fired, 1);
    EXPECT_EQ(o.dead, 0) << "a setter was given the destroyed record";
    EXPECT_TRUE(o.threw);
    EXPECT_FALSE(o.ok);
}

// The reader: a text value in an optional whose own from_text empties
// that optional. Core sets the value right after from_text returns (its
// limit, DESIGN 1521: the value's members here are plain); the reading
// throws before the next field is read
TEST(AvroKeptPlaces, TheReaderThrowsAfterATextEmptiedItsOwnOptional) {
    using namespace avro_kept_more;
    const avro_schema s = value_of(avro_schema::parse(string(TholderSchema)));
    const auto bytes = datum(TholderSchema, R"({"k":0,"ot":{"string":"5"},"tail":3})");
    const mapper<tholder> m = tholder_mapper();
    turn o;
    off_frame([&] {
        dead_seen = 0;
        fires = 0;
        primed = true;
        try {
            auto r = avro::decode<tholder>(bytes, s, m);
            o.ok = r.has_value();
        } catch (const std::logic_error& e) {
            o.threw = true;
            o.what = e.what();
        }
        primed = false;
        g_tholder = nullptr;
        o.fired = fires;
        o.dead = dead_seen;
    });
    EXPECT_EQ(o.fired, 1);
    EXPECT_EQ(o.dead, 0) << "the field after was read";
    EXPECT_TRUE(o.threw);
}

// A holder two levels up: the reader's optional whose record holds a
// vector and a map of items, emptied by an item's last field's from_text
// inside the first item and inside the last of each; the reading throws
// before the container takes the item, and the record's later setter is
// never given the destroyed record
TEST(AvroKeptPlaces, TheReaderRefusesAHolderTwoLevelsUpEmptied) {
    using namespace avro_kept_more;
    for (int64_t at : {11, 13, 21, 23}) {
        const turn o = read_two(at);
        EXPECT_EQ(o.fired, 1) << at;
        EXPECT_EQ(o.dead, 0) << at;
        EXPECT_TRUE(o.threw) << at << ": " << o.what;
        EXPECT_FALSE(o.ok) << at;
    }
    const turn calm = read_two(-1);
    EXPECT_TRUE(calm.ok) << calm.what;
}

// The writer's mirror: the root's optional whose record holds a vector
// and a map of items, emptied by an item's last field's text inside the
// first item and inside the last of each; the write throws and no
// destroyed item is read
TEST(AvroKeptPlaces, TheWriterRefusesAHolderTwoLevelsUpEmptied) {
    using namespace avro_kept_more;
    for (int64_t at : {11, 13, 21, 23}) {
        const turn o = write_two(at);
        EXPECT_EQ(o.fired, 1) << at;
        EXPECT_EQ(o.dead, 0) << at;
        EXPECT_TRUE(o.threw) << at << ": " << o.what;
    }
    const turn calm = write_two(-1);
    EXPECT_TRUE(calm.ok) << calm.what;
}

// ---- Fix round 2 of DESIGN 1521: a text value whose own from_text
// destroys an object above its place (the optional holding its record)
namespace avro_kept_above {
    using namespace sgcl;
    using namespace sgcl::encoding;
    using avro_kept::Alive;
    using avro_kept::Dead;

    struct uholder;
    uholder* g_uholder = nullptr;
    bool primed = false;
    int fires = 0;
    int dead_seen = 0;

    // A text of plain members: core's assignment into the destroyed place
    // (the limit) is no act on memory freed, and nothing here counts it
    struct utext {
        int64_t id = 0;
        utext() = default;
        explicit utext(int64_t i) noexcept
        : id(i) {
        }
        string to_text() const {
            return string(std::to_string(id));
        }
        static optional<utext> from_text(const string& s);
    };

    struct urec {
        utext t;
        sgcl::optional<utext> ot;
        int64_t tail = 0;
        uint64_t magic = Alive;
        urec() = default;
        urec(const urec&) = default;
        urec& operator=(const urec&) = default;
        ~urec() {
            *static_cast<volatile uint64_t*>(&magic) = Dead;
        }
    };

    struct uholder {
        int64_t k = 0;
        sgcl::optional<urec> o;
    };

    optional<utext> utext::from_text(const string& s) {
        int64_t v = 0;
        const std::string_view t = s.as_string_view();
        std::from_chars(t.data(), t.data() + t.size(), v);
        if (primed && v == 5) {
            primed = false;
            ++fires;
            g_uholder->o.reset();
        }
        return utext(v);
    }

    mapper<uholder> uholder_mapper() {
        auto rec = mapper<urec>({
            {"t", &urec::t, &urec::t},
            {"ot", &urec::ot, &urec::ot},
            {"tail",
             [](urec& r, int64_t v) {
                 ++dead_seen;   // read after the record's optional was emptied: the field after was read
                 r.tail = v;
             },
             [](const urec& r) { return r.tail; }},
        });
        return mapper<uholder>({
            {"k",
             [](uholder& h, int64_t v) {
                 g_uholder = &h;
                 h.k = v;
             },
             [](const uholder& h) { return h.k; }},
            {"o", &uholder::o, &uholder::o, rec},
        });
    }

    const char* const USchema = R"({"type":"record","name":"U","fields":[{"name":"k","type":"long"},{"name":"o","type":["null",{"type":"record","name":"UR","fields":[{"name":"t","type":"string"},{"name":"ot","type":["null","string"]},{"name":"tail","type":"long"}]}]}]})";

    struct ran {
        int fired = 0;
        int dead = 0;
        bool threw = false;
        bool ok = false;
        std::string what;
    };

    SGCL_NOINLINE ran read_above(const char* datum_text) {
        const avro_schema s = value_of(avro_schema::parse(string(USchema)));
        const auto bytes = value_of(avro::encode_json(value_of(json::parse(string(datum_text))), s));
        const mapper<uholder> m = uholder_mapper();
        ran o;
        off_frame([&] {
            dead_seen = 0;
            fires = 0;
            primed = true;
            try {
                auto r = avro::decode<uholder>(bytes, s, m);
                o.ok = r.has_value();
            } catch (const std::logic_error& e) {
                o.threw = true;
                o.what = e.what();
            }
            primed = false;
            g_uholder = nullptr;
            o.fired = fires;
            o.dead = dead_seen;
        });
        return o;
    }
}

// A plain text member of a record in an optional, whose own from_text
// empties that optional: core assigns into the destroyed member (the limit,
// not asserted), and the reading throws before the record's next field
TEST(AvroKeptPlaces, TheReaderThrowsAfterATextMemberEmptiedTheOptionalAboveIt) {
    using namespace avro_kept_above;
    const ran o = read_above(R"({"k":0,"o":{"UR":{"t":"5","ot":null,"tail":9}}})");
    EXPECT_EQ(o.fired, 1);
    EXPECT_TRUE(o.threw);
    EXPECT_FALSE(o.ok);
    EXPECT_EQ(o.dead, 0) << "the field after was read";
    EXPECT_NE(o.what.find("changed by the program's code while it was read"), std::string::npos) << o.what;
}

// A text in an optional member of a record in an optional, whose own
// from_text empties the optional above the record: the places above are
// found changed (before the text's own levels are read again, which the
// test cannot see without reading the destroyed record) and the reading
// throws before the record's next field
TEST(AvroKeptPlaces, TheReaderThrowsAfterAnOptionalTextEmptiedTheOptionalAboveIt) {
    using namespace avro_kept_above;
    const ran o = read_above(R"({"k":0,"o":{"UR":{"t":"1","ot":{"string":"5"},"tail":9}}})");
    EXPECT_EQ(o.fired, 1);
    EXPECT_TRUE(o.threw);
    EXPECT_FALSE(o.ok);
    EXPECT_EQ(o.dead, 0) << "the field after was read";
    const ran calm = read_above(R"({"k":0,"o":{"UR":{"t":"1","ot":{"string":"2"},"tail":9}}})");
    EXPECT_EQ(calm.fired, 0);
    EXPECT_TRUE(calm.ok) << calm.what;
    EXPECT_EQ(calm.dead, 1);   // the tail's setter ran once, on the live record
}

namespace avro_kept_bytes {
    // A bytes field read into a contiguous byte type of the program's own
    // with resize and data(), its bytes inline: core could set it in one
    // call (its resize, then a copy into data()), which would write into the
    // record the program's resize destroyed; the reader fills a program's
    // own type below an optional a byte at a time instead (its clear, then
    // its push_back), finding its places good after each, and one with no
    // optional above it (the walk's value, an object a pointer leads to) at
    // once (round 4). Its resize and its push_back run the case's change,
    // once, and are counted; every call on it once destroyed is counted,
    // data() included (DESIGN 1515, round 3)
    using namespace sgcl;
    using namespace sgcl::encoding;
    using avro_kept::Alive;
    using avro_kept::Dead;

    // the record's optional emptied, an optional two up, the pointer to the
    // record reset; the bytes field's own optional emptied; the field at the
    // root, its code changing the root's other field
    enum class holder : uint8_t { optional, optional_up, pointer, own_optional, root };
    struct bholder;
    holder which = holder::optional;
    bool armed = false;
    bool fired = false;
    int dead = 0;
    int resizes = 0;
    int pushes = 0;
    bholder* kept = nullptr;
    void fire();

    struct own_rbytes {
        using value_type = std::byte;
        using iterator = std::byte*;
        using const_iterator = const std::byte*;

        std::byte buf[16] = {};
        size_t n = 0;
        uint64_t magic = Alive;

        own_rbytes() = default;
        own_rbytes(const own_rbytes& o) : n(o.n) {
            std::copy(o.buf, o.buf + 16, buf);
        }
        own_rbytes& operator=(const own_rbytes& o) {
            if (magic != Alive) {
                ++dead;
                return *this;
            }
            n = o.n;
            std::copy(o.buf, o.buf + 16, buf);
            return *this;
        }
        ~own_rbytes() {
            *static_cast<volatile uint64_t*>(&magic) = Dead;
        }

        std::byte* begin() {
            return buf;
        }

        std::byte* end() {
            return buf + n;
        }

        const std::byte* begin() const {
            return buf;
        }

        const std::byte* end() const {
            return buf + n;
        }

        std::byte* data() {
            if (magic != Alive) {
                ++dead;
            }
            return buf;
        }

        const std::byte* data() const {
            return buf;
        }

        size_t size() const {
            return n;
        }

        void resize(size_t k) {
            if (magic != Alive) {
                ++dead;
                return;
            }
            ++resizes;
            n = k < 16 ? k : 16;
            fire();
        }

        void push_back(std::byte x) {
            if (magic != Alive) {
                ++dead;
                return;
            }
            ++pushes;
            if (n < 16) {
                buf[n++] = x;
            }
            fire();   // after the byte is in
        }

        void clear() {
            if (magic != Alive) {
                ++dead;
                return;
            }
            n = 0;
        }
    };
    static_assert(std::ranges::contiguous_range<own_rbytes>);

    // the record read, its bytes field the last: nothing read after it asks
    struct bnode {
        int64_t a = 0;
        own_rbytes b;

        void describe(field_list& f) {
            f.add("a", a);
            f.add("b", b);
        }
    };

    struct bmid {
        sgcl::optional<bnode> o;
        int64_t after = 0;

        void describe(field_list& f) {
            f.add("o", o);
            f.add("after", after);
        }
    };

    struct bholder {
        int64_t k = 0;
        sgcl::optional<bnode> o;
        sgcl::optional<bmid> m;
        tracked_ptr<bnode> p;
        sgcl::optional<own_rbytes> ob;
        own_rbytes rb;
    };

    void fire() {
        if (!armed || !kept) {
            return;
        }
        armed = false;
        fired = true;
        switch (which) {
            case holder::optional:
                kept->o.reset();
                break;
            case holder::optional_up:
                kept->m.reset();
                break;
            case holder::pointer:
                kept->p.reset();
                break;
            case holder::own_optional:
                kept->ob.reset();
                break;
            default:
                kept->k = 42;
                break;
        }
        collector::force_collect(true);
        collector::force_collect(true);
    }

    mapper<bholder> holder_mapper() {
        return mapper<bholder>({
            // the holder's place, kept by the program
            {"k", [](bholder& h, int64_t v) {
                 kept = &h;
                 h.k = v;
             },
             [](const bholder& h) { return h.k; }},
            {"o", &bholder::o, &bholder::o},
            {"m", &bholder::m, &bholder::m},
            {"p", &bholder::p, &bholder::p},
            {"ob", &bholder::ob, &bholder::ob},
            {"rb", &bholder::rb, &bholder::rb},
        });
    }

    const char* const Schema = R"({"type":"record","name":"bholder","fields":[
        {"name":"k","type":"long"},
        {"name":"o","type":["null",{"type":"record","name":"bnode","fields":[{"name":"a","type":"long"},{"name":"b","type":"bytes"}]}]},
        {"name":"m","type":["null",{"type":"record","name":"bmid","fields":[{"name":"o","type":["null","bnode"]},{"name":"after","type":"long"}]}]},
        {"name":"p","type":["null","bnode"]},
        {"name":"ob","type":["null","bytes"]},
        {"name":"rb","type":"bytes"}]})";

    struct bytes_outcome {
        bool fired = false;
        bool threw = false;
        bool ok = false;
        int dead = 0;
        int resizes = 0;
        int pushes = 0;
        int64_t k = 0;            // the root's field the root case's code sets
        std::string rb;           // the root's bytes field as read
        std::string what;
    };

    SGCL_NOINLINE bytes_outcome read_with(holder h) {
        const avro_schema s = value_of(avro_schema::parse(string(Schema)));
        const char* datum = h == holder::optional       ? R"({"k":0,"o":{"bnode":{"a":7,"b":"ABC"}},"m":null,"p":null,"ob":null,"rb":""})"
                            : h == holder::optional_up  ? R"({"k":0,"o":null,"m":{"bmid":{"o":{"bnode":{"a":7,"b":"ABC"}},"after":5}},"p":null,"ob":null,"rb":""})"
                            : h == holder::pointer      ? R"({"k":0,"o":null,"m":null,"p":{"bnode":{"a":7,"b":"ABC"}},"ob":null,"rb":""})"
                            : h == holder::own_optional ? R"({"k":0,"o":null,"m":null,"p":null,"ob":{"bytes":"ABC"},"rb":""})"
                                                        : R"({"k":0,"o":null,"m":null,"p":null,"ob":null,"rb":"ABC"})";
        const auto bytes = avro::encode_json(value_of(json::parse(string(datum))), s);
        const mapper<bholder> m = holder_mapper();
        bytes_outcome o;
        off_frame([&] {
            kept = nullptr;
            which = h;
            fired = false;
            dead = 0;
            resizes = 0;
            pushes = 0;
            armed = true;
            try {
                auto r = avro::decode<bholder>(value_of(bytes), s, m);
                o.ok = r.has_value();
                if (!r) {
                    o.what = std::string(r.error().message().as_string_view());
                } else {
                    o.k = r->k;
                    o.rb.assign(reinterpret_cast<const char*>(r->rb.buf), r->rb.n);
                }
            } catch (const std::logic_error& e) {
                o.threw = true;
                o.what = e.what();
            }
            armed = false;
            kept = nullptr;
            o.fired = fired;
            o.dead = dead;
            o.resizes = resizes;
            o.pushes = pushes;
        });
        settle_heap();
        return o;
    }
}

// The reader's bytes field of the program's own type with resize: the last
// field of a record in an optional, an optional two up, or an object a
// pointer leads to, whose resize or push_back empties that holder; in its
// own optional, which its code empties; at the root, whose other field its
// code sets. On the old code (round 2) core's one-call copy called data() on
// the destroyed sequence and copied the field's bytes into the destroyed
// record, and the reading returned a value (dead 1, ok). Below an optional
// the type is filled a byte at a time (round 3; never through its resize)
// and the reading throws after its first push_back, nothing called on it
// after. With no optional above it (the object a pointer leads to, which the
// reader holds; the root) nothing its code can empty holds it, and it is
// set at once (round 4): its resize, no push_back, the reading whole. Since
// package 1564 every holder takes the bytes at once, through core's
// assign_bytes_checked: its resize, then the reader's test of its holder
// before core reads data() (DESIGN 1564): below an optional the reading
// throws after that one resize, nothing called on the type after it
TEST(AvroKeptPlaces, TheReaderSetsAProgramsOwnBytesTypeAtOnceAndTestsItsHolder) {
    using avro_kept_bytes::holder;
    for (holder h : {holder::optional, holder::optional_up, holder::pointer, holder::own_optional, holder::root}) {
        const avro_kept_bytes::bytes_outcome o = avro_kept_bytes::read_with(h);
        std::printf("avro::decode, bytes of the program's own type, holder %d: fired %d threw %d ok %d dead %d resizes %d push_backs %d %s\n", int(h),
                    int(o.fired), int(o.threw), int(o.ok), o.dead, o.resizes, o.pushes, o.what.c_str());
        EXPECT_TRUE(o.fired) << int(h);
        EXPECT_EQ(o.dead, 0) << int(h) << " a call on the destroyed sequence";
        if (h == holder::pointer || h == holder::root) {
            EXPECT_FALSE(o.threw) << o.what;
            EXPECT_TRUE(o.ok) << o.what;
            EXPECT_EQ(o.pushes, 0) << int(h) << " set at once";
            EXPECT_EQ(o.resizes, h == holder::pointer ? 2 : 1) << int(h) << " the field's (and, with a pointer, the root's empty one)";
        } else {
            EXPECT_TRUE(o.threw) << int(h);
            EXPECT_NE(o.what.find("changed by the program's code while it was read"), std::string::npos) << o.what;
            EXPECT_EQ(o.resizes, 1) << int(h) << " the throw after its one resize";
            EXPECT_EQ(o.pushes, 0) << int(h) << " never a byte at a time";
        }
        if (h == holder::root) {
            EXPECT_EQ(o.k, 42) << "the code at the resize changed the root";
            EXPECT_EQ(o.rb, "ABC");
        }
    }
}

namespace avro_kept_wbytes {
    // A bytes value of the program's own contiguous byte type written by
    // avro::encode (DESIGN 1515, round 5): its size() and its data() are the
    // program's code, which here runs the case's change once at the call the
    // case names and collects; every read of it once destroyed is counted.
    // Core reads the bytes of such a type with resize through its data(), of
    // one without resize through its iteration
    using namespace sgcl;
    using namespace sgcl::encoding;
    using avro_kept::Alive;
    using avro_kept::Dead;

    enum class at : uint8_t { size, data };
    // the bytes' own optional emptied; the optional of the record holding
    // them emptied; the vector whose element holds them cleared; the root's
    // field, its code changing the root's other field
    enum class holder : uint8_t { own_optional, optional, element, root };

    void (*act)() = nullptr;
    at where = at::size;
    bool armed = false;
    bool fired = false;
    int dead = 0;

    void fire(at a) {
        if (armed && act && where == a) {
            armed = false;
            fired = true;
            act();
            collector::force_collect(true);
            collector::force_collect(true);
        }
    }

    template<bool Resize>
    struct wbt {
        using value_type = std::byte;
        using iterator = std::byte*;
        using const_iterator = const std::byte*;

        std::byte buf[16] = {};
        size_t n = 0;
        uint64_t magic = Alive;

        wbt() = default;
        wbt(const wbt& o) : n(o.n) {
            std::copy(o.buf, o.buf + 16, buf);
        }
        wbt& operator=(const wbt& o) {
            n = o.n;
            std::copy(o.buf, o.buf + 16, buf);
            return *this;
        }
        ~wbt() {
            *static_cast<volatile uint64_t*>(&magic) = Dead;
        }
        void touch(at a) const {
            if (magic != Alive) {
                ++dead;
                return;
            }
            fire(a);
        }
        void check() const {
            if (magic != Alive) {
                ++dead;
            }
        }
        std::byte* begin() {
            check();
            return buf;
        }
        std::byte* end() {
            check();
            return buf + n;
        }
        const std::byte* begin() const {
            check();
            return buf;
        }
        const std::byte* end() const {
            check();
            return buf + n;
        }
        std::byte* data() {
            touch(at::data);
            return buf;
        }
        const std::byte* data() const {
            touch(at::data);
            return buf;
        }
        size_t size() const {
            touch(at::size);
            return n;
        }
        void resize(size_t k) requires Resize {
            n = k < 16 ? k : 16;
        }
        void push_back(std::byte x) {
            if (n < 16) {
                buf[n++] = x;
            }
        }
        void clear() {
            n = 0;
        }
    };
    static_assert(std::ranges::contiguous_range<wbt<true>>);

    template<class B>
    void put_abc(B& b) {
        for (char c : {'A', 'B', 'C'}) {
            b.push_back(std::byte(c));
        }
    }

    template<class B>
    struct wnode {
        int64_t a = 0;
        B b;

        void describe(field_list& f) {
            f.add("a", a);
            f.add("b", b);
        }
    };

    template<class B>
    struct wholder {
        int64_t k = 0;
        sgcl::optional<wnode<B>> o;
        sgcl::vector<wnode<B>> l;
        sgcl::optional<B> ob;
        B rb;

        void describe(field_list& f) {
            f.add("k", k);
            f.add("o", o);
            f.add("l", l);
            f.add("ob", ob);
            f.add("rb", rb);
        }
    };

    // the same message read back by the library's types
    struct bnode {
        int64_t a = 0;
        sgcl::vector<std::byte> b;

        void describe(field_list& f) {
            f.add("a", a);
            f.add("b", b);
        }
    };

    struct back {
        int64_t k = 0;
        sgcl::optional<bnode> o;
        sgcl::vector<bnode> l;
        sgcl::optional<sgcl::vector<std::byte>> ob;
        sgcl::vector<std::byte> rb;

        void describe(field_list& f) {
            f.add("k", k);
            f.add("o", o);
            f.add("l", l);
            f.add("ob", ob);
            f.add("rb", rb);
        }
    };

    const char* const Schema = R"({"type":"record","name":"wholder","fields":[
        {"name":"k","type":"long"},
        {"name":"o","type":["null",{"type":"record","name":"wnode","fields":[{"name":"a","type":"long"},{"name":"b","type":"bytes"}]}]},
        {"name":"l","type":{"type":"array","items":"wnode"}},
        {"name":"ob","type":["null","bytes"]},
        {"name":"rb","type":"bytes"}]})";

    void* kept = nullptr;

    struct outcome {
        bool fired = false;
        bool threw = false;
        int dead = 0;
        int64_t k = 0;
        std::string rb;
        std::string what;
    };

    template<class B>
    SGCL_NOINLINE outcome write_with(holder h, at a) {
        const avro_schema s = value_of(avro_schema::parse(string(Schema)));
        outcome o;
        off_frame([&] {
            wholder<B> w;
            w.k = 1;
            switch (h) {
                case holder::own_optional:
                    w.ob.emplace();
                    put_abc(*w.ob);
                    act = [] { static_cast<wholder<B>*>(kept)->ob.reset(); };
                    break;
                case holder::optional:
                    w.o.emplace();
                    w.o->a = 7;
                    put_abc(w.o->b);
                    act = [] { static_cast<wholder<B>*>(kept)->o.reset(); };
                    break;
                case holder::element:
                    w.l.push_back(wnode<B>{});
                    w.l[0].a = 7;
                    put_abc(w.l[0].b);
                    act = [] { static_cast<wholder<B>*>(kept)->l.clear(); };
                    break;
                default:
                    put_abc(w.rb);
                    act = [] { static_cast<wholder<B>*>(kept)->k = -1; };
                    break;
            }
            kept = &w;
            where = a;
            fired = false;
            dead = 0;
            armed = true;
            try {
                const vector<byte> bytes = avro::encode(w, s);
                armed = false;
                auto r = avro::decode<back>(bytes.as_span(), s);
                if (r) {
                    o.k = r->k;
                    o.rb.assign(reinterpret_cast<const char*>(r->rb.data()), r->rb.size());
                } else {
                    o.what = std::string(r.error().message().as_string_view());
                }
            } catch (const std::logic_error& e) {
                o.threw = true;
                o.what = e.what();
            }
            armed = false;
            kept = nullptr;
            act = nullptr;
            o.fired = fired;
            o.dead = dead;
        });
        settle_heap();
        return o;
    }
}

// The writer's bytes value of the program's own type: its size() and its
// data() are the program's code. In its own optional, in a record in an
// optional, or in a record that is a vector's element, which that code
// empties or clears, the writer finds what holds it good after each call and
// throws, nothing of the destroyed value read after (dead 0): after its
// size(), and, for a type with resize, after its data(); the root's field,
// around which the code changes another field, is written whole. On round 4
// (6b0354538) the writer counted the code once and called data() on the value
// its size() had destroyed (dead 1), writing its bytes, in its own optional
// and in a record in an optional (in the vector's element a later check
// threw); after a data() that destroyed it, it read its block with no word;
// a type without resize it read through its iteration, its size() never
// called (DESIGN 1515, round 5)
TEST(AvroKeptPlaces, TheWriterFindsAProgramsOwnBytesTypeGoodAfterItsCode) {
    using avro_kept_wbytes::at;
    using avro_kept_wbytes::holder;
    int cases = 0;
    auto expect = [&](holder h, at a, bool by_data, const avro_kept_wbytes::outcome& o) {
        ++cases;
        const char* call = a == at::size ? "size()" : "data()";
        std::printf("avro::encode, bytes of the program's own type (%s), code at %s, holder %d: fired %d threw %d dead %d %s\n", by_data ? "data()" : "its iteration",
                    call, int(h), int(o.fired), int(o.threw), o.dead, o.what.c_str());
        EXPECT_TRUE(o.fired) << call << " " << int(h);
        EXPECT_EQ(o.dead, 0) << call << " " << int(h) << ": a read of the destroyed bytes";
        if (h == holder::root) {
            EXPECT_FALSE(o.threw) << o.what;
            EXPECT_EQ(o.rb, "ABC") << call;
            EXPECT_EQ(o.k, 1) << "the field before written as it was";
        } else {
            EXPECT_TRUE(o.threw) << call << " " << int(h);
            EXPECT_NE(o.what.find("changed by the program's code while it was written"), std::string::npos) << o.what;
        }
    };
    for (holder h : {holder::own_optional, holder::optional, holder::element, holder::root}) {
        expect(h, at::size, true, avro_kept_wbytes::write_with<avro_kept_wbytes::wbt<true>>(h, at::size));
        expect(h, at::data, true, avro_kept_wbytes::write_with<avro_kept_wbytes::wbt<true>>(h, at::data));
        expect(h, at::size, false, avro_kept_wbytes::write_with<avro_kept_wbytes::wbt<false>>(h, at::size));
    }
    EXPECT_EQ(cases, 12);
}
